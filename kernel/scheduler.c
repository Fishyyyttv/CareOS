/* =============================================================================
 * CareOS - kernel/scheduler.c
 * x86_64 Preemptive round-robin scheduler
 * ============================================================================= */
#include "kernel.h"
#include "native.h"
#include "crash.h"
#include "cpustat.h"
#include "sched_pick.h"
static inline void wrmsr_fs_base(u64 v);
static inline void wrmsr_gs_base(u64 v);

/* ── TSS (x86_64) ─────────────────────────────────────────────────────────── */
typedef struct {
    u32 reserved0;
    u64 rsp0, rsp1, rsp2;
    u64 reserved1;
    u64 ist1, ist2, ist3, ist4, ist5, ist6, ist7;
    u64 reserved2;
    u16 reserved3;
    u16 iomap_base;
} __attribute__((packed)) tss_t;

static tss_t kernel_tss;

/* External GDT from gdt_idt.c */
extern u64 gdt[8];
extern gdt_ptr_t gdt_ptr;

static void tss_install(u32 gdt_slot) {
    u64 base = (u64)&kernel_tss;
    u32 limit = sizeof(kernel_tss) - 1;

    /* x86_64 TSS descriptor is 16 bytes */
    gdt[gdt_slot] = (limit & 0xFFFF);
    gdt[gdt_slot] |= ((base & 0xFFFF) << 16);
    gdt[gdt_slot] |= ((base & 0xFF0000) << 16);
    gdt[gdt_slot] |= (0x89ULL << 40); /* Present, Type=0x9 (64-bit TSS available) */
    gdt[gdt_slot] |= (((u64)(limit >> 16) & 0x0F) << 48);
    gdt[gdt_slot] |= ((base >> 24) << 56);
    gdt[gdt_slot+1] = (base >> 32);

    __asm__ volatile ("ltr %%ax" : : "a"((u16)(gdt_slot * 8)));
}

u64 lx_kstack_top;   /* read by the Linux syscall entry stub (kernel/linux/lx_entry.c) */
/* Tasks made by task_create_frame (Linux fork children and threads) get a
 * smaller kernel stack, so hundreds of threads fit in the heap; a canary at
 * its bottom is checked whenever the task is switched out. */
#define LX_KSTACK_SIZE (256u * 1024u)
#define KSTACK_CANARY  0x6B737461636B21ULL
#define KSTACK_TOP(t)  ((u64)(uintptr_t)(t)->kstack + ((t)->kstack_size ? (t)->kstack_size : TASK_STACK_SIZE))
static void tss_set_kernel_stack(u64 rsp0) {
    kernel_tss.rsp0 = rsp0;
    lx_kstack_top = rsp0;
}

/* ── Task control blocks ────────────────────────────────────────────────────── */
#define TIMESLICE_DEFAULT (50 * PIT_HZ / 1000)   /* 50 ms, whatever PIT_HZ is */

typedef struct tcb {
    u32          id;
    char         name[32];
    task_state_t state;
    u32          timeslice;
    u32          ticks_remaining;
    u32          total_ticks;

    u64  rsp;
    u64  cr3;

    u8  *kstack;
    u32  kstack_size;                /* 0 = TASK_STACK_SIZE */
    u8  *ustack;

    u64  entry;
    bool is_user;

    int  exit_code;
    int  session_id;

    u32  pending_signals;
    bool task_killed;
    bool high;              /* runs before everyone else (sched_pick.h) */
    u32  wake_at;           /* timed block: timer_ms() deadline, 0 = none */
    sched_use_t use;        /* Linux threads: light sleepers go first */
    u8   beat;              /* ticks it still goes first: task_rest_until */
    bool glance;            /* this timed wake only looks around: no hurry */

    /* crash isolation: why/how the task ended and who launched it */
    int  exit_signal;      /* 0 = normal exit */
    u32  fault_vector;     /* 0xFFFF = none */
    u64  fault_addr, fault_rip, fault_err;
    u32  parent_id;        /* task id of the launcher, 0 = none */
    u32  exit_time_ms;
    bool fault_in_kernel;
    bool cleaned;          /* cleanup hooks already ran */

    /* Linux personality (kernel/linux/): 0 = CareOS program */
    u8    personality;
    u64   fs_base, gs_base; /* MSR_FS_BASE and MSR_GS_BASE, restored on every switch */
    u64   user_rsp;         /* initial user stack pointer, 0 = USER_STACK_TOP */
    void *lx;               /* lx_proc_t of a Linux task */

    u32   held, held_since, held_ms;     /* task_hold */

    u8   sse_state[512] __attribute__((aligned(16)));
} tcb_t;

/* task_get()/task_current() return (task_t *)&tasks[i], so the public task_t
 * in kernel.h must overlay tcb_t exactly. Check every shared member rather
 * than just the size -- the layouts used to silently diverge after `state`,
 * so callers reading t->tick_count were actually reading tcb_t::rsp. */
#define SAME_OFFSET(f_pub, f_tcb) \
    _Static_assert(__builtin_offsetof(task_t, f_pub) == __builtin_offsetof(tcb_t, f_tcb), \
                   "task_t/tcb_t layout drift at " #f_pub)
SAME_OFFSET(id,              id);
SAME_OFFSET(name,            name);
SAME_OFFSET(state,           state);
SAME_OFFSET(timeslice,       timeslice);
SAME_OFFSET(ticks_remaining, ticks_remaining);
SAME_OFFSET(tick_count,      total_ticks);
SAME_OFFSET(rsp,             rsp);
SAME_OFFSET(cr3,             cr3);
_Static_assert(sizeof(task_t) <= sizeof(tcb_t), "task_t overhangs tcb_t");
#undef SAME_OFFSET

static tcb_t  tasks[MAX_TASKS] __attribute__((aligned(16)));
static u32    task_count   = 0;
static u32    current_task = 0;
static bool   sched_ready  = false;
static u32    s_resume     = 0;        /* who a high-priority task interrupted, index + 1 (kernel/sched_pick.h) */

task_t *task_current(void) {
    return (task_t *)&tasks[current_task];
}

/* Returns the full 64-bit CR3; 0 for a kernel task (no private address
 * space). This used to truncate to u32, which only happened to work because
 * every page-table frame lands in the low 4GB. */
u64 task_current_cr3(void) {
    return tasks[current_task].cr3;
}

/* ── Context switch (x86_64) ──────────────────────────────────────────────── */
static void __attribute__((noinline)) switch_context(
        u64 *old_rsp, u64 new_rsp, u64 new_cr3, void *old_sse, void *new_sse) {
    __asm__ volatile (
        "pushfq\n"
        "push %%rax; push %%rbx; push %%rcx; push %%rdx\n"
        "push %%rsi; push %%rdi; push %%rbp; push %%r8\n"
        "push %%r9;  push %%r10; push %%r11; push %%r12\n"
        "push %%r13; push %%r14; push %%r15\n"
        
        "fxsave (%3)\n"
        
        "movq %%rsp, (%0)\n"
        "movq %1, %%rsp\n"
        "test %2, %2\n"
        "jz 1f\n"
        "movq %2, %%cr3\n"
        "1:\n"
        
        "fxrstor (%4)\n"
        
        "pop %%r15; pop %%r14; pop %%r13; pop %%r12\n"
        "pop %%r11; pop %%r10; pop %%r9;  pop %%r8\n"
        "pop %%rbp; pop %%rdi; pop %%rsi; pop %%rdx\n"
        "pop %%rcx; pop %%rbx; pop %%rax\n"
        "popfq\n"
        :
        : "r"(old_rsp), "r"(new_rsp), "r"(new_cr3), "r"(old_sse), "r"(new_sse)
        : "memory"
    );
}

void signal_send(u32 task_id, u32 sig) {
    for (u32 i = 0; i < task_count; i++) {
        if (tasks[i].id == task_id) {
            tasks[i].pending_signals |= (1u << sig);
            ipc_signal_notify((int)i, sig);
            return;
        }
    }
}

static sched_row_t s_row;
static u64 s_used[MAX_TASKS], s_low, s_since, s_ticklen = 1000000;      /* processor time, in TSC cycles */
static inline u64 tsc(void) { u32 lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static void charge(const registers_t *r, bool tick) {                /* the time since the last look to who had it, unless it idled */
    static u64 last; u64 now = tsc();
    if (tick) { u64 d = now - last; if (last && d < s_ticklen * 64) s_ticklen = s_ticklen - s_ticklen / 16 + d / 16; last = now; }
    bool idled = r && !(r->cs & 3) && r->rip > 0x1000 && *(const volatile u8 *)(uintptr_t)(r->rip - 1) == 0xF4;
    if (!idled && now > s_since) s_used[current_task] += now - s_since;
    s_since = now;
}
static void woke(u32 i) { sched_use_woke(&tasks[i].use, timer_ms()); s_used[i] = sched_placed(s_used[i], s_low, s_ticklen); }
static bool light(const tcb_t *t) { return t->use.first && t->personality == TASK_PERS_LINUX; }
enum { RUN_YIELD, RUN_TICK, RUN_WOKEN };            /* why now: the task gives way, the timer, or a device's interrupt woke someone */
static void scheduler_run(registers_t *r, int why) {
    const bool hardware_tick = why == RUN_TICK;
    (void)r;
    if (!sched_ready || task_count == 0) return;

    tcb_t *cur = &tasks[current_task];
    charge(r, hardware_tick);
    if (hardware_tick) { cur->total_ticks++; sched_row_tick(&s_row, light(cur)); sched_use_tick(&cur->use, timer_ms()); cur->beat = sched_beat_tick(cur->beat); cpustat_tick(r, current_task); }   /* Monitor's busy / idle */

    /* Deliver pending fatal signals to ANY task (a blocked task is never `cur`),
     * and wake timed sleepers whose deadline has passed. Task 0 is the desktop:
     * no signal ends it, but it may sleep. */
    for (u32 i = 0; i < task_count; i++) {
        tcb_t *t = &tasks[i];
        if (i && t->state != TASK_DEAD && !t->held && (t->pending_signals & ((1u << SIGKILL) | (1u << SIGTERM)))) {
            t->task_killed     = true;
            t->pending_signals = 0;
            ipc_task_exit((int)i);
            t->state           = TASK_DEAD;
        }
        if (t->state == TASK_BLOCKED && t->wake_at && (i32)(timer_ms() - t->wake_at) >= 0) {
            t->wake_at = 0;
            t->state   = TASK_READY;
            if (!t->glance) woke(i); else s_used[i] = sched_placed(s_used[i], s_low, s_ticklen);
        }
    }
    if (cur->pending_signals & (1u << SIGINT)) {
        cur->pending_signals &= ~(1u << SIGINT);
        kb_push_char(0x03);  /* ETX → shell sees Ctrl+C */
    }

    if (why == RUN_YIELD && cur->state == TASK_RUNNING) cur->beat = 0;       /* it gives way */
    u8 view[MAX_TASKS];
    bool favour = sched_row_ok(&s_row);
    for (u32 i = 0; i < task_count; i++)
        view[i] = (u8)((tasks[i].state == TASK_READY || tasks[i].state == TASK_RUNNING ? SCHED_RUNNABLE : 0u) |
                       (tasks[i].high || tasks[i].beat || (favour && light(&tasks[i])) ? SCHED_HIGH : 0u));

    bool over = true;
    if (why == RUN_WOKEN && cur->state == TASK_RUNNING) {
        over = false;
        if (!sched_preempts(view, task_count, current_task)) return;
    }
    if (hardware_tick && cur->state == TASK_RUNNING) {
        if (cur->ticks_remaining) cur->ticks_remaining--;            /* this tick was its own, whoever is next */
        over = !cur->ticks_remaining;
        if (!over && !sched_preempts(view, task_count, current_task)) return;
    }

    if (why == RUN_YIELD) view[current_task] &= (u8)~SCHED_RUNNABLE;          /* others, if there are any */
    u32 back = s_resume;
    u32 next = sched_pick(view, s_used, &s_low, task_count, current_task, &s_resume, over);

    sched_row_next(&s_row, light(&tasks[next]));
    if (next == current_task) {
        cur->ticks_remaining = cur->timeslice;
        return;
    }

    if (cur->state == TASK_RUNNING) cur->state = TASK_READY;
    if (cur->kstack_size && *(u64 *)cur->kstack != KSTACK_CANARY)
        kernel_panic(0x5C0F, "kernel stack overflow in a Linux thread");
    tcb_t *nxt = &tasks[next];
    nxt->state = TASK_RUNNING;
    if (back != next + 1 || !nxt->ticks_remaining) nxt->ticks_remaining = nxt->timeslice;   /* an interrupted task keeps its rest */

    tss_set_kernel_stack(KSTACK_TOP(nxt));

    current_task = next;
    if (!nxt->cr3) paging_switch_kernel();
    wrmsr_fs_base(nxt->fs_base);
    wrmsr_gs_base(nxt->gs_base);
    switch_context(&cur->rsp, nxt->rsp, nxt->cr3, cur->sse_state, nxt->sse_state);
}

void hang_irq(registers_t *r);          /* gui/hang.c: interrupts an app call that stopped answering */
void careshell_irq(registers_t *r);     /* gui/careshell.c: the same for the desktop's own UI */
void scheduler_tick(registers_t *r) {
    timer_tick_advance();
    hang_irq(r);
    careshell_irq(r);
    scheduler_run(r, RUN_TICK);
}

/* A voluntary yield schedules immediately without manufacturing elapsed time. */
static void scheduler_yield(registers_t *r) {
    scheduler_run(r, RUN_YIELD);
}

static void __attribute__((noinline)) task_trampoline(void) {
    tcb_t *t = &tasks[current_task];
    if (t->entry) {
        typedef void (*fn_t)(void);
        fn_t fn = (fn_t)t->entry;
        fn();
    }
    task_exit();
}

static void __attribute__((noreturn)) enter_userspace(u64 entry, u64 user_rsp) {
    __asm__ volatile (
        "mov $0x23, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "pushq $0x23\n"      /* SS */
        "pushq %1\n"         /* RSP */
        "pushq $0x202\n"      /* RFLAGS */
        "pushq $0x1B\n"      /* CS */
        "pushq %0\n"         /* RIP */
        /* Programs start with clean registers: the Linux ABI reads rdx at
         * _start as an exit callback (rtld_fini), so kernel leftovers there
         * would be called at exit. */
        "xor %%eax, %%eax\n xor %%ebx, %%ebx\n xor %%ecx, %%ecx\n xor %%edx, %%edx\n"
        "xor %%esi, %%esi\n xor %%edi, %%edi\n xor %%ebp, %%ebp\n"
        "xor %%r8d, %%r8d\n xor %%r9d, %%r9d\n xor %%r10d, %%r10d\n xor %%r11d, %%r11d\n"
        "xor %%r12d, %%r12d\n xor %%r13d, %%r13d\n xor %%r14d, %%r14d\n xor %%r15d, %%r15d\n"
        "iretq\n"
        :
        : "r"(entry), "r"(user_rsp)
        : "rax", "memory"
    );
    __builtin_unreachable();
}

static void __attribute__((noinline)) task_user_trampoline(void) {
    tcb_t *t = &tasks[current_task];
    enter_userspace(t->entry, t->user_rsp ? t->user_rsp : USER_STACK_TOP);
}

int task_create(const char *name, task_func_t fn) {
    if (task_count >= MAX_TASKS) return -1;

    tcb_t *t = &tasks[task_count];
    kmemset(t, 0, sizeof(tcb_t));
    t->id       = task_count + 1;
    kstrncpy(t->name, name, 31);
    t->state    = TASK_READY;
    t->timeslice       = TIMESLICE_DEFAULT;
    t->ticks_remaining = TIMESLICE_DEFAULT;
    t->entry    = (u64)fn;
    t->is_user  = false;
    t->cr3      = 0;
    t->session_id = -1;

    t->kstack = (u8*)kmalloc(TASK_STACK_SIZE);
    if (!t->kstack) return -1;

    u64 *sp = (u64*)(t->kstack + TASK_STACK_SIZE);
    *--sp = (u64)task_trampoline;
    *--sp = 0x202; /* RFLAGS */
    for (int i = 0; i < 15; i++) *--sp = 0; /* 15 registers */
    t->rsp = (u64)sp;
    __asm__ volatile ("fninit; fxsaveq %0" : "=m"(t->sse_state));

    s_used[task_count] = s_low;
    task_count++;
    return (int)(task_count - 1);
}

/* Slots a Linux process holds for its pid until it is waited for: the pid
 * is slot + 1, and an unreaped zombie's pid must not go to a new task. */
static u64 s_held[MAX_TASKS / 64];
static bool slot_free(u32 s) { return tasks[s].state == TASK_DEAD && !tasks[s].kstack && !((s_held[s >> 6] >> (s & 63)) & 1); }
void task_slot_hold(u32 slot, bool on) {
    if (slot >= MAX_TASKS) return;
    if (on) s_held[slot >> 6] |= 1ULL << (slot & 63); else s_held[slot >> 6] &= ~(1ULL << (slot & 63));
}

/* Are at least n places free for new tasks? */
bool task_slots_spare(u32 n) {
    u32 have = MAX_TASKS - task_count;
    for (u32 i = 1; i < task_count && have < n; i++) have += slot_free(i);
    return have >= n;
}

int task_create_user(const char *name, u64 entry, pde_t *page_dir, int session) {
    u32 slot;
    for (slot = 1; slot < task_count; slot++)
        if (slot_free(slot)) break;
    if (slot >= MAX_TASKS) return -1;

    tcb_t *t = &tasks[slot];
    kmemset(t, 0, sizeof(tcb_t));
    t->id              = slot + 1;
    kstrncpy(t->name, name, 31);
    t->state           = TASK_READY;
    t->timeslice       = TIMESLICE_DEFAULT;
    t->ticks_remaining = TIMESLICE_DEFAULT;
    t->entry           = entry;
    t->is_user         = true;
    t->cr3             = (u64)page_dir;
    t->session_id      = session;
    t->parent_id       = tasks[current_task].id;
    t->fault_vector    = 0xFFFF;

    t->kstack = (u8*)kmalloc(TASK_STACK_SIZE);
    if (!t->kstack) { t->state = TASK_DEAD; t->cr3 = 0; return -1; }

    u64 *sp = (u64*)(t->kstack + TASK_STACK_SIZE);
    *--sp = (u64)task_user_trampoline;
    *--sp = 0x202;
    for (int i = 0; i < 15; i++) *--sp = 0;
    t->rsp = (u64)sp;
    __asm__ volatile ("fninit; fxsaveq %0" : "=m"(t->sse_state));

    s_used[slot] = s_low;
    if (slot == task_count) task_count++;
    return (int)slot;
}

/* task_yield used to trigger scheduler_tick via `int $0x20` -- the exact
 * same vector real hardware IRQ0 (the PIT timer) uses. Both routed through
 * irq0_stub -> irq_handler, which unconditionally sends a PIC End-of-
 * Interrupt after every call. A software `int` never goes through the
 * PIC's INTA acknowledge cycle at all, so every voluntary yield sent a
 * spurious EOI, desynchronizing the PIC's in-service tracking until real
 * hardware timer interrupts stopped being delivered -- observed as tasks
 * hanging forever the first time they needed a real preemption (e.g. a
 * ring-3 task spinning with no voluntary yield of its own) after enough
 * software yields had run. Route the software path through its own
 * dedicated vector (0x30) using the plain isr_common_stub/isr_handler
 * path -- same one INT 0x80 (syscalls) already uses -- which never
 * touches the PIC at all. */
extern void isr_common_stub(void);
void task_yield_stub(void);
__asm__(
    ".global task_yield_stub\n"
    "task_yield_stub:\n"
    "  pushq $0\n"
    "  pushq $0x30\n"
    "  jmp isr_common_stub\n"
);

void task_yield(void) {
    if (!sched_ready) return;
    __asm__ volatile ("int $0x30");
    /* A caller that blocked itself comes straight back when every task sleeps
     * (task 0 is the desktop, there is no idle task). It waits here, with
     * interrupts on: callers block with them off, and would otherwise look
     * again and again while the timer that ends every sleep cannot tick. */
    volatile tcb_t *me = &tasks[current_task];
    if (me->state != TASK_BLOCKED && me->state != TASK_DEAD) return;
    u64 f;
    __asm__ volatile ("pushfq; pop %0" : "=r"(f));
    while (me->state == TASK_BLOCKED || me->state == TASK_DEAD) __asm__ volatile ("sti; hlt; cli" ::: "memory");
    me->state = TASK_RUNNING;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

/* Block the calling task until task_wake(), unless *flag is already set.
 * The check and the state change happen with interrupts off, so a wake that
 * races with this call is never lost. */
void task_block_unless(volatile bool *flag) {
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (!*flag) tasks[current_task].state = TASK_BLOCKED;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    task_yield();
}

void task_set_high_priority(int idx) { task_set_high(idx, true); }
void task_hold(void) { tcb_t *t = &tasks[current_task]; if (!t->held) t->held_since = timer_ms(); __asm__ volatile ("" ::: "memory"); t->held++; }
void task_release(void) { tcb_t *t = &tasks[current_task]; if (t->held == 1) t->held_ms += timer_ms() - t->held_since; __asm__ volatile ("" ::: "memory"); t->held--; }
bool task_held(const task_t *t) { return ((const tcb_t *)t)->held != 0; }
u32  task_held_ms(const task_t *p) { const tcb_t *t = (const tcb_t *)p; return t->held_ms + (t->held ? timer_ms() - t->held_since : 0); }
void task_set_high(int idx, bool on) {
    if (idx >= 0 && (u32)idx < task_count) tasks[idx].high = on;
}

static void fresh_stack(tcb_t *t) {
    u64 *sp = (u64 *)(t->kstack + TASK_STACK_SIZE);
    *--sp = (u64)task_trampoline;
    *--sp = 0x202; /* RFLAGS */
    for (int i = 0; i < 15; i++) *--sp = 0; /* 15 registers */
    t->rsp = (u64)sp;
}
u64 task_stack_top(int idx) { return KSTACK_TOP(&tasks[idx]); }

/* A kernel task that has died begins again, in its slot and on its stack. */
bool task_restart(int idx, task_func_t fn) {
    if (idx <= 0 || (u32)idx >= task_count || (u32)idx == current_task) return false;
    tcb_t *t = &tasks[idx];
    if (t->state != TASK_DEAD || t->is_user) return false;
    if (!t->kstack && !(t->kstack = (u8 *)kmalloc(TASK_STACK_SIZE))) return false;
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    fresh_stack(t);
    __asm__ volatile ("fninit; fxsaveq %0" : "=m"(t->sse_state));
    t->entry = (u64)fn;
    t->pending_signals = t->wake_at = t->held = 0;
    t->task_killed = t->cleaned = false;
    t->exit_signal = t->exit_code = 0;
    s_used[idx] = s_low;
    t->ticks_remaining = t->timeslice;
    t->state = TASK_READY;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return true;
}

void task_rest_until(u32 ms) { tasks[current_task].beat = SCHED_BEAT; task_sleep_until(ms); }
void task_sleep_until(u32 ms) {
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    tasks[current_task].wake_at = ms ? ms : 1u;        /* 0 means "not timed" */
    tasks[current_task].state   = TASK_BLOCKED;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    task_yield();
}

/* Make a blocked task (by task_create index) runnable again. */
void task_wake(int idx) {
    if (idx < 0 || (u32)idx >= task_count) return;
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (tasks[idx].state == TASK_BLOCKED) { tasks[idx].state = TASK_READY; tasks[idx].wake_at = 0; woke((u32)idx); }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

bool tasks_running(void) { return sched_ready; }
bool task_wait_irq(volatile bool *flag, u32 ms) {
    if (!sched_ready) return false;
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    for (u32 end = timer_ms() + ms; !*flag && (i32)(end - timer_ms()) > 0;) {
        tasks[current_task].wake_at = end ? end : 1u;
        tasks[current_task].state = TASK_BLOCKED;
        task_yield();
    }
    tasks[current_task].wake_at = 0;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return *flag;
}
void task_wake_irq(registers_t *r, int idx) {
    if (idx < 0 || (u32)idx >= task_count) return;
    task_wake(idx);
    if (!tasks[idx].use.first) tasks[idx].use.first = 1;      /* it holds what others wait for */
    scheduler_run(r, RUN_WOKEN);
}

/* The caller's next timed block ends in a mere look around, if nobody wakes it before. */
void task_glance(bool on) { tasks[current_task].glance = on; }

/* Is any task other than the caller ready to run? The GUI loop yields
 * instead of halting when one is, so background work gets the idle time. */
bool sched_other_ready(void) {
    for (u32 i = 0; i < task_count; i++)
        if (i != current_task && tasks[i].state == TASK_READY) return true;
    return false;
}

/* Time slice in PIT ticks for a task (by task_create index). */
void task_set_timeslice(int idx, u32 ticks) {
    if (idx < 0 || (u32)idx >= task_count || ticks == 0) return;
    tasks[idx].timeslice = ticks;
    if (tasks[idx].ticks_remaining > ticks) tasks[idx].ticks_remaining = ticks;
}

__attribute__((noreturn)) void task_exit(void) {
    __asm__ volatile ("cli" ::: "memory");
    ipc_task_exit((int)current_task);   /* close fds, drop shm/bus/queues */
    /* Reclaim the process's private address space now. Note: we do NOT
     * free tasks[current_task].kstack here — task_exit() is running on
     * that very kernel stack, so freeing it out from under ourselves
     * would corrupt memory. Kernel-stack reclamation needs a separate
     * reaper that runs from a different stack after the task is dead;
     * that gap is left for future work. */
    if (tasks[current_task].is_user && tasks[current_task].cr3 != 0) {
        paging_switch_kernel();
        if (tasks[current_task].personality != TASK_PERS_LINUX)   /* lx_vm_t frees it at reap */
            paging_free_dir((pde_t *)tasks[current_task].cr3);
        tasks[current_task].cr3 = 0;
    }
    tasks[current_task].exit_time_ms = timer_ms();
    /* Notify the launcher (SIGCHLD) if it is still alive. */
    u32 pid = tasks[current_task].parent_id;
    if (pid && pid <= task_count && tasks[pid - 1].state != TASK_DEAD)
        tasks[pid - 1].pending_signals |= (1u << CRASH_SIGCHLD);
    tasks[current_task].state = TASK_DEAD;
    task_yield();
    while (1) { __asm__ volatile ("sti; hlt"); }   /* everyone else may be asleep: the timer has to get through to wake them */
}

__attribute__((noreturn)) void task_exit_with_status(int status) {
    tasks[current_task].exit_code = status;
    task_exit();
}

int task_exit_status(int tid) {
    return tid >= 0 && (u32)tid < task_count ? tasks[tid].exit_code : -1;
}

/* Only from another task, after death; never free the stack we are using. */
void task_reap(int tid) {
    if (tid <= 0 || (u32)tid >= task_count || (u32)tid == current_task) return;
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    tcb_t *t = &tasks[tid];
    if (t->state == TASK_DEAD) {
        ipc_task_exit(tid);
        if (t->cr3) {                               /* a Linux task's belongs to its lx_vm_t */
            if (t->personality != TASK_PERS_LINUX) paging_free_dir((pde_t *)t->cr3);
            t->cr3 = 0;
        }
        if (t->kstack) { kfree(t->kstack); t->kstack = NULL; }
        if (t->lx) { lx_proc_free(t->lx); t->lx = NULL; }
        if (!t->cleaned) {
            t->cleaned = true;
            serial_write("[crash] reap: fds_open=");
            char nb[12]; kitoa(syscall_fd_count(tid), nb, 10); serial_write(nb);
            serial_write(" free_frames=");
            kitoa((i32)pmm_free_count(), nb, 10); serial_write(nb); serial_putchar(10);
            crash_run_cleanup(t->id);
        }
        syscall_release(tid);
    }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

static void idle_task(void) { while(1) __asm__ volatile("hlt"); }

void scheduler_init(void) {
    kmemset(tasks, 0, sizeof(tasks));
    current_task = 0;
    task_count   = 0;

    kmemset(&kernel_tss, 0, sizeof(kernel_tss));
    kernel_tss.iomap_base = sizeof(tss_t);
    tss_install(5);

    task_create("idle", idle_task);
    tasks[0].state = TASK_RUNNING;
    __asm__ volatile ("fninit; fxsave %0" : "=m"(tasks[0].sse_state));

    register_interrupt_handler(IRQ0, (isr_handler_t)scheduler_tick);

    idt_set_gate(0x30, (u32)(uintptr_t)task_yield_stub, GDT_CODE_SEG, 0x8E);
    register_interrupt_handler(0x30, (isr_handler_t)scheduler_yield);

    sched_ready = true;
}

void task_init(void) { scheduler_init(); }

/* Pad `s` out to `width` with spaces, in place. */
static void pad_to(char *s, u32 width) {
    u32 n = (u32)kstrlen(s);
    while (n < width) s[n++] = ' ';
    s[n] = '\0';
}

void task_list(void) {
    terminal_write("  PID  STATE    TICKS   RING  CR3         NAME\n");

    for (u32 i = 0; i < task_count; i++) {
        tcb_t *t = &tasks[i];
        if (t->state == TASK_DEAD) continue;

        static const char *states[] = { "READY", "RUN", "BLOCKED", "DEAD" };
        char line[96], num[24];

        kstrcpy(line, "  ");
        kutoa(t->id, num, 10);         kstrcat(line, num); pad_to(line, 7);
        kstrcat(line, t->state <= TASK_DEAD ? states[t->state] : "?");
                                                           pad_to(line, 16);
        kutoa(t->total_ticks, num, 10); kstrcat(line, num); pad_to(line, 24);
        kstrcat(line, t->is_user ? "3" : "0");              pad_to(line, 30);

        if (t->cr3) { kutoa((u32)t->cr3, num, 16); kstrcat(line, num); }
        else        { kstrcat(line, "-kernel-"); }
                                                            pad_to(line, 42);
        kstrcat(line, t->name);
        kstrcat(line, "\n");

        u32 col = (i == current_task)
                ? VGA_ENTRY_COLOR(VGA_LIGHT_GREEN, VGA_BLACK)
                : VGA_ENTRY_COLOR(VGA_WHITE, VGA_BLACK);
        terminal_write_colored(line, col);
    }

    char foot[64], num[24];
    kstrcpy(foot, "  ");
    kutoa(task_count_active(), num, 10); kstrcat(foot, num);
    kstrcat(foot, " runnable of ");
    kutoa(task_count, num, 10);          kstrcat(foot, num);
    kstrcat(foot, " task slots used\n");
    terminal_write(foot);
}

task_t *task_get(u32 id) {
    for (u32 i = 0; i < task_count; i++)
        if (tasks[i].id == id) return (task_t *)&tasks[i];
    return NULL;
}

u32 task_count_active(void) {
    u32 n = 0;
    for (u32 i = 0; i < task_count; i++)
        if (tasks[i].state == TASK_READY || tasks[i].state == TASK_RUNNING)
            n++;
    return n;
}

u64 task_get_cr3(int tid) {
    if (tid < 0 || (u32)tid >= task_count) return 0;
    return tasks[tid].cr3;
}

bool task_has_exited(int tid) {
    if (tid < 0 || (u32)tid >= task_count) return true;
    return tasks[tid].state == TASK_DEAD;
}

void task_kill(int tid) {
    if (tid < 0 || (u32)tid >= task_count) return;
    ipc_task_exit(tid);
    if (tasks[tid].state != TASK_DEAD && !tasks[tid].exit_signal) {
        tasks[tid].exit_signal  = SIGKILL;
        tasks[tid].fault_vector = 0xFFFF;
        tasks[tid].exit_time_ms = timer_ms();
    }
    tasks[tid].state = TASK_DEAD;
}

/* ── crash isolation accessors ─────────────────────────────────────────────── */
void task_set_exit_reason(int sig, u32 vector, u64 addr, u64 rip, u64 err, bool kmode) {
    tcb_t *t = &tasks[current_task];
    t->exit_signal = sig; t->fault_vector = vector; t->fault_addr = addr;
    t->fault_rip = rip; t->fault_err = err; t->fault_in_kernel = kmode;
}

int task_exit_info(int tid, crash_info_t *o) {
    if (!o || tid < 0 || (u32)tid >= task_count) return -1;
    tcb_t *t = &tasks[tid];
    kmemset(o, 0, sizeof *o);
    o->tid = t->id; kstrncpy(o->name, t->name, 31);
    o->exit_code = t->exit_code; o->exit_signal = t->exit_signal;
    o->vector = t->fault_vector; o->fault_addr = t->fault_addr;
    o->fault_rip = t->fault_rip; o->err_code = t->fault_err;
    o->parent_id = t->parent_id; o->time_ms = t->exit_time_ms;
    o->kernel_mode = t->fault_in_kernel;
    return 0;
}

bool task_consume_sigchld(void) {
    u64 f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    tcb_t *t = &tasks[current_task];
    bool had = (t->pending_signals >> CRASH_SIGCHLD) & 1u;
    t->pending_signals &= ~(1u << CRASH_SIGCHLD);
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return had;
}

/* -- Helpers for kernel/ipc.c (wait queues, signals) ------------------------ */
int task_self_index(void) { return (int)current_task; }

/* Mark the caller BLOCKED (optionally until a timer_ms() deadline). The caller
 * must have interrupts off and must task_yield() right after. */
void task_block_timed(u32 deadline_ms) {
    tasks[current_task].wake_at = deadline_ms;
    tasks[current_task].state   = TASK_BLOCKED;
}

u32 task_sig_pending(int idx) {
    return idx >= 0 && (u32)idx < task_count ? tasks[idx].pending_signals : 0;
}
void task_sig_clear(int idx, u32 mask) {
    if (idx >= 0 && (u32)idx < task_count) tasks[idx].pending_signals &= ~mask;
}
u32 task_slots_used(void) { return task_count; }
bool task_is_user_idx(int idx) {
    return idx >= 0 && (u32)idx < task_count && tasks[idx].is_user;
}

/* ── Linux personality (kernel/linux/) ─────────────────────────────────────── */
static inline void wrmsr_fs_base(u64 v) {
    __asm__ volatile ("wrmsr" : : "c"(0xC0000100u), "a"((u32)v), "d"((u32)(v >> 32)));
}
static inline void wrmsr_gs_base(u64 v) {                    /* the kernel does not use GS; hardly any program does */
    static u64 now;
    if (v == now) return;
    now = v;
    __asm__ volatile ("wrmsr" : : "c"(0xC0000101u), "a"((u32)v), "d"((u32)(v >> 32)));
}
int task_personality(void) { return tasks[current_task].personality; }
void task_set_linux(int idx, u64 user_rsp, void *lx) {
    if (idx < 0 || (u32)idx >= task_count) return;
    tasks[idx].personality = TASK_PERS_LINUX;
    tasks[idx].timeslice = tasks[idx].ticks_remaining = SCHED_LINUX_MS * PIT_HZ / 1000;
    tasks[idx].user_rsp = user_rsp;
    tasks[idx].lx = lx;
    tasks[idx].fs_base = tasks[idx].gs_base = 0;
}
void *task_lx(void) { return tasks[current_task].lx; }
void task_set_fs_base(u64 base) { tasks[current_task].fs_base = base; wrmsr_fs_base(base); }
void task_set_gs_base(u64 base) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); tasks[current_task].gs_base = base; wrmsr_gs_base(base); if (f & 0x200) __asm__ volatile ("sti"); }
u64 task_gs_base(void) { return tasks[current_task].gs_base; }
u64 task_fs_base(void) { return tasks[current_task].fs_base; }

/* Linux fork/clone: a user task whose first instruction is the end of a
 * syscall -- it starts by restoring a copied registers_t and iretq. */
void lx_frame_return(void);
__asm__(
    ".global lx_frame_return\n"
    "lx_frame_return:\n"
    "  pop %r15\n  pop %r14\n  pop %r13\n  pop %r12\n  pop %r11\n  pop %r10\n  pop %r9\n  pop %r8\n"
    "  pop %rbp\n  pop %rdi\n  pop %rsi\n  pop %rdx\n  pop %rcx\n  pop %rbx\n  pop %rax\n"
    "  add $16, %rsp\n"
    "  iretq\n"
);
int task_create_frame(const char *name, pde_t *dir, int session, const registers_t *frame, u64 fs_base, void *lx) {
    u64 fl; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    u32 slot;
    for (slot = 1; slot < task_count; slot++)
        if (slot_free(slot)) break;
    if (slot >= MAX_TASKS) { if (fl & 0x200) __asm__ volatile ("sti"); return -1; }
    tcb_t *t = &tasks[slot];
    u8 *ks = (u8 *)kmalloc(LX_KSTACK_SIZE);
    if (!ks) { if (fl & 0x200) __asm__ volatile ("sti"); return -1; }
    *(u64 *)ks = KSTACK_CANARY;
    kmemset(t, 0, sizeof(tcb_t));
    t->id = slot + 1;
    kstrncpy(t->name, name, 31);
    t->timeslice = t->ticks_remaining = SCHED_LINUX_MS * PIT_HZ / 1000;
    t->entry = frame->rip;
    t->is_user = true;
    t->cr3 = (u64)dir;
    t->session_id = session;
    t->parent_id = tasks[current_task].id;
    t->fault_vector = 0xFFFF;
    t->personality = TASK_PERS_LINUX;
    t->fs_base = fs_base;
    t->gs_base = tasks[current_task].gs_base;
    t->lx = lx;
    t->kstack = ks;
    t->kstack_size = LX_KSTACK_SIZE;
    u64 *sp = (u64 *)(ks + LX_KSTACK_SIZE);
    sp -= sizeof(registers_t) / 8;
    kmemcpy(sp, frame, sizeof(registers_t));
    *--sp = (u64)lx_frame_return;
    *--sp = 0x202;
    for (int i = 0; i < 15; i++) *--sp = 0;
    t->rsp = (u64)sp;
    __asm__ volatile ("fxsaveq %0" : "=m"(t->sse_state));       /* the child inherits the FPU state */
    s_used[slot] = s_low;
    t->state = TASK_READY;
    if (slot == task_count) task_count++;
    if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
    return (int)slot;
}
int task_slots(void) { return (int)task_count; }
bool task_slot_dead(int idx) { return idx < 0 || (u32)idx >= task_count || tasks[idx].state == TASK_DEAD; }
void *task_slot_lx(int idx) {
    return idx >= 0 && (u32)idx < task_count && tasks[idx].personality == TASK_PERS_LINUX ? tasks[idx].lx : 0;
}
int task_current_idx(void) { return (int)current_task; }
int task_current_session(void) { return tasks[current_task].session_id; }
void task_set_cr3(u64 cr3) { tasks[current_task].cr3 = cr3; paging_switch_dir((pde_t *)cr3); }
