/* gui/hang.c -- the "Not responding" watchdog. See hang.h for what it can and
 * cannot do. */
#include "hang.h"
#include "par.h"
#include "wl/wl_apps.h"
#include "ui.h"
#include "tokens.h"
#include "damage.h"
#include "latecursor.h"

#define HANG_MARKS 8

const char *shell_app_name(app_id_t app);    /* gui/taskbar.c */

static jmp_buf s_jb;
static struct {
    volatile bool armed;
    volatile u32  start;         /* timer_ms when the guarded call began */
    volatile u32  paused_ms;     /* time spent in modal dialogs during it */
    volatile u32  pause_at;
    volatile u32  pause_depth;
    u32           inst;          /* instance id of the window being called */
    u32           held0;         /* task_held_ms then */
    task_t       *task;          /* the desktop's task */
    gfx_buffer_t *target;        /* drawing target to put back after an unwind */
} G;
static u32 s_marked[HANG_MARKS];  /* instance ids of windows marked not responding */

jmp_buf *hang_jb(void) { return &s_jb; }

static int mark_slot(u32 inst) {
    for (int i = 0; i < HANG_MARKS; i++) if (inst && s_marked[i] == inst) return i;
    return -1;
}

bool hang_is_hung(const window_t *w) { return w && mark_slot(w->instance_id) >= 0; }

void hang_forget(const window_t *w) {
    int i = w ? mark_slot(w->instance_id) : -1;
    if (i >= 0) s_marked[i] = 0;
}

static void mark(u32 inst) {
    if (mark_slot(inst) >= 0) return;
    for (int i = 0; i < HANG_MARKS; i++) if (!s_marked[i]) { s_marked[i] = inst; return; }
    s_marked[0] = inst;
}

int hang_begin(window_t *w, bool force) {
    if (!w) return 2;
    if (G.armed) return 2;                     /* nested: the outer guard covers it */
    if (!force && hang_is_hung(w)) return 0;
    G.inst = w->instance_id;
    G.task = task_current();
    G.target = g_target;
    G.paused_ms = 0;
    G.start = timer_ms();
    G.held0 = task_held_ms(G.task);
    __asm__ volatile ("" ::: "memory");
    G.armed = true;
    return 1;
}

void hang_end(void) { G.armed = false; }
bool hang_in_app(void) { return G.armed && !G.pause_depth; }

void hang_pause(bool on) {
    latecursor_drop();                         /* a dialog draws the screen itself */
    if (on) { if (G.pause_depth++ == 0) G.pause_at = timer_ms(); }
    else if (G.pause_depth) { if (--G.pause_depth == 0) G.paused_ms += timer_ms() - G.pause_at; }
}

/* Runs on the desktop's own stack, in place of the stuck code (see hang_irq). */
static __attribute__((noreturn, used)) void hang_escape(void) {
    G.armed = false;
    G.pause_depth = 0;
    mark(G.inst);
    net_lock_drop();                           /* it may have been waiting for an answer */
    g_target = G.target;                       /* an app may have been drawing off screen */
    gfx_clear_clip_base();
    gui_damage_full();
    serial_write("  [hang] an app stopped responding; its call was interrupted\n");
    longjmp(s_jb, 1);
}

void hang_irq(registers_t *r) {
    if (!G.armed || G.pause_depth || task_current() != G.task || (r->cs & 3) != 0) return;
    if (task_held(G.task) || timer_ms() - G.start - G.paused_ms - (task_held_ms(G.task) - G.held0) < HANG_MS) return;
    G.armed = false;
    par_drop();
    /* Return from this interrupt into hang_escape, on a fresh 16-byte aligned
     * spot below the interrupted stack (as if called: rsp % 16 == 8). */
    r->rsp = ((r->rsp - 512) & ~(u64)15) - 8;
    r->rip = (u64)(uintptr_t)hang_escape;
}

/* ---- the marked window ------------------------------------------------------ */
typedef struct { rect_t card, wait, close; } hang_layout_t;

static void hang_layout(i32 x, i32 y, i32 wd, i32 ht, hang_layout_t *L) {
    i32 cw = wd - 48 < 400 ? wd - 48 : 400, ch = 168;
    if (cw < 200) cw = wd - 8;
    L->card = rect_make(x + (wd - cw) / 2, y + (ht - ch) / 2, cw, ch);
    i32 bw = 96, by = L->card.y + ch - TK_SP_6 - TK_BTN_H;
    L->close = rect_make(L->card.x + cw - TK_SP_6 - bw, by, bw, TK_BTN_H);
    L->wait  = rect_make(L->close.x - TK_SP_2 - bw, by, bw, TK_BTN_H);
}

void hang_draw(window_t *w, i32 x, i32 y, i32 wd, i32 ht) {
    gfx_rect(x, y, wd, ht, g_theme->pane);
    gfx_rect_blend(x, y, wd, ht, g_theme->scrim, (u8)(g_theme->scrim_alpha / 2));     /* the window dims */
    hang_layout_t L; hang_layout(x, y, wd, ht, &L);
    ui_shadow(L.card, TK_R_WINDOW, true);
    ui_card(L.card);
    char t[64];
    ksprintf(t, "%s is not responding", shell_win_name(w));
    i32 tx = L.card.x + TK_SP_6, ty = L.card.y + TK_SP_6, tw = L.card.w - 2 * TK_SP_6;
    gfx_str_role_fit(tx, ty, tw, t, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    ty += gfx_role_line_h(FONT_ROLE_UI, 2) + TK_SP_2;
    gfx_str_role_fit(tx, ty, tw, "It stopped answering for 6 seconds.", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    ty += gfx_role_line_h(FONT_ROLE_UI, 1);
    gfx_str_role_fit(tx, ty, tw, "Wait to give it another try, or close it.", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    i32 mx, my; wm_pointer(&mx, &my);
    ui_button(L.wait, "Wait", UI_BTN_SECONDARY, rect_contains(L.wait, mx, my) ? UI_HOVER : UI_NORMAL);
    ui_button(L.close, "Close", UI_BTN_DANGER, rect_contains(L.close, mx, my) ? UI_HOVER : UI_NORMAL);
}

bool hang_click(window_t *w, i32 mx, i32 my) {
    if (!hang_is_hung(w)) return false;
    rect_t cr = wm_client_rect(w);
    hang_layout_t L; hang_layout(cr.x + 1, cr.y, cr.w - 2, cr.h - 1, &L);
    if (rect_contains(L.wait, mx, my)) { hang_forget(w); gui_damage_full(); }
    else if (rect_contains(L.close, mx, my)) { wm_close(w); gui_damage_full(); }
    return true;                                /* every click in a marked window stops here */
}

#ifdef CAREOS_QA_AUTOLOGIN
void hang_qa_key(window_t *w, char c) {
    static char last[8];
    static const char word[] = "hangnow";
    for (int i = 0; i < 6; i++) last[i] = last[i + 1];
    last[6] = c; last[7] = 0;
    for (int i = 0; i < 7; i++) if (last[i] != word[i]) return;
    last[6] = 0;
    serial_write("  [hang] QA: spinning in the key handler\n");
    (void)w;
    for (;;) __asm__ volatile ("pause");
}
#else
void hang_qa_key(window_t *w, char c) { (void)w; (void)c; }
#endif
