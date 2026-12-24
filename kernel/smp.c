/* =============================================================================
 * CareOS - kernel/smp.c
 * x86-64 SMP bring-up and a small multicore job dispatcher.
 *
 *  1. ACPI: locate RSDP -> RSDT/XSDT -> MADT, collect enabled local-APIC ids.
 *  2. Local APIC (xAPIC MMIO): software-enable, send INIT / SIPI / SIPI.
 *  3. A real-mode trampoline copied to physical 0x8000 takes each AP through
 *     16-bit -> 32-bit PAE -> long mode using the BSP's CR3/CR4/EFER, then
 *     enters smp_ap_main() on a private stack with the BSP's GDT/IDT/PAT.
 *  4. APs run the threads of Linux programs, but only their own code, never
 *     the kernel's: whatever a thread wants (a system call, a page, a signal)
 *     brings it back to the BSP, where the scheduler, the kernel and the
 *     desktop live. So "interrupts off is the lock" stays true. The scheduler
 *     says who runs where (kernel/scheduler.c: place, collect).
 *  5. In between they run a lock-protected job ring (smp_submit()).
 * Built only with `make SMP=1` (-DCAREOS_SMP).
 * ============================================================================= */
#include "smp.h"
#include "fpu.h"
#include "kfmt.h"
#include "lowmap.h"
#include <stdarg.h>

#ifndef CAREOS_SMP
void smp_init(void) {}
u32  smp_cpu_count(void) { return 1; }
u32  smp_cpu_id(void) { return 0; }
int  smp_submit(smp_job_fn fn, void *arg) { (void)fn; (void)arg; return -1; }
void smp_wait_all(void) {}
void smp_parallel_for(u32 n, void (*fn)(void *, u32), void *arg) { for (u32 i = 0; i < n; i++) fn(arg, i); }
u32  smp_jobs_run_on(u32 cpu) { (void)cpu; return 0; }
void smp_selftest(void) {}
u32  smp_user_cpus(void) { return 0; }
#else

#define TRAMP_PHYS   0x8000u
#define AP_STACK_SZ  16384
#define LAPIC_BASE   0xFEE00000u

#define L_ID    0x020
#define L_EOI   0x0B0
#define L_SVR   0x0F0
#define L_ICRL  0x300
#define L_ICRH  0x310
#define L_TIMER 0x320
#define L_LINT0 0x350
#define L_TINIT 0x380
#define L_TNOW  0x390
#define L_TDIV  0x3E0
#define L_LINT1 0x360

extern void cpu_load_tables(void);

/* ---- trampoline (assembled into .rodata, copied to TRAMP_PHYS) ------------ */
#define TD(off) "(0x8000 + (smp_tramp_data - smp_tramp_start) + " #off ")"
__asm__(
    ".section .rodata\n"
    ".balign 16\n"
    ".global smp_tramp_start\n.global smp_tramp_end\n.global smp_tramp_data\n"
    "smp_tramp_start:\n"
    ".code16\n"
    "    cli\n"
    "    cld\n"
    "    xorw %ax, %ax\n"
    "    movw %ax, %ds\n"
    "    lgdtl (0x8000 + (smp_tramp_gdtr - smp_tramp_start))\n"
    "    movl %cr0, %eax\n"
    "    orl  $1, %eax\n"
    "    movl %eax, %cr0\n"
    "    ljmpl $0x08, $(0x8000 + (smp_tramp_pm - smp_tramp_start))\n"
    ".code32\n"
    "smp_tramp_pm:\n"
    "    movw $0x10, %ax\n"
    "    movw %ax, %ds\n"
    "    movw %ax, %es\n"
    "    movw %ax, %ss\n"
    "    movl " TD(8) ", %eax\n"          /* cr4 */
    "    movl %eax, %cr4\n"
    "    movl " TD(0) ", %eax\n"          /* cr3 */
    "    movl %eax, %cr3\n"
    "    movl $0xC0000080, %ecx\n"
    "    movl " TD(12) ", %eax\n"         /* efer (low) */
    "    xorl %edx, %edx\n"
    "    orl  $0x100, %eax\n"             /* LME */
    "    wrmsr\n"
    "    movl %cr0, %eax\n"
    "    orl  $0x80000001, %eax\n"        /* PG | PE */
    "    movl %eax, %cr0\n"
    "    ljmpl $0x18, $(0x8000 + (smp_tramp_lm - smp_tramp_start))\n"
    ".code64\n"
    "smp_tramp_lm:\n"
    "    movw $0x10, %ax\n"
    "    movw %ax, %ds\n"
    "    movw %ax, %es\n"
    "    movw %ax, %ss\n"
    "    movl " TD(4) ", %eax\n"          /* stack top (< 4 GiB) */
    "    movq %rax, %rsp\n"
    "    xorq %rbp, %rbp\n"
    "    movl " TD(16) ", %eax\n"         /* entry (< 4 GiB) */
    "    callq *%rax\n"
    "1:  hlt\n"
    "    jmp 1b\n"
    ".balign 8\n"
    "smp_tramp_gdt:\n"
    "    .quad 0\n"
    "    .quad 0x00CF9A000000FFFF\n"      /* 0x08 32-bit code */
    "    .quad 0x00CF92000000FFFF\n"      /* 0x10 data */
    "    .quad 0x00AF9A000000FFFF\n"      /* 0x18 64-bit code */
    "smp_tramp_gdtr:\n"
    "    .word 31\n"
    "    .long 0x8000 + (smp_tramp_gdt - smp_tramp_start)\n"
    ".balign 8\n"
    "smp_tramp_data:\n"
    "    .long 0, 0, 0, 0, 0, 0, 0, 0\n"  /* cr3, stack, cr4, efer, entry */
    "smp_tramp_end:\n"
    ".text\n");

extern const u8 smp_tramp_start[], smp_tramp_end[], smp_tramp_data[];

/* ---- state ---------------------------------------------------------------- */
static u8   cpu_lapic_id[SMP_MAX_CPUS];
static u32  n_madt_cpus;
static volatile u32 n_online = 1;
static volatile u32 ap_started_flag;
static u8   ap_stacks[SMP_MAX_CPUS][AP_STACK_SZ] __attribute__((aligned(16)));
static volatile u8 *lapic;
static u32  bsp_lapic_id;
static u64  bsp_pat;
static volatile u32 jobs_on[SMP_MAX_CPUS];
static u8   lapic_to_cpu[256];

static void smp_log(const char *fmt, ...) {    char b[160]; va_list ap; va_start(ap, fmt);    kfmt_vformat(b, sizeof b, fmt, ap); va_end(ap);    serial_write(b);}
static inline u32 lrd(u32 r) { return *(volatile u32 *)(lapic + r); }
static inline void lwr(u32 r, u32 v) { *(volatile u32 *)(lapic + r) = v; }
static inline u64 rdmsr64(u32 m) { u32 l, h; __asm__ volatile("rdmsr" : "=a"(l), "=d"(h) : "c"(m)); return ((u64)h << 32) | l; }
static inline void wrmsr64(u32 m, u64 v) { __asm__ volatile("wrmsr" : : "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

u32 smp_cpu_id(void) {
    if (!lapic || n_online == 1) return 0;
    return lapic_to_cpu[(lrd(L_ID) >> 24) & 0xFF];
}
u32 smp_cpu_count(void) { return n_online; }
u32 smp_jobs_run_on(u32 cpu) { return cpu < SMP_MAX_CPUS ? jobs_on[cpu] : 0; }

/* ---- job ring ------------------------------------------------------------- */
#define RING 64
typedef struct { smp_job_fn fn; void *arg; } job_t;
static job_t ring[RING];
static volatile u32 r_head, r_tail;      /* guarded by ring_lock */
static volatile int ring_lock;
static volatile u32 jobs_pending;        /* submitted - completed */

static inline void rl_lock(void)   { while (__sync_lock_test_and_set(&ring_lock, 1)) __asm__ volatile("pause"); }
static inline void rl_unlock(void) { __sync_lock_release(&ring_lock); }

static void wake_all(void);
int smp_submit(smp_job_fn fn, void *arg) {
    if (n_online < 2 || !fn) return -1;
    int rc = -1;
    rl_lock();
    if (r_head - r_tail < RING) {
        ring[r_head % RING].fn = fn; ring[r_head % RING].arg = arg;
        r_head++;
        __sync_fetch_and_add(&jobs_pending, 1);
        rc = 0;
    }
    rl_unlock();
    wake_all();
    return rc;
}

static int take_job(job_t *out) {
    int got = 0;
    if (r_head == r_tail) return 0;
    rl_lock();
    if (r_head != r_tail) { *out = ring[r_tail % RING]; r_tail++; got = 1; }
    rl_unlock();
    return got;
}

void smp_wait_all(void) {
    job_t j;
    /* the BSP helps drain the queue rather than idling */
    while (jobs_pending) {
        if (take_job(&j)) { j.fn(j.arg); __sync_fetch_and_add(&jobs_on[0], 1); __sync_fetch_and_sub(&jobs_pending, 1); }
        else __asm__ volatile("pause");
    }
}

typedef struct { void (*fn)(void *, u32); void *arg; u32 lo, hi; } pfor_t;
static void pfor_job(void *p) { pfor_t *c = p; for (u32 i = c->lo; i < c->hi; i++) c->fn(c->arg, i); }

void smp_parallel_for(u32 n, void (*fn)(void *, u32), void *arg) {
    u32 cpus = n_online;
    if (cpus < 2 || n < 2) { for (u32 i = 0; i < n; i++) fn(arg, i); return; }
    static pfor_t chunks[SMP_MAX_CPUS];
    u32 per = (n + cpus - 1) / cpus, used = 0;
    for (u32 lo = 0; lo < n; lo += per, used++) {
        chunks[used].fn = fn; chunks[used].arg = arg;
        chunks[used].lo = lo; chunks[used].hi = lo + per < n ? lo + per : n;
        if (smp_submit(pfor_job, &chunks[used])) pfor_job(&chunks[used]);
    }
    smp_wait_all();
}

/* ---- programs on the APs --------------------------------------------------- */
#define VEC_AP   0xF0                    /* to an AP: look at stop / pull / job */
#define VEC_BSP  0xF1                    /* to the BSP: a thread is back */
typedef struct {
    volatile u32 job, done;              /* the BSP counts job up, the AP makes done equal */
    volatile u32 pull;                   /* the job to be brought back whatever it does */
    volatile u32 stop, held, go;         /* stop: wait until go has the same number; held: it waits */
    volatile u32 asleep;
    registers_t *frame; void *sse;       /* the thread: its registers, at the top of its kernel stack */
    u64 cr3, fs, gs, cr2;
    u64 fs_now, gs_now, since;
    bool ready;
} __attribute__((aligned(64))) ap_t;
static ap_t aps[SMP_MAX_CPUS];
u64 smp_ap_rsp[SMP_MAX_CPUS];            /* the entry stubs keep a program's rsp here for a moment */
volatile u32 smp_bsp_mode;               /* SMP_BSP_* */
u64 smp_spin = 400000;                   /* cycles an idle processor looks out for work before it sleeps */
static u64 s_cr0, s_cr3, s_cr4, s_efer;  /* the BSP's */
typedef struct { u32 r0; u64 rsp0, rsp1, rsp2, r1, ist[7], r2; u16 r3, iomap; } __attribute__((packed)) ap_tss_t;
static ap_tss_t ap_tss[SMP_MAX_CPUS] __attribute__((aligned(16)));
static u64 ap_gdt[SMP_MAX_CPUS][8] __attribute__((aligned(16)));
static idt_entry_t ap_idt[256] __attribute__((aligned(16)));
extern u64 gdt[8];
static inline u64 tsc_now(void) { u32 l, h; __asm__ volatile("rdtsc" : "=a"(l), "=d"(h)); return ((u64)h << 32) | l; }
static void icr_send(u32 from, u32 apic_id, u32 low);
static void ap_kick(u32 c);
void cpustat_ap_start(u32, u64); void cpustat_ap_busy(u32, u64);

/* 256 entries of 16 bytes, and one system call entry per processor. */
extern const u8 smp_ap_vectors[], smp_ap_syscalls[];
__asm__(
    ".text\n.balign 16\n.global smp_ap_vectors\nsmp_ap_vectors:\n"
    ".set v, 0\n.rept 256\n .balign 16\n"
    " .if (v != 8) && (v != 10) && (v != 11) && (v != 12) && (v != 13) && (v != 14) && (v != 17)\n  pushq $0\n .endif\n"
    " pushq $v\n jmp smp_ap_common\n .set v, v + 1\n.endr\n"
    ".balign 16\nsmp_ap_common:\n"
    "  push %rax; push %rbx; push %rcx; push %rdx; push %rsi; push %rdi; push %rbp; push %r8\n"
    "  push %r9; push %r10; push %r11; push %r12; push %r13; push %r14; push %r15\n"
    "  cld\n"
    /* lowmap.h: this code runs at HIGH_ALIAS, on a stack there. A program's twin map: on to the kernel's */
    "  mov %cr3, %rax; movabs $0xFFFF800000000000, %rbx; mov 257*8(%rax,%rbx), %rcx\n"
    "  test $2, %cl; jz 1f\n  and $-4096, %rcx; mov %rcx, %cr3\n1:\n"
    "  mov %rsp, %rdi\n  mov $smp_ap_trap, %eax\n  call *%rax\n"
    ".global smp_ap_return\nsmp_ap_return:\n"
    "  testb $3, 144(%rsp); jz 2f\n"               /* on into a program: its twin, if it has one */
    "  mov %cr3, %rax; movabs $0xFFFF800000000000, %rbx; mov 257*8(%rax,%rbx), %rax\n"
    "  test %rax, %rax; jz 2f\n  test $2, %al; jnz 2f\n  mov %rax, %cr3\n2:\n"
    "  pop %r15; pop %r14; pop %r13; pop %r12; pop %r11; pop %r10; pop %r9; pop %r8\n"
    "  pop %rbp; pop %rdi; pop %rsi; pop %rdx; pop %rcx; pop %rbx; pop %rax\n"
    "  add $16, %rsp\n  iretq\n"
    ".balign 64\n.global smp_ap_syscalls\nsmp_ap_syscalls:\n"
    ".set c, 0\n.rept 8\n .balign 64\n"
    " mov %rsp, smp_ap_rsp + 8 * c(%rip)\n movabs $(ap_stacks + (c + 1) * 16384 + 0xFFFF800000000000), %rsp\n"
    " pushq $0x23\n pushq smp_ap_rsp + 8 * c(%rip)\n pushq %r11\n pushq $0x1B\n pushq %rcx\n pushq $0\n pushq $0x81\n"
    " jmp smp_ap_common\n .set c, c + 1\n.endr\n");
_Static_assert(SMP_MAX_CPUS == 8 && AP_STACK_SZ == 16384 && HIGH_ALIAS == 0xFFFF800000000000ULL && LOW_TWIN == 257, "the stubs above count on it");
extern const u8 smp_ap_return[];

/* ---- rows of pixels for whoever is free (gui/par.h) ------------------------- */
#define PAR_LEAST 60000                  /* pixels: less is done before anybody has noticed */
#define PAR_BAND  20000
#define PAR_WAKE  250000                 /* pixels worth the time it takes to wake the others */
typedef void (*par_fn)(void *arg, i32 y0, i32 y1);
static struct {
    par_fn fn; void *arg; i32 end, grain;
    volatile i32 next;
    volatile u32 open;                   /* the number of the work that is under way; 0: none */
    volatile u32 owner;                  /* whose, task + 1 */
    volatile u32 bad;                    /* one of the others met a fault */
} s_par __attribute__((aligned(64)));
static struct { volatile u32 in; u32 seen, crew; } __attribute__((aligned(64))) s_hand[SMP_MAX_CPUS];
static volatile u32 s_crew;              /* counts up at both ends: odd while there is a crew */
static volatile u64 s_crew_at;           /* since when: nobody stays awake for a frame that never ends */
#define CREW_MOST 100000000ull           /* cycles, some 25 ms */
static inline bool crew_on(void) { return (s_crew & 1) && (i64)(tsc_now() - s_crew_at) < (i64)CREW_MOST; }
static void __attribute__((noreturn)) ap_loop(u32 me);
static void __attribute__((noreturn)) ap_again(u32 me) {
    __asm__ volatile("mov %0, %%rsp\n xor %%ebp, %%ebp\n call *%1\n" : : "r"(ap_stacks[me] + AP_STACK_SZ), "r"(ap_loop), "D"((u64)me));
    __builtin_unreachable();
}
static void ap_hold(ap_t *a) {           /* the BSP changes this program's pages: wait */
    while (a->stop != a->go) { a->held = a->stop; __asm__ volatile("pause"); }
}
/* A word of the program's memory, or false: it is not there now, and the kernel sees to it. */
extern const u8 smp_peek_at[], smp_peek_bad[];
bool __attribute__((noinline, noclone)) smp_peek(u64 at, u32 *v) {
    u32 ok = 1, x = 0;
    __asm__ volatile(".global smp_peek_at, smp_peek_bad\nsmp_peek_at: movl (%2), %0\n jmp 1f\nsmp_peek_bad: xorl %1, %1\n1:" : "+r"(x), "+r"(ok) : "r"(at) : "memory", "cc");
    *v = x;
    return ok != 0;
}
bool lx_quick(registers_t *r);                       /* linux/lx_quick.c */
static volatile u32 s_rung;                          /* the BSP has been rung and has not looked yet: once is enough */
void smp_bsp_heard(void) { __sync_lock_test_and_set(&s_rung, 0); __sync_synchronize(); }
#ifdef CAREOS_QA_WL
volatile u32 smp_qa_quick[2];                        /* calls answered here; rings spared */
#endif
static void ap_finish(ap_t *a, u32 me) {
    cpustat_ap_busy(me, tsc_now() - a->since);
    a->done = a->job;
    __sync_synchronize();
    if (smp_bsp_mode != SMP_BSP_ASLEEP && smp_bsp_mode != SMP_BSP_BUSY) return;
    if (!__sync_lock_test_and_set(&s_rung, 1)) icr_send(me, bsp_lapic_id, 0x4000 | VEC_BSP);
#ifdef CAREOS_QA_WL
    else __sync_fetch_and_add(&smp_qa_quick[1], 1);
#endif
}
/* A program's thread stops here, for whatever reason (interrupts off, on this processor's stack). */
void smp_ap_trap(registers_t *r) {
    r = (registers_t *)((u64)(uintptr_t)r & ~HIGH_ALIAS);
    u32 me = (u32)(((u64)(uintptr_t)r - (u64)(uintptr_t)ap_stacks) / AP_STACK_SZ);
    ap_t *a = &aps[me];
    if (r->int_no == 0xFF) return;
    if (r->int_no == VEC_AP) {
        lwr(L_EOI, 0);
        if (!(r->cs & 3)) return;                    /* woken: the loop looks what there is */
        if (a->stop != a->go) { ap_hold(a); __asm__ volatile("mov %0, %%cr3" : : "r"(a->cr3) : "memory"); }
        if (a->pull != a->job) return;
    } else if (!(r->cs & 3)) {
        if (r->int_no == 2) return;
        if (r->int_no == 14 && r->rip == (u64)(uintptr_t)smp_peek_at) { r->rip = (u64)(uintptr_t)smp_peek_bad; return; }
        if (s_hand[me].in) { s_par.bad = 1; s_par.next = s_par.end; __sync_synchronize(); s_hand[me].in = 0; ap_again(me); }
        smp_log("[smp] CPU %u: exception %u at %lx\n", me, (u32)r->int_no, r->rip);
        kernel_panic(0x5C1F, "a fault in the kernel on another processor");
    }
    if (r->int_no == 0x81 && a->pull != a->job && lx_quick(r)) {
#ifdef CAREOS_QA_WL
        __sync_fetch_and_add(&smp_qa_quick[0], 1);
#endif
        return;
    }
    if (r->int_no == 14) { u64 v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); a->cr2 = v; }
    kmemcpy(a->frame, r, sizeof *r);
    fpu_save(a->sse);
    __asm__ volatile("mov %0, %%cr3" : : "r"(s_cr3) : "memory");       /* the program's pages may go now */
    ap_finish(a, me);
    ap_again(me);
}
/* What was mapped lately is in the twin as well. Entries go with the whole map only. */
static void twin_fill(u64 cr3) {
    u64 *d = (u64 *)(uintptr_t)cr3, *t = (u64 *)(uintptr_t)(d[LOW_TWIN] & ~0xFFFULL);
    if (!t) return;
    for (u32 i = 1; i < 256; i++) if ((t[i] ^ d[i]) & ~0x60ULL) t[i] = d[i];
    t[0] = d[LOW_SLOT];
}
static void ap_enter(ap_t *a, u32 me) {
    a->since = tsc_now();
    if (!a->ready) {                                 /* the first thread: this processor becomes like the BSP */
        a->ready = true;
        __asm__ volatile("mov %0, %%cr0" : : "r"(s_cr0));
        __asm__ volatile("mov %0, %%cr4" : : "r"(s_cr4));
        wrmsr64(0xC0000080, s_efer);
        wrmsr64(0xC0000081, (u64)0x08 << 32);
        wrmsr64(0xC0000082, HIGH_ALIAS + (u64)(uintptr_t)smp_ap_syscalls + 64 * me);
        wrmsr64(0xC0000084, 0x47700);
        __asm__ volatile("mov %0, %%ds; mov %0, %%es; mov %0, %%fs; mov %0, %%gs" : : "r"(0x23));
        wrmsr64(0xC0000100, 0); wrmsr64(0xC0000101, 0);
    }
    ap_hold(a);
    if (a->pull == a->job) { a->frame->int_no = VEC_AP; ap_finish(a, me); return; }
    twin_fill(a->cr3);
    __asm__ volatile("mov %0, %%cr3" : : "r"(a->cr3) : "memory");
    if (a->fs != a->fs_now) { a->fs_now = a->fs; wrmsr64(0xC0000100, a->fs); }
    if (a->gs != a->gs_now) { a->gs_now = a->gs; wrmsr64(0xC0000101, a->gs); }
    fpu_load(a->sse);
    __asm__ volatile("mov %0, %%rsp\n jmp *%1\n" : : "r"(HIGH_ALIAS + (u64)(uintptr_t)a->frame), "r"(HIGH_ALIAS + (u64)(uintptr_t)smp_ap_return));
    __builtin_unreachable();
}
/* Waking a processor is dear in a virtual machine (some 50 us of the one that does it).
 * One that was woken soon after it fell asleep looks out for longer the next time, up to
 * SPIN_MOST times as long; one that slept well goes to sleep earlier again. */
#define SPIN_MOST 8u

#ifdef CAREOS_QA_WL
u32 par_qa_off; u32 par_qa[4];           /* works, bands in all, bands done by others, wakes */
#endif
u32 par_me(void) {
    u64 sp; __asm__ volatile("mov %%rsp, %0" : "=r"(sp));
    u64 d = sp - (u64)(uintptr_t)ap_stacks;
    return d < sizeof ap_stacks ? (u32)(d / AP_STACK_SZ) : 0;
}
static bool par_band(void) {
    i32 y = __sync_fetch_and_add(&s_par.next, s_par.grain);
    if (y >= s_par.end) return false;
    s_par.fn(s_par.arg, y, s_par.end - y > s_par.grain ? y + s_par.grain : s_par.end);
    return true;
}
/* An idle processor sees work: true if it did some. */
static bool par_help(ap_t *a, u32 me) {
    u32 n = s_par.open;
    if (!n || n == s_hand[me].seen) return false;
    s_hand[me].in = 1;
    __sync_synchronize();
    n = s_par.open;
    if (n) {
        u64 t = tsc_now(); u32 round = 0x1F80, bands = 0;
        if (s_hand[me].crew != s_crew) { s_hand[me].crew = s_crew; __asm__ volatile("mov %0, %%cr3" : : "r"(s_cr3) : "memory"); }      /* nothing old in its translations */
        __asm__ volatile("ldmxcsr %0" : : "m"(round));
        s_hand[me].seen = n;
        while (a->job == a->done && par_band()) bands++;             /* a program's thread comes first */
        cpustat_ap_busy(me, tsc_now() - t);
#ifdef CAREOS_QA_WL
        __sync_fetch_and_add(&par_qa[2], bands);
#endif
        (void)bands;
    }
    __sync_synchronize();
    s_hand[me].in = 0;
    return n != 0;
}
static void par_close(void) {
    s_par.open = 0;
    __sync_synchronize();
    for (u32 c = 1; c < n_madt_cpus; c++) while (s_hand[c].in) __asm__ volatile("pause");
    __sync_synchronize();
    s_par.owner = 0;
}
void par_rows(i32 y0, i32 y1, i32 w, par_fn fn, void *arg) {
    static u32 count;
    if (y0 >= y1) return;
    if (w < 1) w = 1;
    bool alone = n_online < 2 || (i64)(y1 - y0) * w < PAR_LEAST || par_me() != 0;
#ifdef CAREOS_QA_WL
    alone |= par_qa_off != 0;
#endif
    if (alone || !__sync_bool_compare_and_swap(&s_par.owner, 0, (u32)task_self_index() + 1)) { fn(arg, y0, y1); return; }
    i32 grain = PAR_BAND / w;
    s_par.fn = fn; s_par.arg = arg; s_par.end = y1; s_par.grain = grain < 4 ? 4 : grain; s_par.next = y0; s_par.bad = 0;
    __sync_synchronize();
    if (!++count) count = 1;
    s_par.open = count;
    u32 mine = 0;
    while (par_band()) mine++;
    par_close();
    if (s_par.bad) fn(arg, y0, y1);      /* here a fault ends the app, not the machine */
#ifdef CAREOS_QA_WL
    par_qa[0]++; __sync_fetch_and_add(&par_qa[1], mine);
#endif
}
void par_crew(u32 px) {
    if (n_online < 2 || px < PAR_WAKE || crew_on()) return;
    s_crew_at = tsc_now();
    s_crew += s_crew & 1 ? 2 : 1;
    __sync_synchronize();
    u64 f; __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    for (u32 c = 1; c < n_online; c++) if (aps[c].asleep) {
        ap_kick(c);
#ifdef CAREOS_QA_WL
        par_qa[3]++;
#endif
    }
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}
void par_rest(void) { if (s_crew & 1) s_crew++; }
void par_drop(void) {
    if (s_par.owner != (u32)task_self_index() + 1) return;
    s_par.next = s_par.end;
    par_close();
}
static void __attribute__((noreturn)) ap_loop(u32 me) {
    ap_t *a = &aps[me]; job_t j;
    static u32 wide[SMP_MAX_CPUS];           /* how many times smp_spin, + 1 */
    u64 t0 = tsc_now();
    for (;;) {
        if (a->job != a->done) { ap_enter(a, me); t0 = tsc_now(); }
        else if (take_job(&j)) {
            u64 s = tsc_now();
            j.fn(j.arg);
            cpustat_ap_busy(me, tsc_now() - s);
            __sync_fetch_and_add(&jobs_on[me], 1);
            __sync_fetch_and_sub(&jobs_pending, 1);
            t0 = tsc_now();
        } else if (par_help(a, me)) t0 = tsc_now();
        else if (crew_on()) { __asm__ volatile("pause"); t0 = tsc_now(); }
        else if (tsc_now() - t0 < smp_spin * (wide[me] + 1)) __asm__ volatile("pause");
        else {
            a->asleep = 1;
            __sync_synchronize();
            u64 s = tsc_now();
            if (a->job == a->done && r_head == r_tail && !crew_on()) __asm__ volatile("sti; hlt; cli" ::: "memory");
            a->asleep = 0;
            if (a->job != a->done && tsc_now() - s < smp_spin * SPIN_MOST) wide[me] = wide[me] * 2 + 1 < SPIN_MOST ? wide[me] * 2 + 1 : SPIN_MOST - 1;
            else wide[me] /= 2;
        }
    }
}
void smp_ap_main(void) {
    fpu_init_other();
    cpu_load_tables();
    wrmsr64(0x277, bsp_pat);
    lwr(L_SVR, lrd(L_SVR) | 0x1FF);                   /* enable local APIC, spurious vector 0xFF */
    u32 me = lapic_to_cpu[(lrd(L_ID) >> 24) & 0xFF];
    /* its own tables: a stack for traps, and where they go */
    kmemcpy(ap_gdt[me], gdt, sizeof ap_gdt[me]);
    ap_tss_t *t = &ap_tss[me];
    t->rsp0 = HIGH_ALIAS + (u64)(uintptr_t)(ap_stacks[me] + AP_STACK_SZ); t->iomap = sizeof *t;
    u64 b = HIGH_ALIAS + (u64)(uintptr_t)t;
    ap_gdt[me][5] = (sizeof *t - 1) | (b & 0xFFFFFF) << 16 | 0x89ULL << 40 | (b >> 24 & 0xFF) << 56;
    ap_gdt[me][6] = b >> 32;
    gdt_ptr_t gp = { sizeof ap_gdt[me] - 1, HIGH_ALIAS + (u64)(uintptr_t)ap_gdt[me] };
    idt_ptr_t ip = { sizeof ap_idt - 1, HIGH_ALIAS + (u64)(uintptr_t)ap_idt };
    __asm__ volatile("lgdt %0\n lidt %1\n ltr %%ax" : : "m"(gp), "m"(ip), "a"((u16)(5 * 8)));
    cpustat_ap_start(me, tsc_now());
    __sync_fetch_and_add(&n_online, 1);
    ap_started_flag = 1;
    ap_again(me);
}

/* ---- the BSP's side: called with interrupts off ---------------------------- */
static void ap_kick(u32 c) { icr_send(0, cpu_lapic_id[c], 0x4000 | VEC_AP); }
static void wake_all(void) { for (u32 c = 1; c < n_madt_cpus; c++) if (aps[c].asleep) ap_kick(c); }
u32  smp_user_cpus(void) { return n_online - 1; }
bool smp_user_back(u32 c) { return aps[c].job == aps[c].done; }
bool smp_user_awake(u32 c) { return !aps[c].asleep; }
u64  smp_user_cr2(u32 c) { return aps[c].cr2; }
void smp_user_run(u32 c, registers_t *frame, void *sse, u64 cr3, u64 fs, u64 gs) {
    ap_t *a = &aps[c];
    a->frame = frame; a->sse = sse; a->cr3 = cr3; a->fs = fs; a->gs = gs;
    __asm__ volatile("" ::: "memory");
    a->job++;
    __sync_synchronize();
#ifdef CAREOS_QA_WL
    { extern u64 sched_qa[12]; u64 t = tsc_now(); if (a->asleep) { ap_kick(c); sched_qa[5] += tsc_now() - t; sched_qa[6]++; } }
#else
    if (a->asleep) ap_kick(c);
#endif
}
void smp_user_pull(u32 c) {
    ap_t *a = &aps[c];
    if (a->pull == a->job || a->job == a->done) return;
    a->pull = a->job;
    __sync_synchronize();
    ap_kick(c);
}
void smp_self_kick(void) { icr_send(0, bsp_lapic_id, 0x4000 | VEC_BSP); }
void smp_bsp_eoi(void) { lwr(L_EOI, 0); }
/* The local timer, for waits that end between two ticks. How fast it counts is
 * measured against the ticks once. */
#define FINE_SPAN 64u                    /* ticks */
static u32 s_fine_at, s_fine_ms;         /* s_fine_ms: counts in a millisecond; 0: not known yet */
void smp_fine_tick(void) {
    if (s_fine_ms || !lapic) return;
    u32 t = timer_get_ticks();
    if (!s_fine_at) { lwr(L_TDIV, 0x3); lwr(L_TIMER, 0x10000 | SMP_VEC_FINE); lwr(L_TINIT, 0xFFFFFFFFu); s_fine_at = t; return; }      /* by 16, masked */
    if (t - s_fine_at < FINE_SPAN) return;
    u32 n = 0xFFFFFFFFu - lrd(L_TNOW), ms = (t - s_fine_at) * (1000u / PIT_HZ);
    lwr(L_TINIT, 0); lwr(L_TIMER, SMP_VEC_FINE);
    s_fine_ms = n / ms; if (!s_fine_ms) s_fine_ms = 1;
    smp_log("[smp] own timer: %u counts in a millisecond\n", s_fine_ms);
}
bool smp_fine_arm(u32 us) {
    if (s_fine_ms < 100) return false;
    u32 n = (u32)((u64)us * s_fine_ms / 1000);
    lwr(L_TINIT, n ? n : 1);
    return true;
}
/* Nobody runs in this address space until smp_vm_go: its pages change. */
u32 smp_vm_stop(u64 cr3) {
    u32 who = 0;
    for (u32 c = 1; c < n_madt_cpus; c++) {
        ap_t *a = &aps[c];
        if (a->job == a->done || a->cr3 != cr3) continue;
        a->stop++; who |= 1u << c;
        __sync_synchronize();
        ap_kick(c);
    }
    for (u32 c = 1; who >> c; c++)
        if (who >> c & 1) while (aps[c].held != aps[c].stop && aps[c].job != aps[c].done) __asm__ volatile("pause");
    return who;
}
void smp_vm_go(u32 who) { for (u32 c = 1; who >> c; c++) if (who >> c & 1) aps[c].go = aps[c].stop; }

/* ---- ACPI ----------------------------------------------------------------- */
typedef struct { char sig[4]; u32 len; u8 rev, csum; char oem[6], oemt[8]; u32 oemrev, cid, crev; } __attribute__((packed)) sdt_t;

static int mem_eq(const void *a, const void *b, u32 n) {
    const u8 *x = a, *y = b; for (u32 i = 0; i < n; i++) if (x[i] != y[i]) return 0; return 1;
}
static int sum_ok(const void *p, u32 n) { u8 s = 0; for (u32 i = 0; i < n; i++) s += ((const u8 *)p)[i]; return s == 0; }

static const u8 *find_rsdp(void) {
    u32 ebda = (u32)(*(volatile u16 *)0x40E) << 4;
    u32 lo[2] = { ebda, 0xE0000 }, hi[2] = { ebda + 1024, 0x100000 };
    for (int r = 0; r < 2; r++) {
        if (r == 0 && (ebda < 0x80000 || ebda >= 0xA0000)) continue;
        for (u32 a = lo[r]; a + 20 <= hi[r]; a += 16)
            if (mem_eq((const void *)(uintptr_t)a, "RSD PTR ", 8) && sum_ok((const void *)(uintptr_t)a, 20))
                return (const u8 *)(uintptr_t)a;
    }
    return NULL;
}

static const sdt_t *find_table(const u8 *rsdp, const char *sig) {
    u8 rev = rsdp[15];
    u32 rsdt = *(const u32 *)(rsdp + 16);
    if (rev >= 2) {
        u64 x = *(const u64 *)(rsdp + 24);
        if (x && x < 0x100000000ULL) {
            const sdt_t *h = (const sdt_t *)(uintptr_t)x;
            u32 n = (h->len - sizeof(sdt_t)) / 8;
            const u64 *e = (const u64 *)(h + 1);
            for (u32 i = 0; i < n; i++)
                if (e[i] < 0x100000000ULL && mem_eq((const void *)(uintptr_t)e[i], sig, 4)) return (const sdt_t *)(uintptr_t)e[i];
            return NULL;
        }
    }
    if (!rsdt) return NULL;
    const sdt_t *h = (const sdt_t *)(uintptr_t)rsdt;
    u32 n = (h->len - sizeof(sdt_t)) / 4;
    const u32 *e = (const u32 *)(h + 1);
    for (u32 i = 0; i < n; i++)
        if (mem_eq((const void *)(uintptr_t)e[i], sig, 4)) return (const sdt_t *)(uintptr_t)e[i];
    return NULL;
}

static void parse_madt(const sdt_t *m) {
    const u8 *p = (const u8 *)(m + 1) + 8, *end = (const u8 *)m + m->len;
    while (p + 2 <= end) {
        u8 type = p[0], len = p[1];
        if (len < 2) break;
        if (type == 0 && len >= 8 && (p[4] & 3) && n_madt_cpus < SMP_MAX_CPUS)   /* enabled | online-capable */
            cpu_lapic_id[n_madt_cpus++] = p[3];
        p += len;
    }
}

/* In a virtual machine every touch of these registers leaves it, some 15 us each. So
 * whom it goes to is only written when it is somebody else, and whether the last
 * message is out is only asked when that was a moment ago. from: this processor. */
static void icr_send(u32 from, u32 apic_id, u32 low) {
    static struct { u32 to; u64 at; } last[SMP_MAX_CPUS] __attribute__((aligned(64)));     /* to: + 1 */
    if (last[from].at && tsc_now() - last[from].at < 40000)
        for (u32 i = 0; i < 1000000 && (lrd(L_ICRL) & (1u << 12)); i++) __asm__ volatile("pause");
    if (last[from].to != apic_id + 1) { lwr(L_ICRH, apic_id << 24); last[from].to = apic_id + 1; }
    lwr(L_ICRL, low);
    last[from].at = tsc_now();
}

static void delay_us(u32 us) {                 /* interrupt-independent delay: port 0x80 write ~1us */
    for (u32 i = 0; i < us; i++) __asm__ volatile("outb %%al, $0x80" : : "a"(0));
}

void smp_init(void) {
    const u8 *rsdp = find_rsdp();
    if (!rsdp) { serial_write("[smp] no ACPI RSDP, staying single-core\n"); return; }
    const sdt_t *madt = find_table(rsdp, "APIC");
    if (!madt) { serial_write("[smp] no MADT, staying single-core\n"); return; }
    parse_madt(madt);
    smp_log("[smp] MADT: %u CPU(s)\n", n_madt_cpus);
    /* VirtualBox runs a machine's clocks on its last processor: busy there, time
     * stands still. It does not always say that it is one, so the last processor
     * is left alone wherever there are more than two. */
    if (n_madt_cpus > 2) n_madt_cpus--;
    if (n_madt_cpus < 2) return;

    paging_map_mmio(LAPIC_BASE, 0x1000);
    lapic = (volatile u8 *)(uintptr_t)LAPIC_BASE;
    bsp_lapic_id = (lrd(L_ID) >> 24) & 0xFF;
    smp_log("[smp] as the firmware left it: svr %x lint0 %x lint1 %x\n", lrd(L_SVR), lrd(L_LINT0), lrd(L_LINT1));
    /* The old interrupt controller keeps reaching this processor, through its
     * local one ("virtual wire"): not every firmware sets that up. */
    lwr(L_SVR, lrd(L_SVR) | 0x1FF);
    lwr(L_LINT0, 0x700);                              /* ExtINT */
    lwr(L_LINT1, 0x400);                              /* NMI */
    bsp_pat = rdmsr64(0x277);

    for (u32 i = 0; i < n_madt_cpus; i++) lapic_to_cpu[cpu_lapic_id[i]] = (u8)i;
    /* give the BSP index 0 regardless of its position in the MADT */
    u32 bi = lapic_to_cpu[bsp_lapic_id];
    if (bi != 0) {
        u8 other = cpu_lapic_id[0];
        cpu_lapic_id[bi] = other; cpu_lapic_id[0] = (u8)bsp_lapic_id;
        lapic_to_cpu[bsp_lapic_id] = 0; lapic_to_cpu[other] = (u8)bi;
    }

    u32 tlen = (u32)(smp_tramp_end - smp_tramp_start);
    kmemcpy((void *)(uintptr_t)TRAMP_PHYS, smp_tramp_start, tlen);
    u32 *td = (u32 *)(uintptr_t)(TRAMP_PHYS + (u32)(smp_tramp_data - smp_tramp_start));
    u64 cr3, cr4;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    td[0] = (u32)cr3; td[2] = (u32)cr4;
    td[3] = (u32)rdmsr64(0xC0000080);
    td[4] = (u32)(uintptr_t)smp_ap_main;

    s_cr3 = cr3; s_cr4 = cr4; s_efer = rdmsr64(0xC0000080) | 1;
    __asm__ volatile("mov %%cr0, %0" : "=r"(s_cr0));
    for (u32 v = 0; v < 256; v++) {
        u64 at = HIGH_ALIAS + (u64)(uintptr_t)smp_ap_vectors + 16 * v;
        ap_idt[v] = (idt_entry_t){ .base_low = (u16)at, .selector = 0x08, .flags = v == 3 || v == 4 || v == 0x80 ? 0xEE : 0x8E,
                                   .base_mid = (u16)(at >> 16), .base_high = (u32)(at >> 32) };
    }
    for (u32 c = 1; c < n_madt_cpus; c++) {
        u32 id = cpu_lapic_id[c];
        td[1] = (u32)(uintptr_t)(ap_stacks[c] + AP_STACK_SZ);
        ap_started_flag = 0;
        __sync_synchronize();
        icr_send(0, id, 0x00004500);              /* INIT, level assert */
        delay_us(10000);
        icr_send(0, id, 0x00000600 | (TRAMP_PHYS >> 12));   /* SIPI */
        delay_us(300);
        icr_send(0, id, 0x00000600 | (TRAMP_PHYS >> 12));   /* SIPI (second) */
        for (u32 t = 0; t < 200000 && !ap_started_flag; t++) delay_us(1);
        if (!ap_started_flag) { smp_log("[smp] CPU %u (apic %u) did not start\n", c, id); n_madt_cpus = c; break; }     /* those before it do */
        else smp_log("[smp] CPU %u (apic %u) online\n", c, id);
    }
    smp_log("[smp] %u CPU(s) online\n", n_online);
}

#ifdef CAREOS_BLK_SELFTEST
static u64 st_part[64];
static void st_work(void *arg, u32 i) {
    (void)arg; u64 s = 0;
    for (u32 k = 0; k < 200000; k++) s += (u64)k * (i + 1);
    st_part[i] = s;
}
void smp_selftest(void) {
    u64 want = 0;
    for (u32 i = 0; i < 32; i++) { u64 s = 0; for (u32 k = 0; k < 200000; k++) s += (u64)k * (i + 1); want += s; }
    kmemset(st_part, 0, sizeof st_part);
    smp_parallel_for(32, st_work, 0);
    u64 got = 0; for (u32 i = 0; i < 32; i++) got += st_part[i];
    smp_log("[smp-test] cpus=%u parallel sum %s\n", smp_cpu_count(), got == want ? "MATCH" : "MISMATCH");
    for (u32 c = 0; c < smp_cpu_count(); c++) smp_log("[smp-test] cpu%u ran %u job(s)\n", c, smp_jobs_run_on(c));
}
#else
void smp_selftest(void) {}
#endif
#endif
