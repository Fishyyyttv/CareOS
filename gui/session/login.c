/* gui/session/login.c -- the login screen, the lock screen and the forced
 * password change (Login and Lock artboards).
 *
 * Behaviour is the old run_login_flow's: PBKDF2 sign-in (kernel/users.c), the
 * kernel's lockout after repeated failures, the mandatory change of a shipped
 * bootstrap password, the guest session and account creation (Sign up). Only
 * the presentation is new. */
#include "kernel.h"
#include "../wl/wl_apps.h"
#include "bootline.h"
#include "motion.h"
#include "session/session.h"
#include "glass.h"
#include "tokens.h"

typedef enum { LS_LOCKFACE, LS_SIGNIN, LS_OTHER, LS_CHANGE } lstate_t;

const char *shell_app_name(app_id_t app);    /* gui/taskbar.c */

#define MAX_PILLS 7

typedef struct {
    lstate_t st;
    bool     lock_mode;
    char     user[32];               /* the account being signed in */
    user_profile_t prof;
    bool     has_prof;
    sfield_t pass, uname, newpw, confirm;
    u32      focus;                  /* LS_OTHER / LS_CHANGE: 0 first field, 1 second */
    char     msg[96];
    u32      msg_color;
    u32      shake_t0;
    u32      fails;
    u32      lock_until_ms;
    bool     forgot_open;
    char     verified[64];           /* old password, to authorise a forced change */
    u32      *lockbg;                /* blurred + dimmed wallpaper for the lock face */
} login_t;

typedef struct {
    i32    clock_y, date_y;
    rect_t avatar;                   /* circle bounds */
    i32    name_y;
    rect_t field, submit, field2;    /* field2: second field (other user / confirm) */
    rect_t forgot;
    i32    msg_y, chip_y;
    rect_t pills[MAX_PILLS + 3];     /* accounts, then Other, Guest, New account */
    char   pill_name[MAX_PILLS][32];
    u32    pill_count;               /* account pills */
    rect_t other, guest, newacct;
    bool   has_other;
    rect_t power;
} llayout_t;

static void set_msg(login_t *L, const char *s, u32 color) {
    kstrncpy(L->msg, s, sizeof(L->msg) - 1);
    L->msg[sizeof(L->msg) - 1] = '\0';
    L->msg_color = color;
}

static void select_user(login_t *L, const char *name) {
    kstrncpy(L->user, name, sizeof(L->user) - 1);
    L->user[sizeof(L->user) - 1] = '\0';
    L->has_prof = user_profile_get(L->user, &L->prof);
    sfield_clear(&L->pass);
    L->fails = 0;
    L->msg[0] = '\0';
    L->forgot_open = false;
}

/* ---- Layout -------------------------------------------------------------------- */
static i32 sy(i32 v) { return v * (i32)SCREEN_H / 900; }

/* CareOS Next: everything sits in one left-aligned column, vertically centred
 * on the wallpaper -- the date, a very large clock, then the avatar beside the
 * name and the password field with its arrow button. Accounts, Guest and New
 * account run along the bottom left; Shut down sits at the bottom right. The
 * lock screen is the same column with the Flow that is waiting named under it. */
#define LG_FIELD_W 250
#define LG_FIELD_H 42
#define LG_AVATAR  52
#define LG_PILL_H  40

/* The canvas: a column 110 px from the left, centred vertically, three blocks
 * 30 px apart -- date (18 px) over the clock (132 px, line-height .95), the
 * avatar row, the "<Flow> is waiting" chip. */
static i32 chip_h(void) { return 12 + gfx_role_line_h(FONT_ROLE_UI, 1) + 12; }

static void layout(const login_t *L, llayout_t *o) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    kmemset(o, 0, sizeof(*o));
    i32 lx = 110;
    bool two = L->st == LS_OTHER || L->st == LS_CHANGE;
    i32 date_h = gfx_role_line_h(FONT_ROLE_UI, 3), clock_h = gfx_clock_cap_h(2);
    i32 name_h = gfx_role_line_h(FONT_ROLE_UI, 3), msg_h = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 block = name_h + 8 + (two ? LG_FIELD_H + 8 : 0) + LG_FIELD_H;
    bool msg = L->msg[0] != 0, forgot = (L->st == LS_SIGNIN || L->st == LS_OTHER) && L->fails > 0;
    i32 extra = (msg ? 8 + msg_h : 0) + (forgot ? 4 + 30 : 0);
    i32 clock_pad = 16;                                   /* (132 * .95 - cap height) / 2 */
    i32 total = date_h + clock_pad + clock_h + clock_pad + 30 + block + extra + 30 + chip_h();
    i32 y = (sh - total) / 2;
    if (y < 40) y = 40;
    o->date_y = y;                     y += date_h + clock_pad;
    o->clock_y = y - gfx_clock_cap_top(2);
    y += clock_h + clock_pad + 30;
    o->avatar = rect_make(lx, y + (block - LG_AVATAR) / 2, LG_AVATAR, LG_AVATAR);
    i32 fx = lx + LG_AVATAR + 14;
    o->name_y = y;                     y += name_h + 8;
    if (two) { o->field2 = rect_make(fx, y, LG_FIELD_W, LG_FIELD_H); y += LG_FIELD_H + 8; }
    o->field = rect_make(fx, y, LG_FIELD_W, LG_FIELD_H);
    o->submit = rect_make(fx + LG_FIELD_W + 8, y, 46, LG_FIELD_H);
    y += LG_FIELD_H;
    o->msg_y = y + 8;
    if (msg) y += 8 + msg_h;
    i32 fw = gfx_str_role_width("Forgot password?", FONT_ROLE_UI, 1, FONT_W_BOLD);
    o->forgot = forgot ? rect_make(fx - 8, y + 4, fw + 16, 30) : rect_make(-100, -100, 0, 0);
    if (forgot) y += 4 + 30;
    o->chip_y = y + 30;

    i32 pw = 14 + 16 + 8 + gfx_str_role_width("Shut down", FONT_ROLE_UI, 1, FONT_W_BOLD) + 14;
    o->power = rect_make(sw - 28 - pw, sh - 24 - TK_BTN_H, pw, TK_BTN_H);

    if (L->lock_mode) return;                        /* no account switching while locked */
    i32 px = lx, py = sh - 24 - LG_PILL_H;
    u32 n = user_enum_count();
    for (u32 i = 0; i < n && o->pill_count < MAX_PILLS; i++) {
        u32 uid; bool root;
        char name[32];
        if (!user_enum_at(i, &uid, name, sizeof(name), &root)) break;
        i32 w = 6 + 28 + 8 + gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD) + 14;
        o->pills[o->pill_count] = rect_make(px, py, w, LG_PILL_H);
        kstrcpy(o->pill_name[o->pill_count], name);
        o->pill_count++;
        px += w + 8;
    }
    if (n > MAX_PILLS) {
        i32 w = 6 + 28 + 8 + gfx_str_role_width("Other user", FONT_ROLE_UI, 1, FONT_W_BOLD) + 14;
        o->other = rect_make(px, py, w, LG_PILL_H);
        o->has_other = true;
        px += w + 8;
    }
    i32 gw = 6 + 28 + 8 + gfx_str_role_width("Guest", FONT_ROLE_UI, 1, FONT_W_BOLD) + 14;
    o->guest = rect_make(px, py, gw, LG_PILL_H);
    px += gw + 8;
    i32 nw = 6 + 28 + 8 + gfx_str_role_width("New account", FONT_ROLE_UI, 1, FONT_W_BOLD) + 14;
    o->newacct = rect_make(px, py, nw, LG_PILL_H);
}

/* An account choice: a window-coloured pill with a hairline; the chosen one
 * carries the accent edge. */
static void pill(rect_t r, const char *label, bool selected, bool hover, bool dashed) {
    u32 bg = hover ? g_theme->hover2 : g_theme->surface;
    if (!dashed) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, bg);
    else if (hover) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_TILE, g_theme->is_dark ? CD_WHITE : g_theme->ink, 15);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_TILE,
                             selected ? g_theme->ac : tk_hair2(dashed ? g_theme->ground : bg));
    gfx_str_role(r.x + 6 + 28 + 8, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), label,
                 selected || hover ? g_theme->ink : g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

/* Bottom right: a ghost button, "Shut down" (it opens the power dialog). */
static void round_button(rect_t r, ui_glyph_t g, bool hover) {
    if (hover) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_BUTTON, g_theme->is_dark ? CD_WHITE : g_theme->ink, 15);
    ui_glyph(g, r.x + 14, r.y + (r.h - 16) / 2, 16, g_theme->ink);
    gfx_str_role(r.x + 14 + 16 + 8, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), "Shut down", g_theme->ink,
                 FONT_ROLE_UI, 1, FONT_W_BOLD);
}

/* A Next field (42 px, 9 radius), with the arrow button to its right when it
 * is the one that submits. */
static void glass_field(rect_t r, const sfield_t *f, const char *placeholder, bool focused,
                        ui_glyph_t lead, bool with_submit, const mouse_t *m) {
    (void)lead;
    /* The canvas shows the lone password field at rest (no focus ring) until
     * something is typed; the caret still blinks. */
    ui_field_frame(r, TK_R_BUTTON, focused && (!with_submit || f->len > 0));
    i32 tx = r.x + 12, ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    i32 maxx = r.x + r.w - 12;
    if (f->len == 0) {
        gfx_str_role(tx, ty, placeholder, g_theme->tx3, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    } else if (f->secret) {
        i32 cx = tx + 4;
        for (u32 i = 0; i < f->len && cx < maxx; i++, cx += 12) gfx_circle_fill(cx, r.y + r.h / 2, 3, g_theme->ink);
    } else {
        gfx_str_role_fit(tx, ty, maxx - tx, f->buf, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    }
    if (focused && (timer_ms() / 500) % 2 == 0) {
        i32 cx = f->secret ? tx + (i32)f->len * 12 : tx + gfx_str_role_width(f->buf, FONT_ROLE_UI, 2, FONT_W_REGULAR) + 1;
        if (cx < maxx) gfx_rect(cx, ty + 1, 2, gfx_role_line_h(FONT_ROLE_UI, 2) - 2, g_theme->ac);
    }
    if (with_submit) {
        rect_t b = rect_make(r.x + r.w + 8, r.y, 46, r.h);
        bool hover = m && rect_contains(b, m->x, m->y);
        gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R_BUTTON, g_theme->ac);
        if (hover) gfx_rect_rounded_blend(b.x, b.y, b.w, b.h, TK_R_BUTTON, CD_WHITE, 20);
        ui_glyph(UI_GLYPH_ARROW_R, b.x + (b.w - 18) / 2, b.y + (b.h - 18) / 2, 18, g_theme->ac_ink);
    }
}

static i32 shake_dx(const login_t *L) {
    static const i8 SHAKE[] = { -8, 8, -7, 7, -5, 5, -3, 3, -1, 0 };
    u32 t = timer_ms() - L->shake_t0;
    if (!L->shake_t0 || t >= 300) return 0;
    return SHAKE[t * 10 / 300];
}

/* ---- Drawing ------------------------------------------------------------------- */
static void draw_clock(const llayout_t *o, u32 slot, i32 top_override) {
    (void)top_override;
    char t[16], d[40];
    session_time_line(t);
    session_date_line(d, true);
    i32 lx = 110;
    gfx_str_role(lx, o->date_y, d, g_theme->ink2, FONT_ROLE_UI, 3, FONT_W_REGULAR);   /* 18 px 500 --tx2 */
    gfx_str_clock(lx - 4, o->clock_y, t, g_theme->ink, slot);
}

/* The column shared by sign-in and lock: avatar, name, field(s), message. */
static void draw_column(login_t *L, const llayout_t *o, const mouse_t *m) {
    rect_t a = o->avatar;
    bool other = L->st == LS_OTHER;
    /* The canvas's avatar: a 52 px disc in the accent with the initial in
     * Display 800 (22 px) in the accent's ink. */
    {
        const char *who = other ? (L->uname.len ? L->uname.buf : "?") : L->user;
        char ini[2] = { who[0] ? who[0] : '?', 0 };
        if (ini[0] >= 'a' && ini[0] <= 'z') ini[0] = (char)(ini[0] - 32);
        gfx_circle_fill(a.x + a.w / 2, a.y + a.h / 2, a.w / 2, g_theme->ac);
        i32 iw = gfx_str_role_width(ini, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role(a.x + (a.w - iw) / 2, gfx_role_label_y(a.y, a.h, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD), ini,
                     g_theme->ac_ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    }

    const char *title = other ? "Sign in" : (L->has_prof && L->prof.display_name[0] ? L->prof.display_name : L->user);
    if (L->st == LS_CHANGE) title = "Choose a new password";
    gfx_str_role(o->field.x, o->name_y, title, g_theme->ink, FONT_ROLE_UI, 3, FONT_W_BOLD);

    i32 dx = shake_dx(L);
    rect_t f = o->field;  f.x += dx;
    if (L->st == LS_OTHER) {
        rect_t u = o->field2; u.x += dx;
        glass_field(u, &L->uname, "Username", L->focus == 0, UI_GLYPH_USER, false, m);
        glass_field(f, &L->pass, "Password", L->focus == 1, UI_GLYPH_LOCK, true, m);
    } else if (L->st == LS_CHANGE) {
        rect_t u = o->field2; u.x += dx;
        glass_field(u, &L->newpw, "New password", L->focus == 0, UI_GLYPH_LOCK, false, m);
        glass_field(f, &L->confirm, "Repeat the new password", L->focus == 1, UI_GLYPH_LOCK, true, m);
    } else {
        glass_field(f, &L->pass, "Password", true, UI_GLYPH_LOCK, true, m);
    }
    if (L->msg[0])
        gfx_str_role(o->field.x, o->msg_y, L->msg, L->msg_color, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

static void draw_signin(login_t *L, const llayout_t *o, const mouse_t *m) {
    gui_wallpaper_draw();
    draw_clock(o, 2, -1);
    draw_column(L, o, m);

    if ((L->st == LS_SIGNIN || L->st == LS_OTHER) && o->forgot.w) {      /* only after a miss */
        bool hv = m && rect_contains(o->forgot, m->x, m->y);
        gfx_str_role(o->forgot.x + 8, gfx_role_label_y(o->forgot.y, 30, FONT_ROLE_UI, 1, FONT_W_REGULAR),
                     "Forgot password?", hv ? g_theme->ink : g_theme->ac_tx, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
    if (L->forgot_open) {
        const char *t = "Ask an administrator to reset it in the Users app.";
        i32 w = gfx_str_role_width(t, FONT_ROLE_UI, 1, FONT_W_REGULAR) + 28;
        rect_t sh = rect_make(o->forgot.x + 8, o->forgot.y + 36, w, 40);
        ui_pop(sh);
        gfx_str_role(sh.x + 14, gfx_role_label_y(sh.y, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), t, g_theme->ink2,
                     FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    /* The chip names the Flow that is waiting: "Develop is waiting: Editor and
     * Terminal." at sign-in, "Develop is paused. Everything is where you left
     * it." while locked. */
    if (L->st == LS_SIGNIN && !L->forgot_open) {
        const char *flow = wm_desktop_name(g_current_desktop);
        char note[112];
        if (L->lock_mode) kstrcpy(note, "is paused. Everything is where you left it.");
        else {
            const char *names[MAX_WINDOWS]; u32 n = 0;
            for (int i = 0; i < MAX_WINDOWS && n < 4; i++) {
                window_t *w = wm_get_window(i);
                if (!w || !w->active || w->desktop != g_current_desktop) continue;
                const char *nm = shell_win_name(w);
                bool dup = false;
                for (u32 k = 0; k < n; k++) if (!kstrcmp(names[k], nm)) dup = true;
                if (!dup) names[n++] = nm;
            }
            kstrcpy(note, "is waiting: ");
            if (!n) kstrcpy(note + kstrlen(note), "nothing open");
            for (u32 k = 0; k < n; k++)
                ksprintf(note + kstrlen(note), "%s%s", k == 0 ? "" : k == n - 1 ? " and " : ", ", names[k]);
            kstrcpy(note + kstrlen(note), ".");
        }
        i32 fw = gfx_str_role_width(flow, FONT_ROLE_UI, 1, FONT_W_BOLD), nw = gfx_str_role_width(note, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        rect_t c = rect_make(o->avatar.x, o->chip_y, 14 + 9 + 10 + fw + 5 + nw + 14, chip_h());
        ui_shadow(c, TK_R_WINDOW, false);
        gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R_WINDOW, g_theme->surface);
        gfx_rect_rounded_outline(c.x, c.y, c.w, c.h, TK_R_WINDOW, g_theme->line);
        ui_dot(c.x + 14 + 4, c.y + c.h / 2, 4, g_theme->ac);
        i32 ty = gfx_role_label_y(c.y, c.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(c.x + 33, ty, flow, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(c.x + 33 + fw + 5, ty, note, g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }

    /* Accounts, Guest, New account (not while a password change is forced). */
    for (u32 i = 0; L->st != LS_CHANGE && i < o->pill_count; i++) {
        rect_t r = o->pills[i];
        bool sel = L->st != LS_OTHER && kstrcmp(o->pill_name[i], L->user) == 0;
        pill(r, o->pill_name[i], sel, m && rect_contains(r, m->x, m->y), false);
        user_profile_t p;
        bool hp = user_profile_get(o->pill_name[i], &p);
        session_avatar(r.x + 6 + 14, r.y + r.h / 2, 14, hp ? p.avatar_color : 0, o->pill_name[i], false);
    }
    if (!L->lock_mode && L->st != LS_CHANGE) {
        if (o->has_other) {
            pill(o->other, "Other user", L->st == LS_OTHER, m && rect_contains(o->other, m->x, m->y), false);
            ui_glyph(UI_GLYPH_USER, o->other.x + 6 + 5, o->other.y + (o->other.h - 18) / 2, 18, g_theme->ink2);
        }
        pill(o->guest, "Guest", false, m && rect_contains(o->guest, m->x, m->y), false);
        session_avatar(o->guest.x + 6 + 14, o->guest.y + o->guest.h / 2, 14, 0, "Guest", true);
        pill(o->newacct, "New account", false, m && rect_contains(o->newacct, m->x, m->y), true);
        ui_glyph(UI_GLYPH_PLUS, o->newacct.x + 6 + 5, o->newacct.y + (o->newacct.h - 18) / 2, 18, g_theme->ink2);
    }
    round_button(o->power, UI_GLYPH_POWER, m && rect_contains(o->power, m->x, m->y));
}

/* After the start screen: the parts come up one after the other over the
 * wallpaper that is already there. A key ends it at once. */
static login_t *s_in; static const llayout_t *s_in_o;
static void in_draw(void) { draw_signin(s_in, s_in_o, NULL); }

static void arrive(login_t *L, const llayout_t *o) {
    if (motion_reduced()) return;
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    s_in = L; s_in_o = o;
    u32 *wall = session_snapshot(gui_wallpaper_draw), *all = wall ? session_snapshot(in_draw) : NULL;
    if (all) {
        i32 edge[5] = { 0, (o->name_y < o->avatar.y ? o->name_y : o->avatar.y) - 12, o->chip_y - 10, sh - 24 - LG_PILL_H - 12, sh };
        u32 t0 = timer_ms();
        for (u32 ms = 0; ms < 3 * 80 + 420 && !keyboard_haschar(); ms = timer_ms() - t0) {
            for (u32 g = 0; g < 4; g++) {
                i32 t = ms <= g * 80 ? 0 : bootline_bezier(20, 80, 20, 100, (i32)((ms - g * 80 >= 420 ? 420 : ms - g * 80) * 65536u / 420u));
                i32 dy = (i32)((i64)sy(14) * (65536 - t) / 65536);
                for (i32 y = edge[g]; y < edge[g + 1]; y++)
                    bootline_mix(gfx_tpx(0, y), wall + y * sw, y - dy >= edge[g] ? all + (y - dy) * sw : wall + y * sw, (u32)sw, (u32)(t >> 8));
            }
            gfx_dirty(0, 0, sw, sh);
            session_frame_end(NULL);
        }
    }
    if (all) kfree(all);
    if (wall) kfree(wall);
}

/* ---- Lock face -------------------------------------------------------------------
 * The clock and date on the plain wallpaper (no blur), the newest notification
 * titles, and a hint. Any key or click moves on to the password. */
static void build_lockbg(login_t *L) { L->lockbg = NULL; }

static void draw_lockface(login_t *L, const llayout_t *o, const mouse_t *m) {
    (void)L;
    gui_wallpaper_draw();
    draw_clock(o, 2, -1);
    i32 lx = o->avatar.x, y = o->avatar.y;

    ui_glyph(UI_GLYPH_LOCK, lx, y + 2, 18, g_theme->ink);
    gfx_str_role(lx + 26, gfx_role_label_y(y, 22, FONT_ROLE_UI, 3, FONT_W_REGULAR), "Locked", g_theme->ink, FONT_ROLE_UI, 3, FONT_W_BOLD);
    y += 22 + 6;
    gfx_str_role(lx, y, "Press any key or click to unlock", g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += gfx_role_line_h(FONT_ROLE_UI, 1) + 20;

    /* Real notifications, newest first: app, time and title only. */
    notify_preview_t pv[2];
    u32 n = notify_previews(pv, 2);
    for (u32 i = 0; i < n; i++) {
        rect_t c = rect_make(lx, y, 380, 56);
        gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R_WINDOW, g_theme->surface);
        gfx_rect_rounded_outline(c.x, c.y, c.w, c.h, TK_R_WINDOW, g_theme->line);
        ui_app_icon(ui_icon_for_app(pv[i].app), c.x + 12, c.y + 13, 30);
        i32 tx = c.x + 12 + 30 + 11, tw2 = c.w - (tx - c.x) - 12;
        i32 ww = gfx_str_role_width(pv[i].when, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role_fit(tx, c.y + 10, tw2 - ww - 8, pv[i].title, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(tx + tw2 - ww, c.y + 12, pv[i].when, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(tx, c.y + 10 + gfx_role_line_h(FONT_ROLE_UI, 1), pv[i].app_name, g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        y += 56 + 8;
    }
    round_button(o->power, UI_GLYPH_POWER, m && rect_contains(o->power, m->x, m->y));
}

/* ---- Actions --------------------------------------------------------------------- */
static void fail(login_t *L, const char *msg) {
    L->shake_t0 = timer_ms() | 1u;
    set_msg(L, msg, g_theme->error);
}

/* 1 = signed in, 0 = keep going. */
static int try_signin(login_t *L) {
    const char *name = L->st == LS_OTHER ? L->uname.buf : L->user;
    u32 now = timer_ms();
    if (L->lock_until_ms && (i32)(L->lock_until_ms - now) > 0) {
        char b[96];
        ksprintf(b, "Too many tries. Try again in %u s.", (L->lock_until_ms - now + 999u) / 1000u);
        fail(L, b);
        return 0;
    }
    if (!name[0] || L->pass.len == 0) { fail(L, "Type your password first."); return 0; }

    int rc = user_login(name, L->pass.buf);
    if (rc == 0) {
        if (user_must_change_password()) {
            kstrncpy(L->verified, L->pass.buf, sizeof(L->verified) - 1);
            L->verified[sizeof(L->verified) - 1] = '\0';
            if (L->st == LS_OTHER) select_user(L, name);
            sfield_clear(&L->pass);
            sfield_clear(&L->newpw); sfield_clear(&L->confirm);
            L->st = LS_CHANGE;
            L->focus = 0;
            set_msg(L, "This account still has its first-boot password.", g_theme->warning);
            return 0;
        }
        sfield_clear(&L->pass);
        return 1;
    }
    sfield_clear(&L->pass);
    if (rc == -3) {
        L->lock_until_ms = now + 30000u;
        fail(L, "Too many tries. Try again in 30 s.");
        return 0;
    }
    L->fails++;
    char hint[64];
    if (L->fails >= 2 && L->st != LS_OTHER && user_hint_get(L->user, hint, sizeof(hint))) {
        char b[96];
        ksprintf(b, "Hint: %s", hint);
        fail(L, b);
    } else {
        fail(L, "That password didn't work. Try again.");
    }
    return 0;
}

static int apply_change(login_t *L) {
    if (L->newpw.len == 0 || L->confirm.len == 0) { fail(L, "Type the new password twice."); return 0; }
    if (kstrcmp(L->newpw.buf, L->confirm.buf) != 0) {
        sfield_clear(&L->confirm);
        L->focus = 1;
        fail(L, "Those two don't match.");
        return 0;
    }
    if (kstrcmp(L->newpw.buf, L->verified) == 0) { fail(L, "Pick a password you haven't used here."); return 0; }
    int rc = user_change_password(L->user, L->verified, L->newpw.buf);
    if (rc == 0) {
        kmemset(L->verified, 0, sizeof(L->verified));
        sfield_clear(&L->newpw); sfield_clear(&L->confirm);
        return 1;
    }
    if (rc == -2) fail(L, "Use 8+ characters with upper, lower case and a number.");
    else if (rc == -4) fail(L, "Your current password changed. Sign in again.");
    else fail(L, "Couldn't change the password.");
    return 0;
}

static void fade_out(login_t *L, const mouse_t *m) {
    llayout_t o;
    layout(L, &o);
    for (int step = 1; step <= 8; step++) {
        draw_signin(L, &o, NULL);
        gfx_rect_blend(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, 0, (u8)(step * 30));
        session_frame_end(m);
        timer_wait(14);
    }
}

static void leave(login_t *L) {
    if (L->lockbg) { kfree(L->lockbg); L->lockbg = NULL; }
    kmemset(L, 0, sizeof(*L));          /* no secrets left behind */
}

bool session_login(mouse_t *m, bool lock_mode, bool *created) {
    if (created) *created = false;
#ifdef CAREOS_QA_AUTOLOGIN
    /* Headless QA build (make QA_AUTOLOGIN=1): skip the gate. Never shipped.
     * It signs in as the built-in "user" account so the session has a home
     * folder (Flows, the session file and recent files are kept there). */
    (void)m;
    if (!lock_mode) user_login("user", "CareOS123");
    return true;
#endif
    static login_t L;
    kmemset(&L, 0, sizeof(L));
    L.lock_mode = lock_mode;
    L.pass.secret = L.newpw.secret = L.confirm.secret = true;

    if (lock_mode) {
        select_user(&L, user_current_name());
        L.st = LS_SIGNIN;                /* the canvas locks straight to the password; Esc shows the clock face */
        build_lockbg(&L);
    } else {
        if (user_enum_count() == 0) {
            /* No account yet: making one is the only way in. */
            while (!session_signup(m)) {}
            if (created) *created = true;
            return true;
        }
        char last[32];
        if (user_last_login_name(last, sizeof(last))) select_user(&L, last);
        else {
            u32 uid; bool root; char name[32];
            if (user_enum_at(0, &uid, name, sizeof(name), &root)) select_user(&L, name);
        }
        L.st = LS_SIGNIN;
    }

    keyboard_flush();
    m->x = (i32)SCREEN_W / 2;
    m->y = (i32)SCREEN_H / 2;
    serial_write("[login] login screen ready\n");
    if (!lock_mode) {
        static bool seen;
        llayout_t o; layout(&L, &o);
        if (!seen) arrive(&L, &o);
        seen = true;
    }

    while (1) {
        llayout_t o;
        layout(&L, &o);

        while (keyboard_haschar()) {
            char c = gui_read_key();
            if (L.st == LS_LOCKFACE) {
                /* The key that wakes the lock screen only reveals the
                 * password card; it is not part of the password. */
                L.st = LS_SIGNIN;
                continue;
            }
            if (c == 27) {
                if (L.forgot_open) L.forgot_open = false;
                else if (L.lock_mode && L.st == LS_SIGNIN) { L.st = LS_LOCKFACE; sfield_clear(&L.pass); L.msg[0] = 0; }
                else if (L.st == LS_OTHER) { L.st = LS_SIGNIN; sfield_clear(&L.pass); L.msg[0] = 0; }
                continue;
            }
            if (c == '\t' && (L.st == LS_OTHER || L.st == LS_CHANGE)) { L.focus ^= 1u; continue; }
            if (c == '\n' || c == 13) {
                int ok = (L.st == LS_CHANGE) ? apply_change(&L) : try_signin(&L);
                if (ok) { fade_out(&L, m); leave(&L); return true; }
                continue;
            }
            sfield_t *f = &L.pass;
            if (L.st == LS_OTHER && L.focus == 0) f = &L.uname;
            if (L.st == LS_CHANGE) f = L.focus == 0 ? &L.newpw : &L.confirm;
            if (sfield_key(f, c) && L.msg_color == g_theme->error) L.msg[0] = '\0';
        }

        mouse_update(m);
        if (m->left_clicked) {
            if (L.st == LS_LOCKFACE) {
                if (rect_contains(o.power, m->x, m->y)) session_power_menu(m, true);
                else L.st = LS_SIGNIN;
            } else if (rect_contains(o.power, m->x, m->y)) {
                session_power_menu(m, true);
            } else if (rect_contains(o.submit, m->x, m->y)) {
                int ok = (L.st == LS_CHANGE) ? apply_change(&L) : try_signin(&L);
                if (ok) { fade_out(&L, m); leave(&L); return true; }
            } else if ((L.st == LS_SIGNIN || L.st == LS_OTHER) && rect_contains(o.forgot, m->x, m->y)) {
                L.forgot_open = !L.forgot_open;
            } else if ((L.st == LS_OTHER || L.st == LS_CHANGE) && rect_contains(o.field2, m->x, m->y)) {
                L.focus = 0;
            } else if ((L.st == LS_OTHER || L.st == LS_CHANGE) && rect_contains(o.field, m->x, m->y)) {
                L.focus = 1;
            } else if (!L.lock_mode && L.st != LS_CHANGE) {
                for (u32 i = 0; i < o.pill_count; i++)
                    if (rect_contains(o.pills[i], m->x, m->y)) { select_user(&L, o.pill_name[i]); L.st = LS_SIGNIN; }
                if (o.has_other && rect_contains(o.other, m->x, m->y)) {
                    sfield_clear(&L.uname); sfield_clear(&L.pass);
                    L.st = LS_OTHER; L.focus = 0; L.msg[0] = '\0';
                }
                if (rect_contains(o.guest, m->x, m->y)) {
                    user_logout();                       /* the guest session */
                    leave(&L);
                    return true;
                }
                if (rect_contains(o.newacct, m->x, m->y)) {
                    if (session_signup(m)) { if (created) *created = true; leave(&L); return true; }
                    keyboard_flush();
                }
            }
        }

        if (L.st == LS_LOCKFACE) draw_lockface(&L, &o, m);
        else draw_signin(&L, &o, m);
        session_frame_end(m);
    }
}
