/* gui/appguard.c -- see appguard.h.
 *
 * How the unwind works. APPGUARD_BEGIN pushes a frame and setjmp()s into it.
 * When a CPU exception arrives in ring 0, isr_handler (kernel/gdt_idt.c) asks
 * appguard_fault() first. If the GUI task is inside a guarded call, the
 * exception frame is rewritten so that the iretq "returns" into
 * appguard_bounce() on a fresh part of the guarded stack, and that longjmp()s
 * back to the guard point. The WM then carries on as if the app's function
 * had returned; appguard_poll() does the rest outside the WM's own code.
 *
 * What is caught: a fault (divide error, invalid opcode, general protection,
 * page fault, stack-segment, x87/SIMD error, alignment) raised while the GUI
 * task runs a built-in app's draw, key, click or close function with
 * interrupts enabled.
 *
 * What is not, and why:
 *  - faults with interrupts disabled: that is either IRQ context or code
 *    holding an irq-save lock (the heap, the log ring); unwinding would leave
 *    the lock held or an interrupt half-handled, so those still panic;
 *  - a double fault (a blown kernel stack), NMI and machine checks;
 *  - faults in shell code outside the app calls (the Shelf, Home, the WM);
 *  - an app that loops forever or corrupts memory without faulting: there is
 *    no preemptive watchdog for the GUI task and no memory protection between
 *    built-in apps -- they share the kernel's address space;
 *  - state the app changed before faulting (its own heap blocks may leak).
 * Ring-3 programs are separate processes and were already isolated
 * (kernel/crash.c kills just the task). */
#include "kernel.h"
#include "gui.h"
#include "klog.h"
#include "crash.h"
#include "keychord.h"
#include "shellext.h"
#include "appguard.h"
#include "par.h"
#include "fassoc.h"
#include "../apps/drafts.h"
#include "../kernel/trustlog.h"

ag_frame_t g_ag_stack[AG_DEPTH];
static volatile int g_ag_depth;
static volatile int s_unwinding;

int appguard_push(struct window *w) {
    int i = g_ag_depth;
    if (i >= AG_DEPTH) return -1;
    g_ag_stack[i].w = w;
    g_ag_stack[i].task = task_current();
    g_ag_depth = i + 1;
    return i;
}
int  appguard_depth(void) { return g_ag_depth; }
void appguard_pop(int frame) { if (frame >= 0 && frame < AG_DEPTH) g_ag_depth = frame; }

/* -- the crash being handled ------------------------------------------------- */
static struct {
    volatile bool pending;
    u32      iid;
    app_id_t app;
    char     title[32];
    rect_t   rect;
    u32      vector;
    u64      rip, cr2;
    registers_t regs;
} s_crash;
static u32 s_total;

static const char *const VEC_NAME[20] = {
    "Divide Error", "Debug", "NMI", "Breakpoint", "Overflow", "Bound Range", "Invalid Opcode",
    "No FPU", "Double Fault", "Coprocessor", "Bad TSS", "Segment Not Present", "Stack Fault",
    "General Protection", "Page Fault", "Reserved", "x87 Error", "Alignment Check",
    "Machine Check", "SIMD Error" };

__attribute__((noreturn, used)) static void appguard_bounce(long frame) {
    s_unwinding = 0;
    longjmp(g_ag_stack[frame].jb, 1);
}

static bool recoverable_vector(u32 v) {
    return v == 0 || v == 4 || v == 5 || v == 6 || v == 7 || v == 12 || v == 13 || v == 14 ||
           v == 16 || v == 17 || v == 19;
}

/* Called by isr_handler for every exception before it considers a panic. */
bool appguard_fault(registers_t *r) {
    int depth = g_ag_depth;
    if (depth <= 0 || s_unwinding || s_crash.pending) return false;
    if ((r->cs & 3) != 0 || !recoverable_vector((u32)r->int_no)) return false;
    if (!(r->rflags & 0x200)) return false;              /* IRQ context or a lock held: not safe */
    int i = depth - 1;
    if (g_ag_stack[i].task != task_current()) return false;
    s_unwinding = 1;

    window_t *w = (window_t *)g_ag_stack[i].w;
    s_crash.vector = (u32)r->int_no;
    s_crash.rip = r->rip;
    { u64 cr2 = 0; if (r->int_no == 14) __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2)); s_crash.cr2 = cr2; }
    s_crash.regs = *r;
    s_crash.regs.rbp = 0;                                /* the stack below is reused: no backtrace walk */
    if (w) {
        s_crash.iid = w->instance_id;
        s_crash.app = w->app;
        for (u32 k = 0; k < sizeof s_crash.title - 1; k++) { s_crash.title[k] = w->title[k]; if (!w->title[k]) break; }
        s_crash.title[sizeof s_crash.title - 1] = '\0';
        s_crash.rect = w->maximized ? w->restore_rect : w->rect;
    } else {
        s_crash.iid = 0; s_crash.app = APP_NONE; s_crash.title[0] = '\0';
    }
    s_crash.pending = true;

    /* Resume in appguard_bounce(i) on the guarded stack, well below the guard
     * point's frame (everything there belonged to the abandoned calls). */
    u64 sp = ((u64)g_ag_stack[i].jb[6] - 4096u) & ~0xFull;
    r->rsp = sp - 8;                                     /* as if called: rsp % 16 == 8 at entry */
    par_drop();
    r->rip = (u64)(uintptr_t)appguard_bounce;
    r->rdi = (u64)i;
    return true;
}

/* -- after the unwind ------------------------------------------------------------ */
static window_t *find_window(u32 iid) {
    window_t *w = iid ? wm_find_instance(iid) : NULL;
    return w && w->active ? w : NULL;
}

static bool s_force_close;
bool appguard_force_closing(void) { return s_force_close; }

/* Windows closed after a fault: their app's own close function is skipped
 * (wm_finish_close), since it would run on the state that just faulted. */
static u32 s_dead[4];
static u32 s_dead_next;
bool appguard_crashed(const struct window *w) {
    if (!w || !w->instance_id) return false;
    for (u32 i = 0; i < 4; i++) if (s_dead[i] == w->instance_id) return true;
    return false;
}

static u32 s_session_ms;
void appguard_session_started(void) { s_session_ms = timer_ms() ? timer_ms() : 1; }

static void app_display_name(app_id_t app, const char *title, char *out, u32 cap) {
    const char *n = fassoc_app_name(app);
    if (!n || !n[0]) n = title && title[0] ? title : "The app";
    kstrncpy(out, n, cap - 1); out[cap - 1] = '\0';
}

static bool handle_crash(void) {
    s_total++;
    char name[32];
    app_display_name(s_crash.app, s_crash.title, name, sizeof name);
    const char *vn = s_crash.vector < 20 ? VEC_NAME[s_crash.vector] : "Exception";

    /* 1. Log it: the kernel log, the crash ring (Monitor), a report file. */
    klog(KLOG_ERR, "crash", "%s quit unexpectedly: %s at rip=0x%llx cr2=0x%llx", name, vn,
         (unsigned long long)s_crash.rip, (unsigned long long)s_crash.cr2);
    {
        crash_info_t ci; kmemset(&ci, 0, sizeof ci);
        task_t *t = task_current();
        ci.tid = t ? t->id : 0;
        kstrncpy(ci.name, name, sizeof ci.name - 1);
        ci.exit_signal = crash_signal_for_vector(s_crash.vector);
        ci.exit_code = 128 + ci.exit_signal;
        ci.vector = s_crash.vector; ci.fault_addr = s_crash.cr2; ci.fault_rip = s_crash.rip;
        ci.err_code = s_crash.regs.err_code; ci.time_ms = timer_ms(); ci.kernel_mode = true;
        crash_log_record(&ci);
        char reason[72];
        ksprintf(reason, "%s in %s (built-in app, desktop kept)", vn, name);
        log_crash_report(name, reason, &s_crash.regs, NULL, 0);
    }

    /* 2. Keep its unsaved text, close the window. Both may touch the app's own
     * (possibly broken) state, so they run guarded too. */
    window_t *w = find_window(s_crash.iid);
    bool kept = false;
    if (w) {
        APPGUARD_BEGIN(w)
            kept = app_salvage(w);
        APPGUARD_END();
        if (s_crash.pending && find_window(s_crash.iid)) {
            s_dead[s_dead_next++ & 3] = s_crash.iid;
            s_force_close = true;
            wm_close(w);
            s_force_close = false;
        }
    }
    app_id_t app = s_crash.app;
    rect_t rect = s_crash.rect;
    char title[32]; kstrcpy(title, s_crash.title);
    s_crash.pending = false;              /* from here on a new fault is a new crash */

    /* 3. Tell the person, calmly, and offer to start it again. */
    char head[64], msg[200];
    ksprintf(head, "%s quit unexpectedly", name);
    if (kept) ksprintf(msg, "CareOS closed it so the rest of your desktop keeps working. "
                            "Your unsaved text was kept and comes back when %s opens again.", name);
    else      ksprintf(msg, "CareOS closed it so the rest of your desktop keeps working. "
                            "Nothing else was affected.");
    int r = dialog_choice_warn(head, msg, "Close", "Reopen", 1);
    if (r == 1 && app != APP_NONE) {
        window_t *nw = wm_open(app, title[0] ? title : name, rect.x, rect.y, rect.w, rect.h);
        if (nw) wm_focus(nw);
    }
    return true;
}

static bool handle_panic_note(void) {
    panic_note_t p;
    if (!s_session_ms || timer_ms() - s_session_ms < 1500 || !trustlog_panic_pending(&p)) return false;
    trustlog_panic_ack();                 /* once, even if the dialog is dismissed */
    static const char *const MON[13] = { "", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    char when[32] = "";
    if (p.when.year && p.when.month >= 1 && p.when.month <= 12)
        ksprintf(when, " on %u %s at %02u:%02u", p.when.day, MON[p.when.month], p.when.hour, p.when.minute);
    char msg[400];                        /* fixed text ~190 + msg 96 + task 32 */
    ksprintf(msg, "The last session stopped%s because of a problem inside CareOS (%s%s%s). "
                  "Files saved to the disk are safe, and the Editor brings back any unsaved changes it had kept.",
             when, p.msg, p.task[0] ? ", in " : "", p.task);
    dialog_message("CareOS restarted after a problem", msg);
    klog(KLOG_NOTICE, "trust", "showed the last-boot panic note: %s", p.msg);
    return true;
}

bool appguard_poll(void) {
    if (s_crash.pending) return handle_crash();
    return handle_panic_note();
}

/* -- QA ----------------------------------------------------------------------------- */
bool appguard_qa_key(struct window *w, char c) {
#ifdef CAREOS_QA_AUTOLOGIN
    if (!(keyboard_ctrl_held() && keyboard_alt_held())) return false;
    char k = key_chord_letter(c);
    if (k == 'k' && keyboard_shift_held())             /* a real kernel panic (panic note test) */
        kernel_panic(0xC0DE, "QA test panic (Ctrl+Alt+Shift+K)");
    if (k == 'k') {                       /* the focused app faults (general protection) */
        if (!w) return true;
        klog(KLOG_NOTICE, "qa", "Ctrl+Alt+K: making the focused app fault");
        /* The same unwind as a fault in the app's own key handler: a
         * non-canonical store raises #GP inside a guarded call. */
        APPGUARD_BEGIN(w)
            volatile u64 *bad = (volatile u64 *)0xDEAD000000000000ull;
            *bad = 1;
        APPGUARD_END();
        return true;
    }
    if (k == 'j') { extern void trustlog_qa_fake_panic(void); trustlog_qa_fake_panic(); s_session_ms = 1; return true; }
    return false;
#else
    (void)w; (void)c;
    return false;
#endif
}
