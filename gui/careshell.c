/* gui/careshell.c -- the shell task and what happens when it dies (careshell.h). */
#include "careshell.h"
#include "par.h"
#include "shellguard.h"
#include "latecursor.h"
#include "damage.h"
#include "keychord.h"
#include "klog.h"
#include "crash.h"

#define SHELL_FIRST_MS 32u             /* so long it goes before everyone else */
#define POST_MAX 8

static int s_idx = -1;                 /* its task_create index; -1 before the desktop */
static task_t *s_gui, *s_shell;
static volatile bool s_work, s_done, s_dead, s_busy;
static volatile u32 s_t0, s_held0;
static void (*s_fn)(void *);
static void *s_arg;
static shellguard_t s_guard;
static bool s_told;

static struct { void (*num)(u32, u32); void (*text)(const char *); u32 a, b; char s[128]; } s_post[POST_MAX];
static u32 s_nposts;

/* What killed it, for the log. */
static struct { u32 vector; u64 rip, cr2; registers_t regs; } s_why;
#define WHY_HUNG 0xFFFFFFFFu

static void shell_task(void) {
    for (;;) {
        task_block_unless(&s_work);
        if (!s_work) continue;
        s_work = false;
        s_fn(s_arg);
        s_done = true;
        task_wake((int)s_gui->id - 1);
    }
}

static __attribute__((noreturn, used)) void shell_die(void) {
    s_dead = s_done = true;
    task_wake((int)s_gui->id - 1);
    task_exit();
}

/* The interrupted task continues in shell_die, at the top of its own stack. */
static void send_to_die(registers_t *r) {
    par_drop();
    r->rsp = task_stack_top(s_idx) - 8;              /* as if called: rsp % 16 == 8 */
    r->rip = (u64)(uintptr_t)shell_die;
}

bool careshell_fault(registers_t *r) {
    u32 v = (u32)r->int_no;
    if (!s_busy || s_dead || task_current() != s_shell || (r->cs & 3) != 0 || !(r->rflags & 0x200)) return false;
    if (v == 1 || v == 2 || v == 3 || v == 8 || v == 18 || v > 19) return false;
    u64 cr2 = 0;
    if (v == 14) __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
    s_why.vector = v; s_why.rip = r->rip; s_why.cr2 = cr2; s_why.regs = *r; s_why.regs.rbp = 0;
    send_to_die(r);
    return true;
}

void careshell_irq(registers_t *r) {
    if (!s_busy || s_done || s_dead) return;
    u32 t = timer_ms() - s_t0;
    if (t >= SHELL_FIRST_MS) task_set_high(s_idx, false);      /* a long job shares the machine again */
    if (task_held(s_shell) || t - (task_held_ms(s_shell) - s_held0) < SHELL_HANG_MS || task_current() != s_shell || (r->cs & 3) != 0) return;
    s_why.vector = WHY_HUNG; s_why.rip = r->rip; s_why.cr2 = 0; s_why.regs = *r; s_why.regs.rbp = 0;
    send_to_die(r);
}

void careshell_start(void) {
    if (s_idx >= 0) return;
    s_gui = task_current();
    int t = task_create("careshell", shell_task);
    if (t < 0) { serial_write("  [shell] no task for CareShell: it runs in the desktop\n"); return; }
    s_shell = task_get((u32)t + 1);
    s_idx = t;
}

bool careshell_up(void) {
    if (s_idx < 0) return true;
    if (!s_dead) return true;
    if (!task_has_exited(s_idx) || !shellguard_may_start(&s_guard, timer_ms())) return false;
    s_work = s_done = false;
    if (!task_restart(s_idx, shell_task)) return false;
    s_dead = false;
    klog(KLOG_NOTICE, "shell", "CareShell started again");
    serial_write("  [shell] started again\n");
    return true;
}
bool careshell_busy(void) { return s_busy; }
u32  careshell_deaths(void) { return s_guard.total; }

static void mourn(void) {
    bool hung = s_why.vector == WHY_HUNG;
    shellguard_died(&s_guard, timer_ms());
    char why[64];
    if (hung) ksprintf(why, "did not answer for %u s", SHELL_HANG_MS / 1000u);
    else ksprintf(why, "exception %u", s_why.vector);
    klog(KLOG_ERR, "shell", "CareShell died: %s at rip=0x%llx cr2=0x%llx", why, (unsigned long long)s_why.rip, (unsigned long long)s_why.cr2);
    crash_info_t ci; kmemset(&ci, 0, sizeof ci);
    ci.tid = s_shell->id;
    kstrcpy(ci.name, "CareShell");
    ci.exit_signal = hung ? SIGKILL : crash_signal_for_vector(s_why.vector);
    ci.exit_code = 128 + ci.exit_signal;
    ci.vector = hung ? 0xFFFF : s_why.vector; ci.fault_addr = s_why.cr2; ci.fault_rip = s_why.rip;
    ci.err_code = s_why.regs.err_code; ci.time_ms = timer_ms(); ci.kernel_mode = true;
    crash_log_record(&ci);
    char b[120];
    ksprintf(b, "  [shell] CareShell died (%s); the desktop carries on\n", why);
    serial_write(b);
    launcher_open = false;
    s_nposts = 0;                                        /* half a decision is none */
    shelf_reset();
    gui_damage_full();
    s_told = false;
}

bool careshell_call(void (*fn)(void *), void *arg) {
    if (s_idx < 0 || task_current() != s_gui || s_busy) { fn(arg); return true; }
    if (!careshell_up()) return false;
    gfx_ctx_t ctx;
    gfx_ctx_save(&ctx);
    s_fn = fn; s_arg = arg;
    s_done = false; s_t0 = timer_ms(); s_held0 = task_held_ms(s_shell);
    s_busy = true;
    __asm__ volatile ("" ::: "memory");
    s_work = true;
    task_set_high(s_idx, true);
    task_wake(s_idx);
    while (!s_done) task_block_unless(&s_done);
    s_busy = false;
    if (!s_dead) {
        if (s_guard.total && !s_told) {                  /* it works again: say so once */
            s_told = true;
            notify_push("CareOS", "The desktop's bars stopped working and were started again. Your windows were not touched.", g_theme->ac);
        }
        return true;
    }
    gfx_target_end(&ctx);                                /* it may have been drawing somewhere else */
    mourn();
    return false;
}

/* ---- What the shell wants done ------------------------------------------------ */
static bool direct(void) { return s_idx < 0 || task_current() != s_shell; }
void careshell_post(void (*fn)(u32, u32), u32 a, u32 b) {
    if (direct()) { fn(a, b); return; }
    if (s_nposts == POST_MAX) return;
    s_post[s_nposts].num = fn; s_post[s_nposts].text = NULL; s_post[s_nposts].a = a; s_post[s_nposts++].b = b;
}
void careshell_post_text(void (*fn)(const char *), const char *s) {
    if (direct()) { fn(s); return; }
    if (s_nposts == POST_MAX) return;
    s_post[s_nposts].num = NULL; s_post[s_nposts].text = fn;
    kstrncpy(s_post[s_nposts].s, s, sizeof s_post[0].s - 1);
    s_post[s_nposts++].s[sizeof s_post[0].s - 1] = 0;
}
void careshell_flush(void) {
    for (u32 i = 0; i < s_nposts; i++) {                 /* one may run a dialog, which draws frames */
        if (s_post[i].num) s_post[i].num(s_post[i].a, s_post[i].b);
        else { char t[sizeof s_post[0].s]; kstrcpy(t, s_post[i].s); s_post[i].text(t); }
    }
    s_nposts = 0;
}

/* ---- QA ------------------------------------------------------------------------ */
#ifdef CAREOS_QA_AUTOLOGIN
static void qa_crash(void *a) { (void)a; *(volatile u64 *)0xDEAD000000000000ull = 1; }
static void qa_hang(void *a)  { (void)a; for (;;) __asm__ volatile ("pause"); }
bool careshell_qa_key(char c) {
    if (!(keyboard_ctrl_held() && keyboard_alt_held())) return false;
    char k = key_chord_letter(c);
    if (k != 'y' && k != 'u') return false;
    klog(KLOG_NOTICE, "qa", "making CareShell %s", k == 'y' ? "fault" : "hang");
    careshell_call(k == 'y' ? qa_crash : qa_hang, NULL);
    return true;
}
#else
bool careshell_qa_key(char c) { (void)c; return false; }
#endif
