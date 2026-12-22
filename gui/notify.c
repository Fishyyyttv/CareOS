/* CareOS gui/notify.c -- notifications (visual-system spec §12).
 *
 * One store feeds both views: toasts (top-right, 5 s, stacked) and the
 * Notification Center column (history, "Clear all"). A notification carries
 * the sending app (for its icon and name), a title, a body and up to two
 * action buttons. Do Not Disturb keeps notifications in the history but
 * suppresses their toasts. Glide-in motion arrives with phase 5. */
#include "pip/pip.h"
#include "kernel.h"
#include "audio_mixer.h"
#include "canvas.h"
#include "careshell.h"
#include "gui.h"
#include "ui.h"
#include "shellext.h"
#include "../apps/notif_prefs.h"

void shellprefs_notif_changed(void);           /* gui/shellprefs.c: save ~/.shell */

#define NOTE_MAX    40         /* the history: a bounded ring, the oldest drops off */
#define TOAST_MAX      3
/* Next toast: 340 wide, 12 padding, 14 radius, a 30 px icon, small buttons. */
#define CARD_W       TK_TOAST_W
#define CARD_PAD      12
#define CARD_R        TK_R_POP
#define ACTION_H      TK_BTN_SM_H
#define CARD_ICON     30
#define CARD_TEXT_X   (CARD_ICON + 11)

typedef struct {
    bool     active;
    bool     toast;            /* still showing as a toast */
    app_id_t app;
    char     title[48];
    char     body[160];
    char     act[2][20];
    void   (*on_action)(u32 which);
    u32      born_ms;
    u32      seq;              /* newest first */
    u32      id;               /* handle returned by notify_post() */
    char     app_name[20];     /* third-party sender name; overrides the app_id label */
    u32      snooze_ms;        /* reminders: action 0 re-posts after this long */
    u8       flow;             /* the Flow it belongs to (its app's window, else the Flow in front) */
    bool     held;             /* waiting in Later: Focus was on, or it came from another Flow */
    bool     unread;           /* not yet seen in the Notification Center */
    u8       hh, mm;           /* local wall-clock time it arrived */
} note_t;

/* Delivery results (so a publishing app can ask what the user did). */
#define RESULT_RING 24
static struct { u32 id; int res; } s_results[RESULT_RING];
static u32 s_result_next = 0, s_next_id = 1;
static void record_result(u32 id, int res) {
    if (!id) return;
    s_results[s_result_next % RESULT_RING].id = id;
    s_results[s_result_next % RESULT_RING].res = res;
    s_result_next++;
}

/* Scheduled (not yet shown) notifications. */
#define SCHED_MAX 16
typedef struct {
    bool used; u32 id; u32 due_ms;
    app_id_t app; char app_name[20];
    char title[48], body[160], act[2][20];
    u32 snooze_ms;
} sched_t;
static sched_t s_sched[SCHED_MAX];

static note_t notes[NOTE_MAX];
static u32    note_seq = 0;
static bool   s_focus_hold = false;      /* the Flow in front has Focus on: hold for Later */
static notif_prefs_t s_np;               /* Do Not Disturb + muted apps (per user, ~/.shell) */

/* Apps that have sent something this session, for Settings > Notifications. */
#define SENDER_MAX 16
static notify_sender_t s_senders[SENDER_MAX];
static u32 s_nsenders;
static bool   s_center_visible = false;   /* toasts hide while the center shows */

static const char *app_label_id(app_id_t app) {
    switch (app) {
    case APP_TERMINAL: return "Terminal";  case APP_NOTES:    return "Notes";
    case APP_FILES:    return "Files";     case APP_SYSMON:   return "Monitor";
    case APP_CALC:     return "Calculator";case APP_ABOUT:    return "About";
    case APP_HELP:     return "Help";      case APP_BROWSER:  return "Browser";
    case APP_SETTINGS: return "Settings";  case APP_PKGMGR:   return "CareHub";
    case APP_EDITOR:   return "CareStudio";    case APP_PAINT:    return "Paint";
    case APP_CLOCK:    return "Clock";     case APP_NETMON:   return "NetMon";
    case APP_CALENDAR: return "Calendar";
    case APP_LINUX:    return "Linux";
    case APP_USERS:    return "Users";     case APP_MAZE:     return "Maze";
    case APP_3D:       return "Wolf3D";    case APP_DOOM:     return "Doom";
    case APP_PIP:      return "Pip";
    case APP_PHOTOS:   return "Photos";
    case APP_TIMELINE: return "Activity";
    case APP_THEMESTUDIO: return "Theme Studio";
    default:           return "CareOS";
    }
}

static void copy(char *dst, const char *src, u32 max) {
    u32 i = 0;
    if (src) for (; src[i] && i + 1 < max; i++) dst[i] = src[i];
    dst[i] = '\0';
}
static const char *note_label(const note_t *n) { return n->app_name[0] ? n->app_name : app_label_id(n->app); }

/* ---- Store ----------------------------------------------------------------- */
static u32 push_note(app_id_t app, const char *app_name, const char *title, const char *body,
                     const char *action0, const char *action1, void (*on_action)(u32 which),
                     u32 id, u32 snooze_ms) {
    note_t *n = NULL;
    for (u32 i = 0; i < NOTE_MAX; i++) if (!notes[i].active) { n = &notes[i]; break; }
    if (!n) {                                  /* full: drop the oldest */
        n = &notes[0];
        for (u32 i = 1; i < NOTE_MAX; i++) if (notes[i].seq < n->seq) n = &notes[i];
    }
    kmemset(n, 0, sizeof(*n));
    n->active = true;
    /* Later: a notification from another Flow, or one that arrives while Focus
     * is on, waits instead of interrupting. It is released by notify_release(). */
    n->app = app;
    copy(n->app_name, app_name, sizeof(n->app_name));
    {
        window_t *aw = app != APP_NONE ? wm_find_app(app) : NULL;
        n->flow = (u8)((aw && aw->desktop != 0xFF) ? aw->desktop : g_current_desktop);
        /* Do Not Disturb and muted apps: kept in the list, no banner, no sound. */
        np_route_t rt = np_route(&s_np, note_label(n), s_focus_hold, n->flow != g_current_desktop);
        n->held = rt.held;
        n->toast = rt.toast;
        if (rt.sound) audio_notify_beep();
    }
    n->unread = true;
    {
        rtc_time_t t; clock_read_local(&t);
        n->hh = (u8)t.hour; n->mm = (u8)t.minute;
    }
    {
        const char *lab = note_label(n);
        bool seen = false;
        for (u32 i = 0; i < s_nsenders; i++) if (!kstrcmp(s_senders[i].name, lab)) { seen = true; break; }
        if (!seen && s_nsenders < SENDER_MAX) {
            copy(s_senders[s_nsenders].name, lab, sizeof(s_senders[0].name));
            s_senders[s_nsenders].app = app;
            s_nsenders++;
        }
    }
    copy(n->title, title, sizeof(n->title));
    copy(n->body, body, sizeof(n->body));
    copy(n->act[0], action0, sizeof(n->act[0]));
    copy(n->act[1], action1, sizeof(n->act[1]));
    n->on_action = on_action;
    n->born_ms = timer_ms();
    n->seq = ++note_seq;
    n->id = id ? id : s_next_id++;
    n->snooze_ms = snooze_ms;
    return n->id;
}

void notify_push_ex(app_id_t app, const char *title, const char *body,
                    const char *action0, const char *action1, void (*on_action)(u32 which)) {
    push_note(app, NULL, title, body, action0, action1, on_action, 0, 0);
}

/* ---- Publishing API (apps, syscalls) ----------------------------------------- */
static sched_t *sched_alloc(void) {
    for (u32 i = 0; i < SCHED_MAX; i++) if (!s_sched[i].used) return &s_sched[i];
    return NULL;
}
static bool sched_add(u32 id, u32 delay_ms, app_id_t app, const char *app_name, const char *title,
                      const char *body, const char *a0, const char *a1, u32 snooze_ms) {
    sched_t *s = sched_alloc();
    if (!s) return false;
    kmemset(s, 0, sizeof *s);
    s->used = true; s->id = id; s->due_ms = timer_ms() + delay_ms; s->app = app; s->snooze_ms = snooze_ms;
    copy(s->app_name, app_name, sizeof s->app_name);
    copy(s->title, title, sizeof s->title); copy(s->body, body, sizeof s->body);
    copy(s->act[0], a0, sizeof s->act[0]);  copy(s->act[1], a1, sizeof s->act[1]);
    return true;
}

/* Returns a handle (> 0), or 0 when the schedule table is full. delay_ms > 0
 * schedules it; the toast appears then (honouring Do Not Disturb at that time). */
u32 notify_post(const notify_spec_t *sp) {
    if (!sp) return 0;
    u32 id = s_next_id++;
    const char *a0 = sp->action0, *a1 = sp->action1;
    if (sp->snooze_ms && (!a0 || !a0[0])) { a0 = "Snooze"; a1 = "Dismiss"; }
    if (sp->delay_ms) {
        return sched_add(id, sp->delay_ms, sp->app, sp->app_name, sp->title, sp->body, a0, a1, sp->snooze_ms) ? id : 0;
    }
    push_note(sp->app, sp->app_name, sp->title, sp->body, a0, a1, sp->on_action, id, sp->snooze_ms);
    return id;
}

/* Reminder at a wall-clock time today (or tomorrow if already past). */
u32 notify_post_at(const notify_spec_t *sp, u32 hour, u32 minute) {
    rtc_time_t t;
    clock_read_local(&t);
    i32 now_s = (i32)t.hour * 3600 + (i32)t.minute * 60 + (i32)t.second;
    i32 tgt_s = (i32)(hour % 24) * 3600 + (i32)(minute % 60) * 60;
    i32 d = tgt_s - now_s;
    if (d <= 0) d += 86400;
    notify_spec_t c = *sp;
    c.delay_ms = (u32)d * 1000u;
    return notify_post(&c);
}

bool notify_cancel(u32 id) {
    bool hit = false;
    for (u32 i = 0; i < SCHED_MAX; i++) if (s_sched[i].used && s_sched[i].id == id) { s_sched[i].used = false; hit = true; }
    for (u32 i = 0; i < NOTE_MAX; i++)
        if (notes[i].active && notes[i].id == id) { notes[i].active = false; notes[i].toast = false; hit = true; }
    if (hit) record_result(id, NOTIFY_RES_DISMISSED);
    return hit;
}

int notify_result(u32 id) {
    for (u32 k = 0; k < RESULT_RING; k++) {
        u32 idx = (s_result_next + RESULT_RING - 1 - k) % RESULT_RING;
        if (s_results[idx].id == id) return s_results[idx].res;
    }
    return NOTIFY_RES_PENDING;
}

u32 notify_scheduled_count(void) {
    u32 c = 0;
    for (u32 i = 0; i < SCHED_MAX; i++) if (s_sched[i].used) c++;
    return c;
}

static void sched_run(void) {
    u32 now = timer_ms();
    for (u32 i = 0; i < SCHED_MAX; i++) {
        sched_t *s = &s_sched[i];
        if (!s->used || (i32)(now - s->due_ms) < 0) continue;
        s->used = false;
        push_note(s->app, s->app_name, s->title, s->body, s->act[0], s->act[1], NULL, s->id, s->snooze_ms);
    }
}

/* Legacy entry point: CareOS-wide notifications without an app or actions. */
void notify_push(const char *title, const char *body, u32 icon_color) {
    if (icon_color == g_theme->error) pip_event(PE_CONFUSED);   /* an error: Pip is puzzled */
    notify_push_ex(APP_NONE, title, body, NULL, NULL, NULL);
}

/* Do Not Disturb (the user's switch): banners and sounds stop, everything
 * still collects in the Notification Center. Saved per user. */
void notify_set_dnd(bool on) {
    bool changed = s_np.dnd != on;
    s_np.dnd = on;
    if (on) for (u32 i = 0; i < NOTE_MAX; i++) notes[i].toast = false;
    if (changed) shellprefs_notif_changed();
}
bool notify_dnd(void) { return s_np.dnd; }

/* Focus on the Flow in front: notifications wait in Later until it ends. */
void notify_set_focus_hold(bool on) { s_focus_hold = on; if (on) for (u32 i = 0; i < NOTE_MAX; i++) notes[i].toast = false; }

notif_prefs_t *notify_prefs(void) { return &s_np; }

bool notify_app_muted(const char *app) { return np_muted(&s_np, app); }
bool notify_set_app_muted(const char *app, bool muted) {
    if (!np_set_muted(&s_np, app, muted)) return false;
    if (muted) for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].active && !kstrcmp(note_label(&notes[i]), app)) notes[i].toast = false;
    shellprefs_notif_changed();
    return true;
}

/* Senders for Settings: the apps that notify in CareOS, then whoever else
 * sent something this session, then muted names not seen yet. */
static void add_sender(notify_sender_t *out, u32 *n, u32 max, const char *name, app_id_t app) {
    for (u32 k = 0; k < *n; k++) if (!kstrcmp(out[k].name, name)) return;
    if (*n >= max) return;
    copy(out[*n].name, name, sizeof(out[*n].name));
    out[*n].app = app;
    (*n)++;
}

u32 notify_senders(notify_sender_t *out, u32 max) {
    static const app_id_t KNOWN[] = { APP_CALENDAR, APP_CLOCK, APP_NONE, APP_FILES, APP_PKGMGR, APP_BROWSER };
    u32 n = 0;
    for (u32 i = 0; i < sizeof KNOWN / sizeof KNOWN[0]; i++) add_sender(out, &n, max, app_label_id(KNOWN[i]), KNOWN[i]);
    for (u32 i = 0; i < s_nsenders; i++) add_sender(out, &n, max, s_senders[i].name, s_senders[i].app);
    for (u32 i = 0; i < s_np.nmute; i++) add_sender(out, &n, max, s_np.mute[i], APP_NONE);
    return n;
}

u32 notify_unread_count(void) {
    u32 c = 0;
    for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].active && notes[i].unread) c++;
    return c;
}
void notify_mark_all_read(void) { for (u32 i = 0; i < NOTE_MAX; i++) notes[i].unread = false; }

/* Held notifications ("2 later" on the Shelf). */
u32 notify_later_count(void) {
    u32 c = 0;
    for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].active && notes[i].held) c++;
    return c;
}

/* Called when the Flow in front or its Focus switch changes: everything held
 * for this Flow arrives now, as a toast, unless Focus is on here. */
void notify_release(void) {
    if (s_focus_hold) return;
    u32 now = timer_ms();
    bool any = false;
    for (u32 i = 0; i < NOTE_MAX; i++) {
        note_t *n = &notes[i];
        if (!n->active || !n->held) continue;
        if (n->flow != g_current_desktop && n->flow < wm_desktop_count()) continue;
        n->held = false;
        if (s_np.dnd) continue;                  /* Do Not Disturb: it stays in the list, quietly */
        n->toast = true; n->born_ms = now;
        any = true;
    }
    if (any) audio_notify_beep();
}

void notify_dismiss(u32 id) {
    for (u32 i = 0; i < NOTE_MAX; i++)
        if (notes[i].active && notes[i].id == id) {
            record_result(id, NOTIFY_RES_DISMISSED);
            kmemset(&notes[i], 0, sizeof(notes[i]));
        }
}

u32 notify_count(void) {
    u32 c = 0;
    for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].active) c++;
    return c;
}

void notify_clear_all(void) {
    for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].active) record_result(notes[i].id, NOTIFY_RES_DISMISSED);
    kmemset(notes, 0, sizeof(notes));
}

void notify_tick(void) {
    u32 now = timer_ms();
    sched_run();
    for (u32 i = 0; i < NOTE_MAX; i++)
        if (notes[i].toast && now - notes[i].born_ms > NOTIFY_LIFE_MS) notes[i].toast = false;
}

bool notify_active(void) {
    if (s_center_visible) return false;
    for (u32 i = 0; i < NOTE_MAX; i++) if (notes[i].toast) return true;
    return false;
}

/* Up to `max` active notes, newest first; toasts_only limits to live toasts. */
static u32 ordered(note_t **out, u32 max, bool toasts_only) {
    note_t *all[NOTE_MAX];
    u32 n = 0;
    for (u32 i = 0; i < NOTE_MAX; i++)
        if (notes[i].active && (!toasts_only || notes[i].toast)) all[n++] = &notes[i];
    for (u32 i = 0; i < n; i++)
        for (u32 j = i + 1; j < n; j++)
            if (all[j]->seq > all[i]->seq) { note_t *t = all[i]; all[i] = all[j]; all[j] = t; }
    if (n > max) n = max;
    for (u32 i = 0; i < n; i++) out[i] = all[i];
    return n;
}

/* ---- Card layout + drawing -------------------------------------------------- */
static void when(u32 born, char *buf) {
    u32 s = (timer_ms() - born) / 1000u;
    if (s < 60) kstrcpy(buf, "now");
    else if (s < 3600) ksprintf(buf, "%u min ago", s / 60u);
    else ksprintf(buf, "%u hr ago", s / 3600u);
}

/* Split body into at most two lines that fit w; the second ends in "..." when cut. */
static u32 wrap_body(const char *s, i32 w, char out[2][96]) {
    out[0][0] = out[1][0] = '\0';
    if (!s || !s[0]) return 0;
    u32 len = (u32)kstrlen(s), cut = 0, last_space = 0;
    while (cut < len && cut < 95) {
        if (gfx_str_role_width_n(s, cut + 1, FONT_ROLE_UI, 1, FONT_W_REGULAR) > w) break;
        if (s[cut] == ' ') last_space = cut;
        cut++;
    }
    if (cut >= len) { copy(out[0], s, 96); return 1; }
    if (last_space > 0) cut = last_space;
    kmemcpy(out[0], s, cut);
    out[0][cut] = '\0';
    const char *rest = s + cut;
    while (*rest == ' ') rest++;
    copy(out[1], rest, 96);
    return 2;
}

static i32 card_h(const note_t *n) {
    char lines[2][96];
    u32 nl = wrap_body(n->body, CARD_W - CARD_PAD * 2 - CARD_TEXT_X - 24, lines);
    i32 text = gfx_role_line_h(FONT_ROLE_UI, 1) + 2 + (i32)nl * gfx_role_line_h(FONT_ROLE_UI, 1);
    if (text < CARD_ICON) text = CARD_ICON;
    return CARD_PAD + text + (n->act[0][0] ? 6 + ACTION_H : 0) + CARD_PAD;   /* button: margin-top 6 */
}

/* Small buttons under the text, left-aligned and sized to their labels. */
static rect_t action_rect(const note_t *n, rect_t card, u32 which) {
    i32 y = card.y + card.h - CARD_PAD - ACTION_H, x = card.x + CARD_PAD + CARD_TEXT_X;
    i32 w0 = gfx_str_role_width(n->act[0], FONT_ROLE_UI, 1, FONT_W_BOLD) + 20;
    i32 w1 = gfx_str_role_width(n->act[1], FONT_ROLE_UI, 1, FONT_W_BOLD) + 20;
    return which == 0 ? rect_make(x, y, w0, ACTION_H) : rect_make(x + w0 + 8, y, w1, ACTION_H);
}

static rect_t dismiss_rect(rect_t card) {
    return rect_make(card.x + card.w - CARD_PAD - 24, card.y + CARD_PAD, 24, 24);
}

/* Toast (Component library): popover surface, 30 px app icon, title in semibold,
 * body in the secondary colour, an optional small button, a dismiss button. */
static void draw_card(const note_t *n, rect_t r, const mouse_t *m) {
    ui_pop(r);
    ui_app_icon(ui_icon_for_app(n->app), r.x + CARD_PAD, r.y + CARD_PAD, CARD_ICON);
    i32 tx = r.x + CARD_PAD + CARD_TEXT_X, tw = r.w - CARD_PAD * 2 - CARD_TEXT_X - 24, y = r.y + CARD_PAD;

    gfx_str_role_fit(tx, y, tw, n->title[0] ? n->title : note_label(n), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    y += gfx_role_line_h(FONT_ROLE_UI, 1) + 2;
    char lines[2][96];
    u32 nl = wrap_body(n->body, tw, lines);
    for (u32 k = 0; k < nl; k++) {
        gfx_str_role_fit(tx, y, tw, lines[k], g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += gfx_role_line_h(FONT_ROLE_UI, 1);
    }

    bool two = n->act[1][0] != '\0';
    for (u32 a = 0; n->act[0][0] && a < (two ? 2u : 1u); a++) {
        rect_t b = action_rect(n, r, a);
        ui_button(b, n->act[a], UI_BTN_SECONDARY, ui_state_for(b, m, false, false));
    }
    /* .ib 24 with a 12 px x: --tx2, hover --hover and --tx. */
    rect_t d = dismiss_rect(r);
    bool dh = m && rect_contains(d, m->x, m->y);
    if (dh) gfx_rect_rounded(d.x, d.y, d.w, d.h, TK_R_CONTROL, tk_hover(g_theme->pop));
    ui_glyph(UI_GLYPH_CLOSE, d.x + (d.w - 12) / 2, d.y + (d.h - 12) / 2, 12, dh ? g_theme->ink : g_theme->dim);
}

/* Click on a card: an action runs its callback; anywhere else dismisses it. */
static void (*s_cb)(u32);
static void call_back(u32 a, u32 b) { (void)b; s_cb(a); }
static bool click_card(note_t *n, rect_t r, const mouse_t *m) {
    if (!rect_contains(r, m->x, m->y)) return false;
    bool two = n->act[1][0] != '\0';
    for (u32 a = 0; n->act[0][0] && a < (two ? 2u : 1u); a++) {
        if (!rect_contains(action_rect(n, r, a), m->x, m->y)) continue;
        void (*cb)(u32) = n->on_action;
        n->active = false;
        n->toast = false;
        record_result(n->id, (int)a);
        if (a == 0 && n->snooze_ms)      /* reminder: "Snooze" re-posts it */
            sched_add(n->id, n->snooze_ms, n->app, n->app_name, n->title, n->body,
                      n->act[0], n->act[1], n->snooze_ms);
        if (cb) { s_cb = cb; careshell_post(call_back, a, 0); }
        return true;
    }
    n->active = false;
    n->toast = false;
    record_result(n->id, NOTIFY_RES_DISMISSED);
    return true;
}

/* ---- Toasts ------------------------------------------------------------------
 * They slide up from the status corner: stacked above the Shelf at the right
 * edge, newest lowest. */
static i32 s_toast_mx = -1, s_toast_my = -1;
static i32 toast_x(void) { return (i32)SCREEN_W - 12 - CARD_W; }

/* Rise 16 px over 320 ms as it arrives (Arrive curve: ease-out). */
static i32 toast_rise(const note_t *n) {
    u32 age = timer_ms() - n->born_ms;
    if (age >= TK_T4 || motion_reduced()) return 0;
    u32 t = cdl_ease_out(age, TK_T4);            /* 0..256 */
    return (i32)(16u * (256u - t) / 256u);
}

void notify_draw(void) {
    if (s_center_visible) return;
    note_t *list[TOAST_MAX];
    u32 n = ordered(list, TOAST_MAX, true);
    i32 y = (i32)SCREEN_H - (canvas_on() ? 0 : TASKBAR_H) - 12;
    mouse_t m; kmemset(&m, 0, sizeof m); m.x = s_toast_mx; m.y = s_toast_my;
    for (u32 i = 0; i < n; i++) {
        i32 h = card_h(list[i]);
        y -= h;
        draw_card(list[i], rect_make(toast_x(), y + toast_rise(list[i]), CARD_W, h), &m);
        y -= 8;
    }
}

bool notify_toast_animating(void) {
    if (s_center_visible || motion_reduced()) return false;
    for (u32 i = 0; i < NOTE_MAX; i++)
        if (notes[i].toast && timer_ms() - notes[i].born_ms < TK_T4) return true;
    return false;
}

bool notify_handle_mouse(mouse_t *m) {
    if (!m) return false;
    s_toast_mx = m->x; s_toast_my = m->y;
    if (s_center_visible || !m->left_clicked) return false;
    note_t *list[TOAST_MAX];
    u32 n = ordered(list, TOAST_MAX, true);
    i32 y = (i32)SCREEN_H - (canvas_on() ? 0 : TASKBAR_H) - 12;
    for (u32 i = 0; i < n; i++) {
        i32 h = card_h(list[i]);
        y -= h;
        if (click_card(list[i], rect_make(toast_x(), y, CARD_W, h), m)) return true;
        y -= 8;
    }
    return false;
}

/* Everything in the store, newest first, for the Panel. */
u32 notify_items(notify_item_t *out, u32 max) {
    note_t *list[NOTE_MAX];
    u32 n = ordered(list, max < NOTE_MAX ? max : NOTE_MAX, false);
    for (u32 i = 0; i < n; i++) {
        out[i].id = list[i]->id;
        out[i].app = list[i]->app;
        out[i].flow = list[i]->flow;
        out[i].held = list[i]->held;
        out[i].unread = list[i]->unread;
        out[i].seq = list[i]->seq;
        {   /* "1:35 PM", or "13:35" with the 24-hour clock (as on the Shelf) */
            const careos_settings_t *cfg = settings_get();
            int h = list[i]->hh, m = list[i]->mm;
            if (cfg && cfg->clock_24h) ksprintf(out[i].clock, "%02d:%02d", h, m);
            else ksprintf(out[i].clock, "%d:%02d %s", h % 12 ? h % 12 : 12, m, h >= 12 ? "PM" : "AM");
        }
        copy(out[i].app_name, note_label(list[i]), sizeof(out[i].app_name));
        copy(out[i].title, list[i]->title, sizeof(out[i].title));
        copy(out[i].body, list[i]->body, sizeof(out[i].body));
        when(list[i]->born_ms, out[i].when);
    }
    return n;
}

#define HEADER_H 30

static rect_t clear_rect(i32 x) {
    i32 w = gfx_str_role_width("Clear all", FONT_ROLE_UI, 1, FONT_W_BOLD) + 24;
    return rect_make(x + CARD_W - 6 - w, TOPBAR_H + 12, w, HEADER_H);
}

void notify_center_set_visible(bool on) { s_center_visible = on; }

void notify_center_draw(i32 x, const mouse_t *m) {
    i32 y = TOPBAR_H + 12;
    i32 dh = gfx_role_line_h(FONT_ROLE_DISPLAY, 0);
    if (g_theme->is_dark)
        gfx_str_role(x + 6, y + (HEADER_H - dh) / 2 + 1, "Notifications", CD_BLACK, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
    gfx_str_role(x + 6, y + (HEADER_H - dh) / 2, "Notifications", g_theme->ink, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);

    note_t *list[NOTE_MAX];
    u32 n = ordered(list, NOTE_MAX, false);
    if (n) {
        rect_t c = clear_rect(x);
        bool hover = m && rect_contains(c, m->x, m->y);
        gfx_rect_rounded_blend(c.x, c.y, c.w, c.h, c.h / 2, g_theme->panel_tint, hover ? 230 : 179);
        gfx_str_role(c.x + 12, gfx_role_label_y(c.y, c.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), "Clear all",
                     g_theme->is_dark ? theme_neutral(CD_PANEL_INK2) : g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
    y += HEADER_H + 10;

    if (!n) {
        rect_t r = rect_make(x, y, CARD_W, 64);
        ui_glass(41, r, CARD_R, g_theme->panel_tint, g_theme->is_dark ? 209 : 224, 30, UI_GLASS_HAIRLINE);
        const char *msg = "No notifications";
        i32 w = gfx_str_role_width(msg, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(r.x + (r.w - w) / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), msg,
                     g_theme->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    i32 bottom = (i32)SCREEN_H - (canvas_on() ? 0 : TASKBAR_H) - 12;
    for (u32 i = 0; i < n; i++) {
        rect_t r = rect_make(x, y, CARD_W, card_h(list[i]));
        if (r.y + r.h > bottom) break;
        draw_card(list[i], r, m);
        y += r.h + 10;
    }
}

/* True if the click landed on the column (consumed). */
bool notify_center_click(i32 x, mouse_t *m) {
    if (!m || !m->left_clicked) return false;
    note_t *list[NOTE_MAX];
    u32 n = ordered(list, NOTE_MAX, false);
    if (n && rect_contains(clear_rect(x), m->x, m->y)) { notify_clear_all(); return true; }
    i32 y = TOPBAR_H + 12 + HEADER_H + 10;
    i32 bottom = (i32)SCREEN_H - (canvas_on() ? 0 : TASKBAR_H) - 12;
    for (u32 i = 0; i < n; i++) {
        rect_t r = rect_make(x, y, CARD_W, card_h(list[i]));
        if (r.y + r.h > bottom) break;
        if (click_card(list[i], r, m)) return true;
        y += r.h + 10;
    }
    return rect_contains(rect_make(x, TOPBAR_H + 12, CARD_W, HEADER_H), m->x, m->y);
}

/* Newest notifications for the lock screen: app, title and age only (the body
 * stays private while locked). */
u32 notify_previews(notify_preview_t *out, u32 max) {
    note_t *list[NOTE_MAX];
    u32 n = ordered(list, max < NOTE_MAX ? max : NOTE_MAX, false);
    for (u32 i = 0; i < n; i++) {
        out[i].app = list[i]->app;
        copy(out[i].app_name, note_label(list[i]), sizeof(out[i].app_name));
        copy(out[i].title, list[i]->title, sizeof(out[i].title));
        when(list[i]->born_ms, out[i].when);
    }
    return n;
}
