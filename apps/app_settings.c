/* CareOS v9 -- apps/app_settings.c -- Settings (v10, Phase 3 spec §7)
 *
 * Sidebar: search (filters sections, apps/settings_index.c), the account
 * card, and the sections with coloured glyph tiles. Each section shows only
 * settings and facts that really exist ("real data or hide").
 *
 * Draw registers every clickable rect in a hit list; click and drag look the
 * point up there, so the two can never drift apart (the old code kept two
 * hand-maintained copies of every offset). */
#include "theme.h"
#include "apps_common.h"
#include "version.h"
#include "pkgrepo.h"
#include "pkgrepo_net.h"
#include "../gui/nightlight.h"
#include "font.h"
#include "image.h"
#include "icon.h"
#include "care_wallpaper.h"
#include "ui.h"
#include "settings_index.h"
#include "tokens.h"
#include "canvas.h"
#include "shellprefs.h"
#include "mixer.h"
#include "shellext.h"
#include "../gui/desktops.h"
#include "session/session.h"
#include "../gui/pip/pip.h"
#include "../gui/pip/pip_chat.h"
#include "../kernel/ext2.h"
#include "../kernel/account_rules.h"
#include "../kernel/recovery.h"
#include "../gui/a11y.h"         /* trust: high contrast, text size, bigger pointer */
#include "../gui/userprefs.h"
#include "../gui/wallpics.h"
#include "../gui/widgethost.h"
#include "../gui/looks_apply.h"
#include "../gui/look.h"
#include "../gui/careflow/careflow_runner.h"
#include "../gui/webopen.h"

extern void term_ip_to_str(u32 ip, char *out);

/* -- Hit list -------------------------------------------------------------- */
enum {
    A_NONE = 0, A_SECTION, A_SEARCH, A_THEME, A_WALL, A_ACCENT, A_GLASS, A_REDUCE,
    A_FONT, A_RES, A_BRIGHT, A_POINTER, A_SOUND, A_DND, A_CLEAR_NOTES, A_24H,
    A_TZ, A_FIELD, A_PW_APPLY, A_NAME_SAVE, A_AVATAR, A_DIAG, A_DHCP, A_FASTBOOT,
    A_ACCOUNT, A_PIP_ON, A_PIP_SHOW, A_PIP_ANIM, A_PIP_TIPS, A_PIP_RESET, A_PIP_HOME,
    A_FOLLOW, A_MOTION, A_CAREKEY, A_KEYMAP, A_KEYRESET, A_FLOW_ACCENT, A_FLOW_FOCUS, A_FLOW_RENAME, A_FLOW_DEL, A_FLOW_NEW,
    A_UISOUND, A_NIGHT, A_NIGHT_LEVEL, A_NIGHT_SCHED, A_UPD_CHECK, A_EMPTY_TRASH, A_SHOW_PICS,
    A_NOTE_APP,
    A_CONTRAST, A_TEXTSIZE, A_BIGPTR, A_SPATIAL, A_WHEELZOOM, A_WALLCOLORS, A_OWNPIC, A_OWNDIR, A_WIDGET, A_WIDGET_EDIT, A_WIDGET_DIR,
    A_LOOK, A_LOOK_SCROLL, A_TOKENS, A_TOK_DEC, A_TOK_INC, A_TOK_WORD, A_TOK_EDIT, A_TOK_RESET, A_TOK_ALL_RESET,
    A_PACK_EXPORT, A_PACK_IMPORT, A_BROWSER, A_DISK_SETUP
};
typedef struct { rect_t r; u8 act; i16 arg; bool content; } shit_t;
#define SHIT_MAX 256
static shit_t s_hits[SHIT_MAX];
static u32    s_nhits;
static rect_t s_view;               /* main content viewport (clip) */
static i32    s_content_h;          /* last drawn content height */
static i32    s_side_scroll;        /* sidebar section list scroll, px */
static rect_t s_side_view;          /* sidebar section list viewport */
static u8     s_drag_act;           /* slider being dragged */
static rect_t s_drag_r;
static u32    s_drag_val;
static char   s_name[32];           /* display-name field */
static bool   s_name_loaded;

static void hit(rect_t r, u8 act, i16 arg, bool content) {
    if (s_nhits < SHIT_MAX) { s_hits[s_nhits].r = r; s_hits[s_nhits].act = act; s_hits[s_nhits].arg = arg; s_hits[s_nhits].content = content; s_nhits++; }
}

/* Fields: 0 search, 1 display name, 2 current password, 3 new password. */
#define F_SEARCH 0u
#define F_NAME   1u
#define F_OLDPW  2u
#define F_NEWPW  3u
#define F_TOKEN  4u

static void settings_set_status(window_t *w, const char *msg, u32 color) {
    kstrncpy(w->settings_status, msg, sizeof(w->settings_status) - 1);
    w->settings_status[sizeof(w->settings_status) - 1] = '\0';
    w->settings_status_color = color;
}

/* -- Palette ----------------------------------------------------------------- */
typedef struct { u32 body, side, card, line, ink, ink2, muted, sel, field; bool dark; } spal_t;
static spal_t spal(void) {
    spal_t p;
    p.dark  = g_theme->is_dark;
    p.body  = g_theme->window_body;
    p.side  = g_theme->surface_alt;
    p.ink   = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->muted;
    p.card  = g_theme->window_body;             /* groups are outlined, not filled (Next) */
    p.line  = g_theme->line;
    p.sel   = tk_soft(p.side);
    p.field = g_theme->field;
    return p;
}

static const ui_glyph_t SECTION_GLYPH[SET_COUNT] = {
    UI_GLYPH_WIRED, UI_GLYPH_SUN, UI_GLYPH_EYE, UI_GLYPH_SOUND, UI_GLYPH_BELL,
    UI_GLYPH_CLOCK, UI_GLYPH_USER, UI_GLYPH_DISK, UI_GLYPH_LAYERS, UI_GLYPH_KBD, UI_GLYPH_MOTION,
    UI_GLYPH_PIP, UI_GLYPH_GLOBE, UI_GLYPH_DOWNLOAD, UI_GLYPH_INFO
};

/* -- Small drawing helpers ------------------------------------------------- */
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static void txt(i32 x, i32 y, const char *s, u32 c, u32 slot, bool bold) {
    gfx_str_role(x, y, s, c, FONT_ROLE_UI, slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}
static i32 txt_w(const char *s, u32 slot, bool bold) {
    return gfx_str_role_width(s, FONT_ROLE_UI, slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}
/* Canvas ".srow": 50 px rows, 14 px side padding, hairlines between rows. */
#define SR 50
#define SP 14
/* A group: outlined, 12 radius, rows separated by hairlines (Next ".group"). */
static void card(const spal_t *p, i32 x, i32 y, i32 w, i32 h) {
    gfx_rect_rounded_outline(x, y, w, h, TK_R_WINDOW, p->line);
}
/* Row title + detail, centred in a row of height h: 13.5 semibold over 12.5. */
static void row_label_h(const spal_t *p, i32 x, i32 y, i32 h, i32 maxw, const char *title, const char *sub) {
    i32 th = lh(1) + (sub ? lh(1) : 0);
    i32 ty = y + (h - th) / 2;
    gfx_str_role_fit(x, ty, maxw, title, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    if (sub) gfx_str_role_fit(x, ty + lh(1), maxw, sub, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
}
static void row_label(const spal_t *p, i32 x, i32 y, i32 maxw, const char *title, const char *sub) {
    row_label_h(p, x, y, SR, maxw, title, sub);
}
static void row_sep(const spal_t *p, i32 x, i32 y, i32 w) { gfx_hline(x, y, w, p->line); }
static void heading(const spal_t *p, i32 x, i32 y, const char *s) {
    (void)p;
    ui_label(x, y, s);
}
/* Text where '|' stands for a middle dot (the faces are ASCII only).
 * Returns the width; draws only when draw is set. */
static i32 dot_text(i32 x, i32 y, const char *s, u32 c, font_role_t role, u32 slot, font_weight_t wt, bool draw) {
    i32 sp = gfx_str_role_width(" ", role, slot, wt), h = gfx_role_line_h(role, slot), cx = x;
    char seg[96];
    for (;;) {
        u32 n = 0;
        while (s[n] && s[n] != '|' && n < sizeof seg - 1) { seg[n] = s[n]; n++; }
        seg[n] = '\0';
        if (draw) gfx_str_role(cx, y, seg, c, role, slot, wt);
        cx += gfx_str_role_width(seg, role, slot, wt);
        if (s[n] != '|') break;
        cx += sp;
        if (draw) gfx_circle_fill(cx + 1, y + h / 2, 1, c);
        cx += 3 + sp;
        s += n + 1;
    }
    return cx - x;
}
/* A small button (canvas ".btn.sm": 28 px, 8 radius, 12.5 semibold, 10 px
 * padding); returns its width. Callers lay it out in a 40 px slot, so it is
 * centred in that slot. */
static i32 sbtn_w(const char *label) { return txt_w(label, 1, true) + 20; }
static i32 sbutton(const spal_t *p, i32 x, i32 y, const char *label, bool primary, u8 act, i16 arg, bool content) {
    (void)p;
    i32 w = sbtn_w(label);
    rect_t r = rect_make(x, y + (40 - TK_BTN_SM_H) / 2, w, TK_BTN_SM_H);
    i32 mx, my; wm_pointer(&mx, &my);
    ui_button(r, label, primary ? UI_BTN_PRIMARY : UI_BTN_SECONDARY, rect_contains(r, mx, my) ? UI_HOVER : UI_NORMAL);
    hit(rect_make(x, y, w, 40), act, arg, content);
    return w;
}
/* A button at the right end of a row of height h; returns its left edge. */
static i32 row_button(const spal_t *p, i32 x, i32 y, i32 cw, i32 h, const char *label, bool primary, u8 act, i16 arg) {
    i32 bx = x + cw - SP - sbtn_w(label);
    sbutton(p, bx, y + (h - 40) / 2, label, primary, act, arg, true);
    return bx;
}
/* A switch at the right end of a row. */
static void toggle(i32 x, i32 y, bool on, u8 act, bool content);
static void row_toggle(i32 x, i32 y, i32 cw, bool on, u8 act) {
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, on, act, true);
}
static void field(const spal_t *p, rect_t r, const char *text, const char *ph, bool focused, bool secret) {
    ui_field_frame(r, TK_R_BUTTON, focused);
    char shown[64]; u32 n = 0;
    for (; text[n] && n < sizeof shown - 1; n++) shown[n] = secret ? '*' : text[n];
    shown[n] = '\0';
    i32 ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (n) gfx_str_role_fit(r.x + 12, ty, r.w - 24, shown, p->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else   gfx_str_role_fit(r.x + 12, ty, r.w - 24, ph, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (focused && ((timer_ms() / 500) & 1) == 0) {
        i32 cx = r.x + 12 + (n ? gfx_str_role_width(shown, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0) + 1;
        if (cx < r.x + r.w - 10) gfx_rect(cx, ty + 1, 2, lh(1) - 2, g_theme->ac);
    }
}
/* Segmented control (30 px track, 24 px buttons); returns its width. Callers
 * give it the 44 px slot the v10 control had, so it is centred in that slot. */
static i32 seg_w(const char *const *labels, u32 n) {
    i32 total = 6;
    for (u32 i = 0; i < n && i < 8; i++) total += txt_w(labels[i], 1, true) + 20 + (i ? 2 : 0);
    return total;
}
static i32 segmented(const spal_t *p, i32 x, i32 y, const char *const *labels, u32 n, u32 sel, u8 act, bool content) {
    i32 pad = 3, h = TK_SEG_H, total = pad;
    i32 ws[8];
    for (u32 i = 0; i < n && i < 8; i++) { ws[i] = txt_w(labels[i], 1, true) + 20; total += ws[i] + (i ? 2 : 0); }
    total += pad;
    i32 ty = y + (44 - h) / 2;
    gfx_rect_rounded(x, ty, total, h, TK_R_BUTTON, g_theme->card);
    i32 bx = x + pad;
    for (u32 i = 0; i < n && i < 8; i++) {
        if (i == sel) {
            gfx_rect_rounded(bx, ty + pad, ws[i], h - 2 * pad, TK_R(7), g_theme->surface);
            gfx_rect_rounded_outline(bx, ty + pad, ws[i], h - 2 * pad, TK_R(7), tk_hair(g_theme->surface));
        }
        i32 lw = txt_w(labels[i], 1, true);
        txt(bx + (ws[i] - lw) / 2, gfx_role_label_y(ty, h, FONT_ROLE_UI, 1, FONT_W_BOLD), labels[i], i == sel ? p->ink : p->ink2, 1, true);
        hit(rect_make(bx, y, ws[i], 44), act, (i16)i, content);
        bx += ws[i] + 2;
    }
    return total;
}
static void toggle(i32 x, i32 y, bool on, u8 act, bool content) {
    ui_toggle(x, y, on, UI_NORMAL);
    hit(rect_make(x - 4, y - 8, UI_TOGGLE_W + 8, UI_TOGGLE_H + 16), act, 0, content);
}
static void slider(rect_t r, u32 pct, u8 act, bool content) {
    ui_slider(r, pct, UI_NORMAL);
    /* The knob is white: ring it so it shows on a light track too. */
    hit(rect_make(r.x - 10, r.y, r.w + 20, r.h), act, 0, content);
}
static void fmt_mib(u64 bytes, char *out) {
    u32 mib = (u32)(bytes >> 20);
    if (mib >= 10240) { kutoa(mib / 1024, out, 10); kstrcat(out, " GB"); }
    else if (mib >= 1024) {
        char d[4]; kutoa(mib / 1024, out, 10); kstrcat(out, ".");
        kutoa((mib % 1024) * 10 / 1024, d, 10); kstrcat(out, d); kstrcat(out, " GB");
    } else { kutoa(mib, out, 10); kstrcat(out, " MB"); }
}
static void fmt_tz(i32 m, char *out) {
    kstrcpy(out, "UTC");
    if (m == 0) return;
    kstrcat(out, m < 0 ? "-" : "+");
    u32 a = (u32)(m < 0 ? -m : m);
    char b[8]; kutoa(a / 60, b, 10); kstrcat(out, b);
    if (a % 60) { kstrcat(out, ":"); kutoa(a % 60, b, 10); kstrcat(out, b); }
}
static const i16 TZ_LIST[] = { -600,-540,-480,-420,-360,-300,-240,-180,-120,-60,0,60,120,180,
                               240,300,330,360,420,480,540,570,600,660,720,780 };
#define TZ_N ((i32)(sizeof TZ_LIST / sizeof TZ_LIST[0]))

void cpu_brand(char *out) {
    static char cached[52];          /* CPUID is a VM exit under virtualisation: once */
    if (cached[0]) { kstrcpy(out, cached); return; }
    u32 r[12];
    u32 a, b, c, d;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    if (a < 0x80000004u) { kstrcpy(out, "x86-64 processor"); return; }
    for (u32 i = 0; i < 3; i++)
        __asm__ volatile ("cpuid" : "=a"(r[i*4]), "=b"(r[i*4+1]), "=c"(r[i*4+2]), "=d"(r[i*4+3]) : "a"(0x80000002u + i), "c"(0));
    char tmp[49]; kmemcpy(tmp, r, 48); tmp[48] = '\0';
    const char *s = tmp; while (*s == ' ') s++;
    kstrncpy(out, s, 48); out[48] = '\0';
    kstrcpy(cached, out);
}

/* -- Section bodies (y = content top, already scrolled); return the height -- */
/* Network (canvas "net"): the wired adapter with its address, the Wi-Fi
 * statement, and Diagnostics that check each step from cable to names. */
enum { DG_LINK = 0, DG_ADDR, DG_GW, DG_DNS, DG_N };
static const char *const DIAG_LABEL[DG_N] = { "Cable and link", "Address from DHCP", "Gateway answers", "Names resolve" };
static u8   s_dg_st[DG_N];          /* 0 not run, 1 ok, 2 failed, 3 skipped */
static char s_dg_meta[DG_N][40];
static bool s_dg_ran;
static bool s_dg_wait;              /* DHCP is being asked: run again when the answer is there */

static void fmt_left(u32 s, char *out) {
    if (s >= 2u * 86400u) ksprintf(out, "%u days left", s / 86400u);
    else if (s >= 7200u) ksprintf(out, "%u h left", s / 3600u);
    else if (s >= 120u) ksprintf(out, "%u min left", s / 60u);
    else ksprintf(out, "%u s left", s);
}

static void fmt_speed(u32 mbps, char *out) {
    char b[12];
    if (mbps >= 1000 && mbps % 1000 == 0) { kutoa(mbps / 1000, b, 10); kstrcpy(out, b); kstrcat(out, " Gb/s"); }
    else { kutoa(mbps, b, 10); kstrcpy(out, b); kstrcat(out, " Mb/s"); }
}

static i32 sec_network(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    net_status_t net; net_status(&net);
    bool nic = e1000_is_up(), up = net.ip != 0, sure = up && net.how != NET_FALLBACK;
    u32 mbps = e1000_link_mbps();
    char ip[24], gw[24], dns[24], line[96], sp[16];

    /* Wired: icon tile, adapter, status; then address and gateway rows. */
    i32 gh = 64 + 40 + 40;
    card(p, x, y, cw, gh);
    gfx_rect_rounded(x + SP, y + 12, 40, 40, TK_R(11), nic ? g_theme->ac_soft : g_theme->card);
    ui_glyph(UI_GLYPH_WIRED, x + SP + 10, y + 22, 20, nic ? g_theme->ac_tx : p->ink2);
    const char *st = sure ? "Connected" : up ? "No DHCP answer" : net.how == NET_ASKING ? "Asking for an address" :
                     net.how == NET_MANUAL ? "Turned off" : "Not connected";
    u32 sc = sure ? g_theme->success : (nic && mbps) ? g_theme->warning : g_theme->tx3;
    i32 stw = txt_w(st, 1, true), stx = x + cw - SP - stw;
    gfx_circle_fill(stx - 7 - 4, y + 32, 4, sc);
    txt(stx, gfx_role_label_y(y, 64, FONT_ROLE_UI, 1, FONT_W_BOLD), st, sc, 1, true);
    if (!nic) kstrcpy(line, "No network adapter found");
    else {
        kstrcpy(line, "Intel PRO/1000 (e1000)|");
        if (mbps) { fmt_speed(mbps, sp); kstrcat(line, sp); } else kstrcat(line, "no link");
    }
    {
        i32 tx = x + SP + 40 + 14, tmax = stx - 7 - 8 - 14 - tx;
        i32 ty = y + (64 - 2 * lh(1)) / 2;
        gfx_str_role_fit(tx, ty, tmax, "Wired", p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (dot_text(0, 0, line, 0, FONT_ROLE_UI, 1, FONT_W_REGULAR, false) <= tmax)
            dot_text(tx, ty + lh(1), line, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, true);
        else gfx_str_role_fit(tx, ty + lh(1), tmax, nic ? "Intel PRO/1000 (e1000)" : line, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    if (up) {
        term_ip_to_str(net.ip, ip); kstrcpy(line, ip);
        if (net.how == NET_DHCP) { kstrcat(line, "|DHCP|"); fmt_left(net.left_s, line + kstrlen(line)); }
        else kstrcat(line, net.how == NET_FALLBACK ? "|default, still asking" : "|set by hand");
    } else kstrcpy(line, net.how == NET_ASKING ? "None yet" : "None");
    i32 ry = y + 64;
    row_sep(p, x + 1, ry, cw - 2);
    txt(x + SP, gfx_role_label_y(ry, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), "Address", p->ink2, 1, false);
    {
        i32 vw = dot_text(0, 0, line, 0, FONT_ROLE_MONO, 1, FONT_W_REGULAR, false);
        dot_text(x + cw - SP - vw, gfx_role_label_y(ry, 40, FONT_ROLE_MONO, 1, FONT_W_REGULAR), line, p->ink, FONT_ROLE_MONO, 1, FONT_W_REGULAR, true);
    }
    ry += 40;
    row_sep(p, x + 1, ry, cw - 2);
    if (net.gateway) term_ip_to_str(net.gateway, gw); else kstrcpy(gw, "none");
    if (net.dns) term_ip_to_str(net.dns, dns); else kstrcpy(dns, "none");
    kstrcpy(line, gw); kstrcat(line, "|"); kstrcat(line, dns);
    {
        i32 lw = dot_text(0, 0, "Gateway|DNS", 0, FONT_ROLE_UI, 1, FONT_W_REGULAR, false);
        dot_text(x + SP, gfx_role_label_y(ry, 40, FONT_ROLE_UI, 1, FONT_W_BOLD), "Gateway|DNS", p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, true);
        i32 vw = dot_text(0, 0, line, 0, FONT_ROLE_MONO, 1, FONT_W_REGULAR, false);
        if (x + cw - SP - vw > x + SP + lw + 12)
            dot_text(x + cw - SP - vw, gfx_role_label_y(ry, 40, FONT_ROLE_MONO, 1, FONT_W_REGULAR), line, p->ink, FONT_ROLE_MONO, 1, FONT_W_REGULAR, true);
    }
    y += gh + 16;

    /* Wi-Fi: there is no wireless driver, and the page says so. */
    card(p, x, y, cw, 56);
    gfx_rect_rounded(x + SP, y + 8, 40, 40, TK_R(11), g_theme->card);
    ui_glyph(UI_GLYPH_WIFI, x + SP + 10, y + 18, 20, p->ink2);
    row_label_h(p, x + SP + 40 + 14, y, 56, cw - 2 * SP - 54, "Wi-Fi",
                "No wireless hardware found. CareOS has no Wi-Fi driver yet, so this stays off.");
    y += 56 + 16;

    /* Diagnostics: padding 12 / 14, 10 px between lines. */
    i32 dl = 26;                                      /* one step line */
    i32 dh = 12 + 2 * lh(1) + (s_dg_ran ? 10 + DG_N * dl - 6 : 0) + 12;
    bool renew = s_dg_ran && s_dg_st[DG_ADDR] == 2 && nic && mbps;
    if (renew) dh += 40;
    card(p, x, y, cw, dh);
    const char *bl = s_dg_ran ? "Run again" : "Run";
    i32 bx = x + cw - SP - sbtn_w(bl);
    gfx_str_role_fit(x + SP, y + 12, bx - x - SP - 12, "Diagnostics", p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role_fit(x + SP, y + 12 + lh(1), bx - x - SP - 12, "Checks each step from cable to name lookup", p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    sbutton(p, bx, y + 12 + lh(1) - 20, bl, false, A_DIAG, 0, true);
    if (s_dg_ran) {
        i32 ly = y + 12 + 2 * lh(1) + 10;
        for (u32 i = 0; i < DG_N; i++, ly += dl) {
            i32 cy = ly + (dl - 6 - 15) / 2;
            if (s_dg_st[i] == 1) ui_glyph(UI_GLYPH_CHECK, x + SP, cy, 15, g_theme->success);
            else if (s_dg_st[i] == 2) ui_glyph(UI_GLYPH_CLOSE, x + SP, cy, 15, g_theme->error);
            else ui_glyph(UI_GLYPH_MINUS, x + SP, cy, 15, g_theme->tx3);
            i32 ty = gfx_role_label_y(ly, dl - 6, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            txt(x + SP + 15 + 10, ty, DIAG_LABEL[i], s_dg_st[i] == 3 ? p->ink2 : p->ink, 1, false);
            i32 mw = dot_text(0, 0, s_dg_meta[i], 0, FONT_ROLE_MONO, 0, FONT_W_REGULAR, false);
            dot_text(x + cw - SP - mw, gfx_role_label_y(ly, dl - 6, FONT_ROLE_MONO, 0, FONT_W_REGULAR), s_dg_meta[i],
                     s_dg_st[i] == 2 ? g_theme->error : g_theme->tx3, FONT_ROLE_MONO, 0, FONT_W_REGULAR, true);
        }
        /* No address: offer the one fix CareOS can make. */
        if (renew) sbutton(p, x + SP, y + dh - 12 - 40, "Renew DHCP", true, A_DHCP, 0, true);
    }
    y += dh;
    return y - y0;
}

static i32 sec_display(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    const careos_settings_t *cfg = settings_get();
    heading(p, x, y, "Resolution"); y += lh(1) + 10;
    u32 mc = vesa_mode_count();
    u16 cur_w = vesa_current_w(), cur_h = vesa_current_h();
    if (mc == 0) {
        char b[48], a[12]; kutoa(SCREEN_W, b, 10); kstrcat(b, " x "); kutoa(SCREEN_H, a, 10); kstrcat(b, a);
        card(p, x, y, cw, SR);
        row_label(p, x + SP, y, cw - 36, b, "Set by the boot loader; this display can't switch modes");
        y += SR + 16;
    } else {
        i32 cols = cw >= 600 ? 3 : 2, bw = (cw - (cols - 1) * 10) / cols, bh = 56;
        for (u32 i = 0; i < mc; i++) {
            vesa_mode_t vm = vesa_mode_get(i);
            bool cur = vm.w == cur_w && vm.h == cur_h;
            i32 bx = x + (i32)(i % (u32)cols) * (bw + 10), by = y + (i32)(i / (u32)cols) * (bh + 10);
            if (cur) gfx_rect_rounded(bx, by, bw, bh, TK_R_WINDOW, g_theme->ac_soft);
            gfx_rect_rounded_outline(bx, by, bw, bh, TK_R_WINDOW, cur ? g_theme->ac : p->line);
            txt(bx + 16, gfx_role_label_y(by, bh, FONT_ROLE_UI, 2, FONT_W_REGULAR), vm.label, p->ink, 2, cur);
            if (cur) ui_glyph(UI_GLYPH_CHECK, bx + bw - 34, by + (bh - 18) / 2, 18, g_theme->care);
            hit(rect_make(bx, by, bw, bh), A_RES, (i16)i, true);
        }
        y += (i32)((mc + (u32)cols - 1) / (u32)cols) * (bh + 10) + 10;
    }
    card(p, x, y, cw, 2 * SR);
    i32 sw = cw >= 600 ? 240 : cw / 3;
    u32 bpct = s_drag_act == A_BRIGHT ? s_drag_val : cfg->brightness_pct;
    row_label(p, x + SP, y, cw - sw - 60, "Brightness", "Software dimming of the whole screen");
    slider(rect_make(x + cw - SP - sw, y + (SR - 24) / 2, sw, 24), (bpct - 10) * 100 / 90, A_BRIGHT, true);
    row_sep(p, x + 1, y + SR, cw - 2);
    u32 mpct = s_drag_act == A_POINTER ? s_drag_val : cfg->mouse_sensitivity;
    char pl[32]; kutoa(mpct, pl, 10); kstrcat(pl, " %");
    row_label(p, x + SP, y + SR, cw - sw - 60, "Pointer speed", pl);
    slider(rect_make(x + cw - SP - sw, y + SR + (SR - 24) / 2, sw, 24), (mpct - 40) * 100 / 160, A_POINTER, true);
    y += 2 * SR + 16;

    /* Night light: a warm colour pass over the whole screen (v0.10). */
    heading(p, x, y, "Night light"); y += lh(1) + 10;
    bool nl = nightlight_enabled();
    i32 rows = nl ? 3 : 1;
    card(p, x, y, cw, SR * rows);
    row_label(p, x + SP, y, cw - 120, "Night light", nl ? "Warmer colours, easier on the eyes at night" : "Off");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, nl, A_NIGHT, true);
    if (nl) {
        static const char *const LV[3] = { "Low", "Medium", "High" };
        u32 st = nightlight_strength(), sel = st < 35 ? 0u : st < 58 ? 1u : 2u;
        i32 segw = seg_w(LV, 3);
        row_sep(p, x + 1, y + SR, cw - 2);
        row_label(p, x + SP, y + SR, cw - segw - 60, "Warmth", "How far blue light is cut");
        segmented(p, x + cw - SP - segw, y + SR + (SR - 44) / 2, LV, 3, sel, A_NIGHT_LEVEL, true);
        row_sep(p, x + 1, y + 2 * SR, cw - 2);
        row_label(p, x + SP, y + 2 * SR, cw - 120, "Sunset to sunrise",
                  nightlight_scheduled() ? "On from 19:00 to 07:00" : "On all the time");
        toggle(x + cw - SP - UI_TOGGLE_W, y + 2 * SR + (SR - UI_TOGGLE_H) / 2, nightlight_scheduled(), A_NIGHT_SCHED, true);
    }
    y += SR * rows + 16;

    heading(p, x, y, "Desktop"); y += lh(1) + 10;
    bool sp = shellprefs_spatial();
    card(p, x, y, cw, SR * (sp ? 2 : 1));
    row_label(p, x + SP, y, cw - 120, "Spatial desktop", sp ? "Windows sit on an endless canvas you can zoom and move around" : "Off: a classic desktop, one screen for each Flow");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, sp, A_SPATIAL, true);
    if (sp) {
        row_sep(p, x + 1, y + SR, cw - 2);
        row_label(p, x + SP, y + SR, cw - 120, "Scroll to zoom", "On empty canvas. With the Care key held, scrolling always zooms.");
        toggle(x + cw - SP - UI_TOGGLE_W, y + SR + (SR - UI_TOGGLE_H) / 2, shellprefs_wheel_zooms(), A_WHEELZOOM, true);
    }
    y += SR * (sp ? 2 : 1) + 16;

    /* Widgets: the files in /system/widgets and ~/Widgets. */
    heading(p, x, y, "Widgets"); y += lh(1) + 10;
    u32 nw = 0; wh_info_t v;
    for (u32 i = 0; i < widgethost_count(); i++) nw += widgethost_info(i, &v);
    card(p, x, y, cw, SR * (i32)(nw + 1));
    for (u32 i = 0; i < widgethost_count(); i++) {
        if (!widgethost_info(i, &v)) continue;
        char t[40], d[160];
        ksprintf(t, "%s", v.title);
        if (!v.shown && t[0] >= 'a' && t[0] <= 'z') t[0] = (char)(t[0] - 32);
        if (v.err[0] && v.err_line) ksprintf(d, "Line %u: %s", v.err_line, v.err);
        else if (v.err[0]) ksprintf(d, "%s", v.err);
        else ksprintf(d, "%s", v.user ? "Yours, from your Widgets folder" : "Built in");
        const char *el = v.user ? "Edit" : "Customize";
        i32 bw = sbtn_w(el), tx = x + cw - SP - UI_TOGGLE_W;
        row_label(p, x + SP, y, cw - UI_TOGGLE_W - bw - 60, t, d);
        sbutton(p, tx - 14 - bw, y + (SR - 40) / 2, el, false, A_WIDGET_EDIT, (i16)i, true);
        toggle(tx, y + (SR - UI_TOGGLE_H) / 2, v.on && !v.paused, A_WIDGET, true);
        s_hits[s_nhits - 1].arg = (i16)i;
        row_sep(p, x + 1, y + SR, cw - 2);
        y += SR;
    }
    row_label(p, x + SP, y, cw - 160, "Your own", "Save a .cwidget file in your Widgets folder and it appears at once");
    row_button(p, x, y, cw, SR, "Open folder", false, A_WIDGET_DIR, 0);
    y += SR;
    return y - y0;
}

static void mini_desktop(i32 x, i32 y, i32 w, i32 h, bool dark) {
    /* The sun/moon disc is bigger than a narrow preview: clip the drawing to the
     * preview (intersected with the page viewport so scrolling still hides it). */
    i32 cx0 = x > s_view.x ? x : s_view.x, cy0 = y > s_view.y ? y : s_view.y;
    i32 cx1 = x + w < s_view.x + s_view.w ? x + w : s_view.x + s_view.w;
    i32 cy1 = y + h < s_view.y + s_view.h ? y + h : s_view.y + s_view.h;
    if (cx1 <= cx0 || cy1 <= cy0) return;
    gfx_set_clip(cx0, cy0, cx1 - cx0, cy1 - cy0);
    /* Dusk or Daylight in miniature: the ground, one window, the Shelf. */
    gfx_rect_rounded(x, y, w, h, TK_R_CONTROL, dark ? CD_DUSK_BG : CD_DAY_BG);
    i32 iw = w >= 100 ? 70 : w * 6 / 10, ix = x + 14;
    gfx_rect_rounded(ix, y + 12, iw, 40, TK_R(5), dark ? CD_DUSK_WIN : CD_WHITE);
    gfx_rect_rounded_outline(ix, y + 12, iw, 40, TK_R(5), dark ? CD_DUSK_EDGE : CD_DAY_EDGE);
    gfx_rect(x + 1, y + h - 10, w - 2, 9, dark ? CD_DUSK_PANE : CD_DAY_SHELF);
    gfx_rect_rounded_outline(x, y, w, h, TK_R_CONTROL, g_theme->line);
    gfx_set_clip(s_view.x, s_view.y, s_view.w, s_view.h);
}

static void wall_ring(i32 x, i32 y, i32 w, i32 h) {
    gfx_rect_rounded_outline(x - 3, y - 3, w + 6, h + 6, TK_R_BUTTON + 3, g_theme->ac);
    gfx_rect_rounded_outline(x - 2, y - 2, w + 4, h + 4, TK_R_BUTTON + 2, g_theme->ac);
}

/* ---- Looks, every token, look packs (Phase 9) ---------------------------------- */
static int  s_look_first;                 /* the first card the carousel shows */
static bool s_tok_open;                   /* "Every part of the look" is open */
static int  s_tok_id = -1;                /* the colour being typed */
static char s_tok_buf[16];
static char s_pack_msg[120];

/* A token of a Look, as a number; dflt when the Look leaves it alone. */
static i32 look_tok(const look_preset_t *l, int id, i32 dflt) {
    const char *t = l->tokens; char nm[32], v[32];
    static look_t k;
    while (looks_next_token(&t, nm, sizeof nm, v, sizeof v))
        if (look_find(nm) == id) { look_init(&k); if (look_put(&k, id, v)) return look_num(&k, id); }
    return dflt;
}
static u32 look_accent(const look_preset_t *l) {
    for (u32 i = 0; i < 12; i++) if (!kstrcmp(CD_WALLS[i].name, l->accent)) return CD_WALLS[i].color;
    return g_theme->ac;
}
/* One Look in miniature: its background, a window with its corners and colours, the
 * accent, its widgets and its layout (a Shelf strip, or the classic bar). */
static void look_card(const spal_t *p, i32 x, i32 y, i32 w, i32 ph, u32 i, bool cur, bool trying) {
    const look_preset_t *l = looks_at(i);
    i32 cx0 = x > s_view.x ? x : s_view.x, cy0 = y > s_view.y ? y : s_view.y;
    i32 cx1 = x + w < s_view.x + s_view.w ? x + w : s_view.x + s_view.w;
    i32 cy1 = y + ph < s_view.y + s_view.h ? y + ph : s_view.y + s_view.h;
    if (cx1 > cx0 && cy1 > cy0) {
        gfx_set_clip(cx0, cy0, cx1 - cx0, cy1 - cy0);
        /* its background in its own mode and accent, made once and kept */
        static struct { u32 *px; i32 w, h; u32 gen; } cache[8];
        const u32 *bgpx = NULL;
        if (i < 8) {
            if (!cache[i].px || cache[i].w != w || cache[i].h != ph || cache[i].gen != theme_generation() + 1) {
                if (cache[i].px && cache[i].w * cache[i].h < w * ph) { kfree(cache[i].px); cache[i].px = NULL; }
                if (!cache[i].px) cache[i].px = (u32 *)kmalloc((size_t)w * (size_t)ph * 4u);
                if (cache[i].px) {
                    care_wallpaper_render(cache[i].px, (u32)w, (u32)ph, (u32)w, l->dark, look_accent(l), l->wall);
                    cache[i].w = w; cache[i].h = ph; cache[i].gen = theme_generation() + 1;
                }
            }
            bgpx = cache[i].px;
        }
        if (bgpx) gfx_blit_argb_rounded(x, y, bgpx, w, ph, TK_R_CONTROL);
        else wallpaper_care_preview(x, y, w, ph, l->wall);
        i32 r = look_tok(l, LK_R_WINDOW, 12) / 2; if (r < 2) r = 2;
        i32 ww = w * 52 / 100, wh = ph * 50 / 100, wx = x + 14, wy = y + 14;
        u32 win = l->dark ? CD_DUSK_WIN : CD_WHITE, edge = l->dark ? CD_DUSK_EDGE : CD_DAY_EDGE;
        gfx_rect_rounded(wx, wy, ww, wh, r, win);
        gfx_rect_rounded_outline(wx, wy, ww, wh, r, edge);
        gfx_rect_rounded(wx + 8, wy + wh - 16, 30, 9, 4, look_accent(l));
        gfx_rect(wx + 8, wy + 9, ww / 2, 3, l->dark ? CD_DUSK_INK3 : CD_DAY_INK2);
        u32 nw = 0; const char *wl = l->widgets; char word[24];
        while (looks_next_word(&wl, word, sizeof word)) {
            gfx_rect_rounded(x + w - 14 - 22, y + 12 + (i32)nw * 26, 22, 22, TK_R(6), ui_mix(win, look_accent(l), 40));
            nw++;
        }
        if (l->spatial) gfx_rect_rounded(x + w / 2 - 34, y + ph - 14, 68, 9, 4, l->dark ? CD_DUSK_PANE : CD_DAY_SHELF);
        else gfx_rect(x + 1, y + ph - 11, w - 2, 10, l->dark ? CD_DUSK_PANE : CD_DAY_SHELF);
        gfx_set_clip(s_view.x, s_view.y, s_view.w, s_view.h);
    }
    gfx_rect_rounded_outline(x, y, w, ph, TK_R_CONTROL, p->line);
    if (cur || trying) {
        gfx_rect_rounded_outline(x - 3, y - 3, w + 6, ph + 6, TK_R_CONTROL + 3, g_theme->ac);
        if (cur) gfx_rect_rounded_outline(x - 2, y - 2, w + 4, ph + 4, TK_R_CONTROL + 2, g_theme->ac);
    }
    txt(x, y + ph + 8, l->name, p->ink, 1, true);
    gfx_str_role_fit(x, y + ph + 8 + lh(1), w, l->blurb, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}
static i32 sec_looks(const spal_t *p, i32 x, i32 y, i32 cw) {
    i32 y0 = y;
    u32 n = looks_count();
    int cur = looks_current(), tr = looks_trying();
    heading(p, x, y, "Looks");
    {
        char m[64];
        if (tr >= 0) ksprintf(m, "Trying %s: click to keep it", looks_at((u32)tr)->name);
        else kstrcpy(m, "Rest the pointer on one to try it");
        txt(x + cw - txt_w(m, 1, false), y, m, p->muted, 1, false);
    }
    y += lh(1) + 10;
    const i32 CW = 172, PH = 100, GAP = 14;
    i32 vis = (cw + GAP) / (CW + GAP);
    if (vis < 1) vis = 1;
    bool scroll = (i32)n > vis;
    if (scroll) vis = (cw - 2 * 34 + GAP) / (CW + GAP);
    if (vis < 1) vis = 1;
    if (s_look_first > (i32)n - vis) s_look_first = (i32)n - vis;
    if (s_look_first < 0) s_look_first = 0;
    i32 cardw = scroll ? (cw - 2 * 34 - (vis - 1) * GAP) / vis : (cw - (vis - 1) * GAP) / vis;
    if (cardw > 240) cardw = 240;
    i32 cx = x + (scroll ? 34 : 0), th = PH + 8 + lh(1) + lh(0) + 4;
    if (scroll) {
        bool l = s_look_first > 0, r = s_look_first + vis < (i32)n;
        ui_glyph(UI_GLYPH_CHEVRON_L, x + 4, y + PH / 2 - 10, 20, l ? p->ink : p->line);
        ui_glyph(UI_GLYPH_CHEVRON_R, x + cw - 24, y + PH / 2 - 10, 20, r ? p->ink : p->line);
        if (l) hit(rect_make(x, y, 30, PH), A_LOOK_SCROLL, -1, true);
        if (r) hit(rect_make(x + cw - 30, y, 30, PH), A_LOOK_SCROLL, 1, true);
    }
    for (i32 k = 0; k < vis && s_look_first + k < (i32)n; k++) {
        u32 i = (u32)(s_look_first + k);
        i32 lx = cx + k * (cardw + GAP);
        look_card(p, lx, y, cardw, PH, i, cur == (int)i && tr < 0, tr == (int)i);
        rect_t r = rect_make(lx, y, cardw, th);
        hit(r, A_LOOK, (i16)i, true);
        if (r.y >= s_view.y && r.y + PH <= s_view.y + s_view.h) looks_hover_add((int)i, r);
    }
    y += th + 18;
    return y - y0;
}

/* A token's value as people read it: "0.84", "12", "#3b7bf0", "fit". */
static void tok_show(int id, char *out) {
    const look_def_t *d = look_def(id);
    i32 v = theme_num(id);
    switch (d->type) {
    case LT_COLOR: out[0] = '#'; theme_color_hex((u32)v, out + 1); break;
    case LT_WHOLE: ksprintf(out, "%d", v); break;
    case LT_RATIO: {
        u32 a = (u32)(v < 0 ? 0 : v);
        ksprintf(out, "%u.%u%u", a / 1000, a / 100 % 10, a / 10 % 10);
        u32 n = (u32)kstrlen(out); while (out[n - 1] == '0') out[--n] = 0;
        if (out[n - 1] == '.') out[n - 1] = 0;
        break;
    }
    case LT_WORD: {
        const char *w = d->words; u32 k = 0, at = 0, o = 0;
        for (; w[at]; at++) { if (w[at] == ' ') { k++; continue; } if ((i32)k == v && o < 23) out[o++] = w[at]; }
        out[o] = 0;
        break;
    }
    default: kstrcpy(out, theme_text(id)[0] ? theme_text(id) : "(none)"); break;
    }
}
static u32 words_of(const char *w, const char **out, char store[][16], u32 max) {
    u32 n = 0, k = 0;
    for (; *w && n < max; w++) {
        if (*w == ' ') { if (k) { store[n][k] = 0; out[n] = store[n]; n++; k = 0; } continue; }
        if (k < 15) store[n][k++] = *w;
    }
    if (k && n < max) { store[n][k] = 0; out[n] = store[n]; n++; }
    return n;
}
static i32 tok_step(const look_def_t *d) {
    if (d->type == LT_WHOLE) { i32 s = (d->hi - d->lo) / 12; return s < 1 ? 1 : s; }
    i32 s = (d->hi - d->lo) / 20; s -= s % 50; return s < 50 ? 50 : s;
}
static i32 sec_tokens(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    i32 y0 = y;
    heading(p, x, y, "Every part of the look"); y += lh(1) + 10;
    card(p, x, y, cw, SR);
    row_label(p, x + SP, y, cw - 200, "Design tokens", s_tok_open ? "Colours, corners, glass, shadows, type and motion. Changes show at once." :
              "Every colour, corner, shadow, font and speed, one by one");
    i32 bx = row_button(p, x, y, cw, SR, s_tok_open ? "Hide" : "Show all", false, A_TOKENS, 0);
    if (s_tok_open) sbutton(p, bx - 10 - sbtn_w("Reset all"), y + (SR - 40) / 2, "Reset all", false, A_TOK_ALL_RESET, 0, true);
    y += SR;
    if (!s_tok_open) return y - y0 + 16;
    y += 8;
    card(p, x, y, cw, SR * LK_COUNT);
    for (int i = 0; i < LK_COUNT; i++) {
        const look_def_t *d = look_def(i);
        i32 ry = y + i * SR, right = x + cw - SP;
        if (i) row_sep(p, x + 1, ry, cw - 2);
        char val[48]; tok_show(i, val);
        bool changed = theme_changed(d->name);
        row_label(p, x + SP, ry, cw / 2 - 20, d->name, d->what);
        if (changed && !d->fixed && i != LK_FONT_UI && i != LK_WALL_PATH) {
            ui_glyph(UI_GLYPH_UNDO, right - 18, ry + (SR - 18) / 2, 18, p->muted);
            hit(rect_make(right - 24, ry, 28, SR), A_TOK_RESET, (i16)i, true);
            right -= 34;
        }
        if (d->fixed || i == LK_FONT_UI || i == LK_WALL_PATH) {
            const char *why = d->fixed ? "fixed" : i == LK_FONT_UI ? "under Font above" : "pick one above";
            char m[80]; ksprintf(m, "%s  (%s)", val, why);
            gfx_str_role_fit(right - 260, ry + (SR - lh(1)) / 2, 260, m, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            i32 tw = txt_w(m, 1, false); (void)tw;
            continue;
        }
        if (d->type == LT_COLOR) {
            i32 fw = 110, fx = right - fw, fy = ry + (SR - TK_BTN_SM_H) / 2;
            bool editing = s_tok_id == i && w->settings_field == F_TOKEN;
            field(p, rect_make(fx, fy, fw, TK_BTN_SM_H), editing ? s_tok_buf : val, "#rrggbb", editing, false);
            hit(rect_make(fx, fy, fw, TK_BTN_SM_H), A_TOK_EDIT, (i16)i, true);
            gfx_rect_rounded(fx - 34, ry + (SR - 24) / 2, 24, 24, TK_R(6), (u32)theme_num(i));
            gfx_rect_rounded_outline(fx - 34, ry + (SR - 24) / 2, 24, 24, TK_R(6), p->line);
        } else if (d->type == LT_WORD) {
            const char *lab[6]; static char store[6][16];
            u32 nw = words_of(d->words, lab, store, 6);
            i32 sw = seg_w(lab, nw);
            segmented(p, right - sw, ry + (SR - 44) / 2, lab, nw, (u32)theme_num(i), A_TOK_WORD, true);
            /* segmented() hits carry the word; the token rides in the high bits */
            for (u32 k = 0; k < s_nhits; k++) if (s_hits[k].act == A_TOK_WORD && s_hits[k].arg < 16) s_hits[k].arg = (i16)(i * 16 + s_hits[k].arg);
        } else {
            i32 bw = 32, vy = ry + (SR - TK_BTN_SM_H) / 2;
            i32 vw = 64, vx = right - bw - vw;
            bool lo = theme_num(i) <= d->lo, hi = theme_num(i) >= d->hi;
            ui_button(rect_make(right - bw, vy, bw, TK_BTN_SM_H), "+", UI_BTN_SECONDARY, hi ? UI_DISABLED : UI_NORMAL);
            ui_button(rect_make(vx - bw, vy, bw, TK_BTN_SM_H), "-", UI_BTN_SECONDARY, lo ? UI_DISABLED : UI_NORMAL);
            i32 tw = txt_w(val, 1, true);
            txt(vx + (vw - tw) / 2, ry + (SR - lh(1)) / 2, val, p->ink, 1, true);
            if (!hi) hit(rect_make(right - bw, ry, bw, SR), A_TOK_INC, (i16)i, true);
            if (!lo) hit(rect_make(vx - bw, ry, bw, SR), A_TOK_DEC, (i16)i, true);
        }
    }
    y += SR * LK_COUNT;
    return y - y0 + 16;
}
static i32 sec_packs(const spal_t *p, i32 x, i32 y, i32 cw) {
    i32 y0 = y;
    heading(p, x, y, "Look packs"); y += lh(1) + 10;
    u32 n = looks_packs_scan();
    i32 rows = 1 + (i32)n;
    card(p, x, y, cw, SR * rows);
    row_label(p, x + SP, y, cw - 200, "Share this look",
              s_pack_msg[0] ? s_pack_msg : "One file with the colours, background, widgets and layout");
    row_button(p, x, y, cw, SR, "Export", true, A_PACK_EXPORT, 0);
    for (u32 i = 0; i < n; i++) {
        i32 ry = y + SR * (i32)(i + 1);
        row_sep(p, x + 1, ry, cw - 2);
        row_label(p, x + SP, ry, cw - 160, looks_pack_name(i), looks_pack_path(i));
        row_button(p, x, ry, cw, SR, "Use", false, A_PACK_IMPORT, (i16)i);
    }
    y += SR * rows + 6;
    txt(x, y, "Packs in your home folder, Downloads and Documents show up here.", p->muted, 0, false);
    y += gfx_role_line_h(FONT_ROLE_UI, 0) + 14;
    return y - y0;
}

static i32 sec_appearance(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    y += sec_looks(p, x, y, cw);
    const careos_settings_t *cfg = settings_get();
    /* Theme cards (canvas ".tcard"): 8 px padding, 1.5 px edge, a 74 px
     * preview, the name under it; 10 px apart. */
    static const char *const names[3] = { "Daylight", "Dusk", "Auto" };
    static const u32 modes[3] = { 1, 0, 2 };
    const i32 PH = 74;
    i32 tw3 = (cw - 20) / 3, th = 8 + PH + 8 + lh(1) + 8;
    for (i32 i = 0; i < 3; i++) {
        bool sel = cfg->theme_mode == modes[i];
        i32 tx = x + i * (tw3 + 10), tw = i == 2 ? x + cw - tx : tw3;   /* the last one ends on the page edge */
        u32 edge = sel ? g_theme->ac : p->line;
        if (sel) gfx_rect_rounded(tx, y, tw, th, TK_R_WINDOW, g_theme->ac_soft);
        gfx_rect_rounded_outline(tx, y, tw, th, TK_R_WINDOW, edge);
        gfx_rect_rounded_outline(tx + 1, y + 1, tw - 2, th - 2, TK_R_WINDOW - 1, ui_mix(sel ? g_theme->ac_soft : p->body, edge, 128));
        i32 px = tx + 8, py = y + 8, pw = tw - 16;
        if (modes[i] == 2) {
            /* Auto: day on the left, night on the right (the canvas split). */
            i32 hw = pw / 2;
            gfx_rect_rounded(px, py, pw, PH, TK_R_CONTROL, CD_DAY_BG);
            gfx_rect_rounded(px + hw - 12, py, pw - hw + 12, PH, TK_R_CONTROL, CD_DUSK_BG);
            gfx_rect(px + hw, py, 12, PH, CD_DUSK_BG);
            gfx_rect(px + hw - 12, py, 12, PH, CD_DAY_BG);
            ui_glyph(UI_GLYPH_SUN, px + hw / 2 - 11, py + (PH - 22) / 2, 22, CD_DAY_INK2);
            ui_glyph(UI_GLYPH_MOON, px + hw + (pw - hw) / 2 - 11, py + (PH - 22) / 2, 22, CD_DUSK_INK2);
            gfx_rect_rounded_outline(px, py, pw, PH, TK_R_CONTROL, g_theme->line);
        } else mini_desktop(px, py, pw, PH, modes[i] == 0);
        txt(tx + 8, py + PH + 8, names[i], p->ink, 1, true);
        hit(rect_make(tx, y, tw, th), A_THEME, (i16)modes[i], true);
    }
    y += th + 16;

    /* Backgrounds: Arc, Dunes and Plain (drawn from the theme and the Flow's
     * accent), the colours, then the user's own pictures. */
    bool own = !wallpaper_is_care();
    heading(p, x, y, "Wallpaper");
    {
        const char *nm = own ? "Your picture" : care_wallpaper_name(wallpaper_style());
        txt(x + cw - gfx_str_role_width(nm, FONT_ROLE_UI, 1, FONT_W_REGULAR), y, nm, p->muted, 1, false);
    }
    y += lh(1) + 10;
    {
        i32 ww = 132, wh = 64, gap = 10, cols = (cw + gap) / (ww + gap);
        if (cols < 1) cols = 1;
        i32 n = 0;
        for (u32 t = 0; t < CARE_WALL_COUNT; t++) {
            if (t == CARE_WALL_LIVE) {
                y += ((n + cols - 1) / cols) * (wh + gap) + 6; n = 0;
                heading(p, x, y, "Moving"); y += lh(1) + 10;
            }
            i32 wx = x + (n % cols) * (ww + gap), wy = y + (n / cols) * (wh + gap);
            wallpaper_care_preview(wx, wy, ww, wh, t); gfx_rect_outline(wx, wy, ww, wh, g_theme->line);
            if (!own && wallpaper_style() == t) wall_ring(wx, wy, ww, wh);
            hit(rect_make(wx, wy, ww, wh), A_WALL, (i16)(WALLPAPER_CARE + t), true);
            n++;
        }
        y += ((n + cols - 1) / cols) * (wh + gap) + 2;
        txt(x, y, motion_reduced() ? "They stand still while Reduce motion is on." :
                  wallpaper_is_live() && gui_wall_gave_up() ? "It stands still: this computer is too slow to move it." :
                  "They rest when a window covers them or the computer is busy.", p->muted, 0, false);
        y += gfx_role_line_h(FONT_ROLE_UI, 0) + 14;

        heading(p, x, y, "Your pictures"); y += lh(1) + 10;
        u32 np = wallpics_scan();
        for (n = 0; n <= (i32)np; n++) {
            i32 wx = x + (n % cols) * (ww + gap), wy = y + (n / cols) * (wh + gap);
            rect_t r = rect_make(wx, wy, ww, wh);
            if (n == (i32)np) {                                       /* the last one: look in the folders */
                gfx_rect_rounded(wx, wy, ww, wh, TK_R_BUTTON, p->card);
                gfx_rect_rounded_outline(wx, wy, ww, wh, TK_R_BUTTON, p->line);
                ui_glyph(UI_GLYPH_FOLDER, wx + (ww - 20) / 2, wy + 12, 20, p->muted);
                i32 tw = gfx_str_role_width("Downloads", FONT_ROLE_UI, 0, FONT_W_REGULAR);
                txt(wx + (ww - tw) / 2, wy + 38, "Downloads", p->muted, 0, false);
                hit(r, A_OWNDIR, 0, true);
                break;
            }
            const u32 *px = wy + wh > s_view.y && wy < s_view.y + s_view.h ? wallpics_thumb((u32)n, ww, wh) : NULL;
            if (px) gfx_blit_argb_rounded(wx, wy, px, ww, wh, TK_R_BUTTON);
            else {
                gfx_rect_rounded(wx, wy, ww, wh, TK_R_BUTTON, p->card);
                ui_glyph(wallpics_bad((u32)n) ? UI_GLYPH_WARN : UI_GLYPH_IMAGE, wx + (ww - 20) / 2, wy + (wh - 20) / 2, 20, p->muted);
            }
            if (own && !kstrcmp(theme_text(LK_WALL_PATH), wallpics_path((u32)n))) wall_ring(wx, wy, ww, wh);
            if (!wallpics_bad((u32)n)) hit(r, A_OWNPIC, (i16)n, true);
        }
        y += ((i32)np / cols + 1) * (wh + gap) + 2;
        txt(x, y, np ? "From Downloads, Pictures and your home folder. In Files, right-click a picture to use it here."
                     : "Download or save a picture and it shows up here.", p->muted, 0, false);
        y += gfx_role_line_h(FONT_ROLE_UI, 0) + 14;
    }

    if (canvas_on()) {
        card(p, x, y, cw, SR);
        row_label(p, x + SP, y, cw - 120, "Colors from wallpaper",
                  theme_custom_active() ? "Your own theme is in use. Theme Studio can reset it." :
                  wallpaper_is_quiet() ? "Pick a colour or a picture above: this one is drawn from the accent" : "Windows, panels and the accent match the picture");
        toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, shellprefs_wall_colors(), A_WALLCOLORS, true);
        y += SR + 16;
    }

    /* Accent, "follows the Flow", font. The swatches drop to a second line
     * when the row is too narrow to hold them beside the label. With "Accent
     * follows the Flow" on, a swatch recolours the Flow in front. */
    u32 na = wm_flow_follow() ? (u32)TK_AC_COUNT : theme_accent_count();
    bool wrap = (i32)na * 38 + 18 + 150 > cw;
    i32 ah = wrap ? SR + 44 : SR, ch = ah + 2 * SR;
    card(p, x, y, cw, ch);
    {
        i32 step = 38, first, cy;
        char sub[64];
        bool taken = theme_palette() != NULL;                     /* the picture decides: the swatches rest */
        if (taken) kstrcpy(sub, "Taken from the wallpaper");
        else if (wm_flow_follow()) ksprintf(sub, "The colour of %s", wm_desktop_name(g_current_desktop));
        else kstrcpy(sub, "Shelf, focus edge, selection and main buttons");
        if (wrap) {
            step = (cw - 36 - 34) / (i32)(na > 1 ? na - 1 : 1);
            if (step > 38) step = 38;
            if (step < 20) step = 20;
            first = x + SP + 17; cy = y + SR + 20;
            row_label(p, x + SP, y, cw - 36, "Accent color", sub);
        } else {
            first = x + cw - SP - (i32)na * 38 + 8 + 15; cy = y + SR / 2;
            row_label(p, x + SP, y, first - 15 - x - 30, "Accent color", sub);
        }
        for (u32 i = 0; i < na; i++) {
            i32 cx = first + (i32)i * step;
            if (taken) { gfx_circle_fill(cx, cy, 15, ui_mix(p->card, theme_accent_swatch(i), 90)); continue; }
            if (theme_get_accent() == i) gfx_circle_fill(cx, cy, 19, p->ink);
            if (theme_get_accent() == i) gfx_circle_fill(cx, cy, 17, p->card);
            gfx_circle_fill(cx, cy, 15, theme_accent_swatch(i));
            i32 hw2 = step < 34 ? step : 34;
            hit(rect_make(cx - hw2 / 2, cy - 17, hw2, 34), A_ACCENT, (i16)i, true);
        }
    }
    row_sep(p, x + 1, y + ah, cw - 2);
    row_label(p, x + SP, y + ah, cw - 120, "Accent follows the Flow", "Only the Shelf, focus edge, selection and main buttons change");
    toggle(x + cw - SP - UI_TOGGLE_W, y + ah + (SR - UI_TOGGLE_H) / 2, wm_flow_follow(), A_FOLLOW, true);
    row_sep(p, x + 1, y + ah + SR, cw - 2);
    {
        const char *fn[8]; u32 nf = font_choice_count(); if (nf > 8) nf = 8;
        for (u32 i = 0; i < nf; i++) fn[i] = font_choice_label(i);
        u32 cur = font_choice_pos(font_active_index());
        i32 segw = seg_w(fn, nf);
        bool fits = segw < cw - 200;
        i32 fy = y + ah + SR;
        row_label(p, x + SP, fy, fits ? cw - segw - 50 : cw - 36, "Font", fits ? "Text in apps and the shell" : fn[cur < nf ? cur : 0]);
        if (fits) segmented(p, x + cw - SP - segw, fy + (SR - 44) / 2, fn, nf, cur, A_FONT, true);
        else hit(rect_make(x, fy, cw, SR), A_FONT, (i16)((cur + 1) % nf), true);   /* narrow: click cycles */
    }
    y += ch + 16;
    y += sec_tokens(w, p, x, y, cw);
    y += sec_packs(p, x, y, cw);
    return y - y0;
}

static i32 sec_sound(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    card(p, x, y, cw, SR);
    row_label(p, x + SP, y, cw - 120, "System sounds", mixer_has_backend() ? mixer_backend_name() : "Beeps from the PC speaker (no sound card found)");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, !speaker_muted(), A_SOUND, true);
    if (!mixer_has_backend()) return SR;
    /* Interface sounds need a real audio device; without one the row is hidden. */
    card(p, x, y + SR + 16, cw, SR);
    row_label(p, x + SP, y + SR + 16, cw - 120, "Interface sounds", "Short sounds for Home, Flow switches, snapping and the Trash");
    toggle(x + cw - SP - UI_TOGGLE_W, y + SR + 16 + (SR - UI_TOGGLE_H) / 2, wm_pref_ui_sounds(), A_UISOUND, true);
    return SR + 16 + SR;
}

/* Senders listed on the Notifications page (rebuilt each draw; A_NOTE_APP's arg indexes it). */
static notify_sender_t s_nsend[24];
static u32             s_nsend_n;

static i32 sec_notify(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    card(p, x, y, cw, 2 * SR);
    row_label(p, x + SP, y, cw - 120, "Do Not Disturb", "No banners or sounds; notifications still collect in the bell");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, notify_dnd(), A_DND, true);
    row_sep(p, x + 1, y + SR, cw - 2);
    u32 n = notify_count();
    char sub[48]; kutoa(n, sub, 10); kstrcat(sub, n == 1 ? " notification in the list" : " notifications in the list");
    row_label(p, x + SP, y + SR, cw - 160, "Notification list", sub);
    if (n) row_button(p, x, y + SR, cw, SR, "Clear all", false, A_CLEAR_NOTES, 0);

    /* Per app: on = banners and sound; off = muted (kept in the list quietly). */
    i32 hy = y + 2 * SR + 24;
    heading(p, x + 4, hy, "Apps");
    hy += 22;
    s_nsend_n = notify_senders(s_nsend, sizeof s_nsend / sizeof s_nsend[0]);
    card(p, x, hy, cw, (i32)s_nsend_n * SR);
    for (u32 i = 0; i < s_nsend_n; i++) {
        i32 ry = hy + (i32)i * SR;
        if (i) row_sep(p, x + 1, ry, cw - 2);
        bool muted = notify_app_muted(s_nsend[i].name);
        ui_app_icon(ui_icon_for_app(s_nsend[i].app), x + SP, ry + (SR - 24) / 2, 24);
        row_label(p, x + SP + 24 + 12, ry, cw - 140, s_nsend[i].name,
                  muted ? "Muted: kept in the list, no banner or sound" : "Banners and sound");
        ui_toggle(x + cw - SP - UI_TOGGLE_W, ry + (SR - UI_TOGGLE_H) / 2, !muted, UI_NORMAL);
        hit(rect_make(x + cw - SP - UI_TOGGLE_W - 4, ry + (SR - UI_TOGGLE_H) / 2 - 8, UI_TOGGLE_W + 8, UI_TOGGLE_H + 16), A_NOTE_APP, (i16)i, true);
    }
    return 2 * SR + 24 + 22 + (i32)s_nsend_n * SR;
}

static i32 sec_datetime(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    const careos_settings_t *cfg = settings_get();
    rtc_time_t t; clock_read_local(&t);
    char now[32], b[8];
    u32 hr = t.hour;
    if (!cfg->clock_24h) { hr = hr % 12; if (hr == 0) hr = 12; }
    kutoa(hr, now, 10); kstrcat(now, ":");
    if (t.minute < 10) kstrcat(now, "0");
    kutoa(t.minute, b, 10); kstrcat(now, b);
    if (!cfg->clock_24h) kstrcat(now, t.hour < 12 ? " AM" : " PM");
    card(p, x, y, cw, 3 * SR);
    row_label(p, x + SP, y, cw - 200, "Current time", "From the hardware clock and your time zone");
    i32 nw = txt_w(now, 3, true);
    txt(x + cw - SP - nw, gfx_role_label_y(y, SR, FONT_ROLE_UI, 3, FONT_W_BOLD), now, p->ink, 3, true);
    row_sep(p, x + 1, y + SR, cw - 2);
    row_label(p, x + SP, y + SR, cw - 120, "24-hour clock", "13:00 instead of 1:00 PM");
    toggle(x + cw - SP - UI_TOGGLE_W, y + SR + (SR - UI_TOGGLE_H) / 2, cfg->clock_24h != 0, A_24H, true);
    row_sep(p, x + 1, y + 2 * SR, cw - 2);
    char tz[16]; fmt_tz(cfg->tz_offset_min, tz);
    row_label(p, x + SP, y + 2 * SR, cw - 240, "Time zone", "A fixed offset from UTC (no daylight saving)");
    i32 bx = x + cw - SP - TK_IB, by = y + 2 * SR + (SR - TK_IB) / 2;
    gfx_rect_rounded(bx, by, TK_IB, TK_IB, TK_R_CONTROL, g_theme->card);
    ui_glyph(UI_GLYPH_CHEVRON_R, bx + 7, by + 7, 16, p->ink);
    hit(rect_make(bx, by, TK_IB, TK_IB), A_TZ, 1, true);
    i32 tw = txt_w(tz, 2, true);
    txt(bx - 12 - tw, gfx_role_label_y(y + 2 * SR, SR, FONT_ROLE_UI, 2, FONT_W_BOLD), tz, p->ink, 2, true);
    i32 lx = bx - 24 - tw - TK_IB;
    gfx_rect_rounded(lx, by, TK_IB, TK_IB, TK_R_CONTROL, g_theme->card);
    ui_glyph(UI_GLYPH_CHEVRON_L, lx + 7, by + 7, 16, p->ink);
    hit(rect_make(lx, by, TK_IB, TK_IB), A_TZ, -1, true);
    return 3 * SR;
}

static i32 sec_accounts(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    i32 y0 = y;
    const user_t *cu = (const user_t *)user_get_by_uid(user_current_uid());
    user_profile_t prof; kmemset(&prof, 0, sizeof prof);
    bool have = user_profile_get(user_current_name(), &prof);
    if (!s_name_loaded) {
        kstrncpy(s_name, have && prof.display_name[0] ? prof.display_name : user_current_name(), 31);
        s_name[31] = '\0'; s_name_loaded = true;
    }
    /* Profile card */
    i32 ph = 112;
    card(p, x, y, cw, ph);
    session_avatar(x + SP + 38, y + ph / 2, 38, prof.avatar_color, s_name, false);
    gfx_str_role_fit(x + 112, y + 26, cw - 130, s_name[0] ? s_name : user_current_name(), p->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    char role[96];
    kstrcpy(role, cu && cu->is_root ? "Administrator" : "Standard account");
    kstrcat(role, "  -  "); kstrcat(role, cu ? cu->home : "/");
    gfx_str_role_fit(x + 112, y + 26 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 4, cw - 130, role, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += ph + 16;

    /* A guest session has no stored account: say so instead of offering
     * controls that can't save. */
    if (!have) {
        card(p, x, y, cw, 104);
        txt(x + SP, y + 18, "Guest session", p->ink, 2, true);
        gfx_str_role_wrap(x + SP, y + 18 + lh(2) + 2, cw - 36,
                          "Nothing here is saved. Create an account on the login screen to keep a name, avatar and password.",
                          p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR, 3);
        return y + 104 - y0;
    }

    /* Name + avatar colour */
    heading(p, x, y, "Profile"); y += lh(1) + 10;
    card(p, x, y, cw, 140);
    i32 fx = x + cw / 2 - 40, fw = cw - (fx - x) - SP;
    row_label(p, x + SP, y, fx - x - 28, "Display name", "Shown on the login screen");
    i32 sbw = sbtn_w("Save");
    field(p, rect_make(fx, y + (SR - TK_BTN_SM_H) / 2, fw - sbw - 10, TK_BTN_SM_H), s_name, "Your name", w->settings_field == F_NAME, false);
    hit(rect_make(fx, y + (SR - TK_BTN_SM_H) / 2, fw - sbw - 10, TK_BTN_SM_H), A_FIELD, F_NAME, true);
    sbutton(p, x + cw - SP - sbw, y + 5, "Save", true, A_NAME_SAVE, 0, true);
    row_sep(p, x + 1, y + SR, cw - 2);
    row_label(p, x + SP, y + SR, fx - x - 28, "Avatar colour", NULL);
    {
        i32 a0 = fx + 20;
        i32 step = (x + cw - SP - 22 - a0) / 5;
        if (step > 52) step = 52;
        if (step < 22) { a0 = x + SP + 22; step = (x + cw - SP - 22 - a0) / 5; }   /* no room beside the label: use its row */
        if (step > 52) step = 52;
        i32 rr = step / 2 - 3; if (rr > 18) rr = 18; if (rr < 8) rr = 8;
        for (u32 i = 0; i < 6; i++) {
            i32 cx = a0 + (i32)i * step, cy = y + SR + 40;
            if (prof.avatar_color == i) gfx_circle_fill(cx, cy, rr + 4, g_theme->care);
            if (prof.avatar_color == i) gfx_circle_fill(cx, cy, rr + 2, p->card);
            session_avatar(cx, cy, rr, i, s_name, false);
            hit(rect_make(cx - step / 2, cy - 20, step, 40), A_AVATAR, (i16)i, true);
        }
    }
    y += 140 + 16;

    /* Password */
    heading(p, x, y, "Password"); y += lh(1) + 10;
    card(p, x, y, cw, 150);
    i32 hw = (cw - 18 * 2 - 12) / 2;
    field(p, rect_make(x + SP, y + 18, hw, 44), w->settings_old_pass, cu && cu->is_root ? "Current password (optional)" : "Current password", w->settings_field == F_OLDPW, true);
    hit(rect_make(x + SP, y + 18, hw, 44), A_FIELD, F_OLDPW, true);
    field(p, rect_make(x + SP + hw + 12, y + 18, hw, 44), w->settings_new_pass, "New password", w->settings_field == F_NEWPW, true);
    hit(rect_make(x + SP + hw + 12, y + 18, hw, 44), A_FIELD, F_NEWPW, true);
    /* strength meter for the new password */
    u32 bars = password_meter_bars(w->settings_new_pass);
    for (u32 i = 0; i < 4; i++) {
        u32 col = i < bars ? (bars <= 1 ? g_theme->error : bars <= 2 ? g_theme->warning : g_theme->success) : p->line;
        gfx_rect_rounded(x + SP + hw + 12 + (i32)i * (hw / 4), y + 70, hw / 4 - 6, 4, 2, col);
    }
    sbutton(p, x + SP, y + 92, "Update password", true, A_PW_APPLY, 0, true);
    if (w->settings_status[0]) {
        i32 bw = sbtn_w("Update password");
        gfx_str_role_fit(x + SP + bw + 16, gfx_role_label_y(y + 92, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), cw - bw - 60, w->settings_status,
                         w->settings_status_color ? w->settings_status_color : p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    y += 150;
    return y - y0;
}

/* Storage (canvas "storage"): used of total, a bar split by what uses the
 * disk, then Trash and Pictures. Folder sizes are summed when the page opens
 * (and after the Trash is emptied), not every frame. */
window_t *app_files_open_path(const char *path);     /* apps/app_files.c */

/* Canvas storage colours (NxOS "stor"); the same in Dusk and Daylight. */
#define STOR_SYSTEM CD_STOR_SYSTEM
#define STOR_FILES  CD_STOR_FILES
#define STOR_PICS   CD_STOR_PICS
#define STOR_TRASH  CD_STOR_TRASH
#include "disksetup.h"
static bool s_stor_valid;
static u64  s_stor_home, s_stor_pics, s_stor_trash;
static u32  s_stor_npics, s_stor_ntrash;

static u64 du(fs_node_t *d, u32 depth, u32 *files) {
    if (!d) return 0;
    if (d->type != FS_DIR) { if (files) (*files)++; return d->size; }
    if (depth > 8) return 0;
    char path[FS_PATH_MAX]; vfs_get_path(d, path, sizeof path);
    if (path[0]) { fs_node_t *r = vfs_resolve_path(path); if (r) d = r; }   /* loads ext2 children */
    u64 t = 0;
    for (u32 i = 0; i < d->child_count; i++) t += du(d->children[i], depth + 1, files);
    return t;
}
static void home_dir(char *out) {
    if (user_current_uid() == 0) kstrcpy(out, "/root"); else ksprintf(out, "/home/%s", user_current_name());
}
static void storage_scan(void) {
    char home[64], p[96];
    home_dir(home);
    s_stor_npics = 0; s_stor_ntrash = 0;
    s_stor_home = du(vfs_resolve_path(home), 0, NULL);
    ksprintf(p, "%s/Pictures", home); s_stor_pics = du(vfs_resolve_path(p), 0, &s_stor_npics);
    ksprintf(p, "%s/.Trash", home);   s_stor_trash = du(vfs_resolve_path(p), 0, NULL);
    s_stor_ntrash = trash_count(home);
    s_stor_valid = true;
}

/* "10.6 GB" / "820 MB" / "12 KB" */
static void fmt_size(u64 b, char *out) {
    char d[8];
    if (b >= (1ull << 30)) {
        u64 t = b * 10 / (1ull << 30);
        kutoa((u32)(t / 10), out, 10); kstrcat(out, "."); kutoa((u32)(t % 10), d, 10); kstrcat(out, d); kstrcat(out, " GB");
    } else if (b >= (1ull << 20)) { kutoa((u32)(b >> 20), out, 10); kstrcat(out, " MB"); }
    else { kutoa((u32)((b + 1023) >> 10), out, 10); kstrcat(out, " KB"); }
}

static i32 sec_storage(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    u64 total = 0, freeb = 0, could = 0; u32 pct = 0;
    if (disk_setup_busy(&pct) || (!ext2_is_mounted() && vfs_home_space(&total, &freeb))) {      /* files are kept, but few */
        bool busy = disk_setup_busy(NULL), can = vfs_setup_possible(&could); char d[24], t[80];
        card(p, x, y, cw, SR + 18);
        if (busy) {
            row_label_h(p, x + SP, y, SR + 6, cw - 2 * SP, "Setting up your disk", "You can go on working. If it is interrupted, your files stay where they are.");
            ui_progress(rect_make(x + SP, y + SR + 2, cw - 2 * SP, 6), pct, g_theme->ac);
            return SR + 18;
        }
        if (can) fmt_size(could, d);
        i32 bx = can ? row_button(p, x, y, cw, SR + 18, "Set up", true, A_DISK_SETUP, 0) : x + cw - SP;
        if (can) ksprintf(t, "Your disk has room for %s", d); else kstrcpy(t, "Only 48 KB of files are kept");
        row_label_h(p, x + SP, y, SR + 18, bx - x - 2 * SP, t,
                    disk_setup_failed() ? "Setting it up did not work. Nothing was changed; you can try again."
                    : can ? "Until it is set up, only 48 KB of files are kept. Setting it up keeps all you have." : "CareOS found something else on this disk and leaves it alone.");
        return SR + 18;
    }
    if (!ext2_space(&total, &freeb) || !total) {
        card(p, x, y, cw, SR + 18);
        row_label_h(p, x + SP, y, SR + 18, cw - 2 * SP, "No disk is mounted",
                    "Files live in memory and are lost at restart. Attach a disk and restart to keep them.");
        return SR + 18;
    }
    if (!s_stor_valid) storage_scan();
    u64 used = total - freeb;
    char a[24], b[24];

    /* Summary group: padding 16, 12 between parts. */
    i32 dlh = gfx_role_line_h(FONT_ROLE_DISPLAY, 1);
    i32 gh = 16 + dlh + 12 + 14 + 12 + lh(1) + 16;
    card(p, x, y, cw, gh);
    fmt_size(used, a); fmt_size(total, b);
    i32 iy = y + 16;
    gfx_str_role(x + 16, iy, a, p->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    i32 aw = gfx_str_role_width(a, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    char of[40]; kstrcpy(of, " used of "); kstrcat(of, b);
    i32 base = iy + dlh - lh(1) - 2;                       /* rough baseline match */
    txt(x + 16 + aw, base, of, p->ink2, 1, false);
    i32 dw = dot_text(0, 0, "ATA disk|ext2", 0, FONT_ROLE_UI, 1, FONT_W_REGULAR, false);
    if (x + 16 + aw + txt_w(of, 1, false) + 16 < x + cw - 16 - dw)
        dot_text(x + cw - 16 - dw, base, "ATA disk|ext2", p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, true);
    iy += dlh + 12;

    /* The bar: 14 px, 7 radius, 2 px between parts, free space is the track. */
    u64 home = s_stor_home > used ? used : s_stor_home;
    u64 pics = s_stor_pics, trash = s_stor_trash;
    if (pics + trash > home) { pics = home; trash = 0; }
    u64 files = home - pics - trash, sys = used - home;
    struct { const char *name; u64 v; u32 c; } part[4] = {
        { "System", sys, STOR_SYSTEM }, { "Your files", files, STOR_FILES },
        { "Pictures", pics, STOR_PICS }, { "Trash", trash, STOR_TRASH },
    };
    i32 bw = cw - 32;
    gfx_rect_rounded(x + 16, iy, bw, 14, 7, p->line);
    {
        i32 bx = x + 16;
        bool first = true;
        for (u32 i = 0; i < 4; i++) {
            if (!part[i].v) continue;
            i32 pw = (i32)(part[i].v * (u64)bw / total);
            if (pw < 3) pw = 3;
            if (bx + pw > x + 16 + bw) pw = x + 16 + bw - bx;
            if (pw <= 0) break;
            if (first && pw >= 14) { gfx_rect_rounded(bx, iy, pw, 14, 7, part[i].c); gfx_rect(bx + pw - 7, iy, 7, 14, part[i].c); }
            else gfx_rect(bx, iy, pw, 14, part[i].c);
            first = false;
            bx += pw;
            if (bx + 2 < x + 16 + bw) gfx_rect(bx, iy, 2, 14, p->body);
            bx += 2;
        }
    }
    iy += 14 + 12;
    /* Legend: dot, name, size (dim); 18 px between entries. */
    {
        i32 lx = x + 16;
        for (u32 i = 0; i < 4; i++) {
            if (!part[i].v) continue;
            fmt_size(part[i].v, a);
            i32 need = 8 + 7 + txt_w(part[i].name, 1, true) + 6 + txt_w(a, 1, false);
            if (lx + need > x + cw - 16) break;
            gfx_circle_fill(lx + 4, iy + lh(1) / 2, 4, part[i].c);
            txt(lx + 15, iy, part[i].name, p->ink, 1, true);
            txt(lx + 15 + txt_w(part[i].name, 1, true) + 6, iy, a, g_theme->tx3, 1, false);
            lx += need + 18;
        }
    }
    y += gh + 16;

    /* Trash and Pictures. */
    card(p, x, y, cw, 2 * SR);
    char note[64];
    if (s_stor_ntrash) ksprintf(note, "%u %s waiting to be deleted", s_stor_ntrash, s_stor_ntrash == 1 ? "item" : "items");
    else kstrcpy(note, "Empty");
    i32 bx = s_stor_ntrash ? row_button(p, x, y, cw, SR, "Empty Trash...", false, A_EMPTY_TRASH, 0) : x + cw - SP;
    row_label(p, x + SP, y, bx - x - 2 * SP, "Trash", note);
    row_sep(p, x + 1, y + SR, cw - 2);
    if (s_stor_npics) { fmt_size(s_stor_pics, a); ksprintf(note, "%u %s, %s", s_stor_npics, s_stor_npics == 1 ? "picture" : "pictures", a); }
    else kstrcpy(note, "No pictures yet");
    bx = row_button(p, x, y + SR, cw, SR, "Show in Files", false, A_SHOW_PICS, 0);
    row_label(p, x + SP, y + SR, bx - x - 2 * SP, "Pictures", note);
    y += 2 * SR;
    return y - y0;
}
/* ---- Updates (v0.10) ---------------------------------------------------------------
 * A new CareOS is published to the CareHub repository as the package
 * "careos-system". Checking compares its version with this one. CareOS runs from
 * its install disc, so a newer version is applied by starting from the new ISO:
 * there is no disk install to replace the kernel on yet, and the page says so. */
enum { UPD_NONE = 0, UPD_CURRENT, UPD_NEWER, UPD_ERROR };
static u32  s_upd_state;
static char s_upd_msg[112];
static char s_upd_ver[16];

static void updates_check(void) {
    if (!net_is_up()) { s_upd_state = UPD_ERROR; kstrcpy(s_upd_msg, "No network connection. Connect, then check again."); return; }
    if (pkgrepo_sync() != 0) {
        s_upd_state = UPD_ERROR;
        const char *e = pkgrepo_last_error();
        ksprintf(s_upd_msg, "Could not reach the repository%s%s", e && e[0] ? ": " : ".", e && e[0] ? e : "");
        return;
    }
    const repo_index_t *ix = pkgrepo_cached();
    const repo_pkg_t *p = ix ? repo_find(ix, "careos-system") : NULL;
    if (!p || version_compare(p->version, CAREOS_VERSION) <= 0) {
        s_upd_state = UPD_CURRENT;
        ksprintf(s_upd_msg, "CareOS %s is the newest version.", CAREOS_VERSION_SHORT);
        return;
    }
    s_upd_state = UPD_NEWER;
    kstrncpy(s_upd_ver, p->version, sizeof s_upd_ver - 1); s_upd_ver[sizeof s_upd_ver - 1] = 0;
    ksprintf(s_upd_msg, "CareOS %s is available.", s_upd_ver);
}

static i32 sec_updates(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    /* Status group: padding 18; a 48 px accent tile, title 16 bold over 13. */
    ui_glyph_t g = UI_GLYPH_UPDATE;
    char title[64], sub[128];
    const char *btn = "Check now";
    switch (s_upd_state) {
    case UPD_CURRENT:
        g = UI_GLYPH_CHECK; kstrcpy(title, "CareOS is up to date");
        kstrcpy(sub, s_upd_msg); btn = "Check again"; break;
    case UPD_NEWER:
        g = UI_GLYPH_DOWNLOAD; ksprintf(title, "CareOS %s is available", s_upd_ver);
        kstrcpy(sub, "This copy runs from its install disc: start from the new ISO. Your files on the disk stay.");
        btn = "Check again"; break;
    case UPD_ERROR:
        g = UI_GLYPH_WARN; kstrcpy(title, "Couldn't check for updates");
        kstrcpy(sub, s_upd_msg); btn = "Try again"; break;
    default:
        ksprintf(title, "%s %s", CAREOS_NAME, "(" CAREOS_VERSION ")");
        kstrcpy(sub, "Not checked yet. New versions come from the CareHub repository."); break;
    }
    i32 gh = 18 + 48 + 18;
    card(p, x, y, cw, gh);
    gfx_rect_rounded(x + 18, y + 18, 48, 48, TK_R(14), s_upd_state == UPD_ERROR ? g_theme->error : g_theme->ac);
    ui_glyph(g, x + 18 + 12, y + 18 + 12, 24, s_upd_state == UPD_ERROR ? g_theme->on_care : g_theme->ac_ink);
    i32 bw = gfx_str_role_width(btn, FONT_ROLE_UI, 1, FONT_W_BOLD) + 28;
    rect_t br = rect_make(x + cw - 18 - bw, y + 18 + (48 - TK_BTN_H) / 2, bw, TK_BTN_H);
    {
        i32 mx, my; wm_pointer(&mx, &my);
        ui_button(br, btn, UI_BTN_PRIMARY, rect_contains(br, mx, my) ? UI_HOVER : UI_NORMAL);
        hit(br, A_UPD_CHECK, 0, true);
    }
    {
        i32 tx = x + 18 + 48 + 14, tw = br.x - 14 - tx;
        i32 th = lh(2) + 2 + lh(1), ty = y + 18 + (48 - th) / 2;
        gfx_str_role_fit(tx, ty, tw, title, p->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        gfx_str_role_fit(tx, ty + lh(2) + 2, tw, sub, s_upd_state == UPD_ERROR ? g_theme->error : p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    y += gh + 16;

    /* What is in this version: padding 14 / 16, 8 px between lines. */
    static const struct { ui_glyph_t g; const char *t, *d; } NOTES[4] = {
        { UI_GLYPH_CALENDAR, "Calendar, Clock, Calculator, Photos.", "Everyday apps, all local, all native." },
        { UI_GLYPH_LAYERS,   "Flows.", "Up to six, each with its own accent and windows, saved." },
        { UI_GLYPH_NIGHT,    "Night light.", "A compositor pass, so it covers every app." },
        { UI_GLYPH_BOLT,     "Faster frames.", "Only what changed on screen is drawn again." },
    };
    i32 nl = lh(1) + 6;
    i32 ng = 14 + lh(0) + 8 + 4 * nl - 6 + 14;
    card(p, x, y, cw, ng);
    ui_label(x + 16, y + 14, "What's in this version");
    i32 ly = y + 14 + lh(0) + 8;
    for (u32 i = 0; i < 4; i++, ly += nl) {
        ui_glyph(NOTES[i].g, x + 16, ly + (lh(1) - 15) / 2 + 1, 15, g_theme->ac_tx);
        i32 tx = x + 16 + 15 + 10;
        i32 tw = txt_w(NOTES[i].t, 1, true);
        gfx_str_role_fit(tx, ly, x + cw - 16 - tx, NOTES[i].t, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (tx + tw + 6 < x + cw - 16)
            gfx_str_role_fit(tx + tw + 5, ly, x + cw - 16 - (tx + tw + 5), NOTES[i].d, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    y += ng + 16;
    y += gfx_str_role_wrap(x, y, cw, "CareOS runs from its install disc, so a new version is applied by starting from the new ISO. "
                           "Your settings and files on the disk are never touched.", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR, 3);
    return y - y0;
}

static i32 sec_about(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    const careos_settings_t *cfg = settings_get();
    /* Canvas About: rows with the value right-aligned and muted. */
    char cpu[52], mem[24], disp[40], up[32], disk[24], a[12], who[48];
    cpu_brand(cpu);
    if (pmm_ram_mib()) fmt_mib((u64)pmm_ram_mib() << 20, mem); else kstrcpy(mem, "Unknown");
    kutoa(SCREEN_W, disp, 10); kstrcat(disp, " x "); kutoa(SCREEN_H, a, 10); kstrcat(disp, a); kstrcat(disp, ", 32-bit colour");
    u32 s = timer_ms() / 1000u;
    if (s < 60u) kstrcpy(up, "Less than a minute");
    else { kutoa(s / 3600u, up, 10); kstrcat(up, " h "); kutoa((s / 60u) % 60u, a, 10); kstrcat(up, a); kstrcat(up, " min"); }
    u64 total = 0;
    if (ext2_space(&total, NULL)) { fmt_mib(total, disk); kstrcat(disk, " (ext2)"); } else kstrcpy(disk, "Not mounted");
    kstrncpy(who, user_current_name(), sizeof who - 1); who[sizeof who - 1] = '\0';
    const char *lab[9] = { "Version", "Kernel", "Signed in as", "Processor", "Memory", "Display", "Network adapter", "Disk", "Up for" };
    const char *val[9] = { CAREOS_VERSION " (" CAREOS_CODENAME ")", "CareOS x86_64", who, cpu, mem, disp,
                           e1000_is_up() ? "Intel PRO/1000 (e1000)" : "None found", disk, up };
    for (u32 g = 0; g < 2; g++) {
        u32 i0 = g ? 3 : 0, n = g ? 6 : 3;
        if (g) { heading(p, x, y, "This computer"); y += lh(1) + 10; }
        card(p, x, y, cw, (i32)n * SR);
        for (u32 k = 0; k < n; k++) {
            i32 ry = y + (i32)k * SR;
            if (k) row_sep(p, x + 1, ry, cw - 2);
            i32 lw = txt_w(lab[i0 + k], 1, false);
            txt(x + SP, gfx_role_label_y(ry, SR, FONT_ROLE_UI, 1, FONT_W_REGULAR), lab[i0 + k], p->ink, 1, false);
            i32 vmax = cw - 2 * SP - lw - 16, vw = txt_w(val[i0 + k], 1, false);
            if (vw > vmax) vw = vmax;
            gfx_str_role_fit(x + cw - SP - vw, gfx_role_label_y(ry, SR, FONT_ROLE_UI, 1, FONT_W_REGULAR), vmax, val[i0 + k], p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
        y += (i32)n * SR + 16;
    }
    heading(p, x, y, "Startup"); y += lh(1) + 10;
    card(p, x, y, cw, SR);
    row_label(p, x + SP, y, cw - 120, "Fast boot", "Skip the boot menu delay");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, cfg->boot_fast != 0, A_FASTBOOT, true);
    y += SR;
    return y - y0;
}

/* Pip (the desktop assistant). Saved per user in ~/.pip, so each account keeps its own. */
static u32 s_pip_reset_ms;
static i32 sec_pip(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    pip_brain_t *b = pip_brain();
    i32 y0 = y;
    char who[80];
    kstrcpy(who, b->name);
    kstrcat(who, " is your desktop helper. ");
    kstrcat(who, pip_saved() ? "These choices are saved for your account." : "This is a guest session, so these choices won't be saved.");
    y += gfx_str_role_wrap(x, y, cw, who, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2) + 8;
    card(p, x, y, cw, 4 * SR);
    struct { const char *t, *sub; bool on; u8 act; bool dim; } rows[4] = {
        { "Enable Pip", "Turn the assistant on or off. Off hides him and stops his help, chat and tips.", b->enabled, A_PIP_ON, false },
        { "Show Pip in the Shelf", "CareOS works the same with Pip hidden.", b->show, A_PIP_SHOW, !b->enabled },
        { "Animations", "Walking, blinking and bouncing. Off shows a calm still pose and no wandering.", b->anim, A_PIP_ANIM, !b->enabled },
        { "Tips and Suggestions", "A short tip now and then, only when you've been idle. Never while you're busy.", b->tips, A_PIP_TIPS, !b->enabled },
    };
    for (u32 i = 0; i < 4; i++) {
        i32 ry = y + (i32)i * SR;
        row_label(p, x + SP, ry, cw - 120, rows[i].t, rows[i].sub);
        i32 tx = x + cw - SP - UI_TOGGLE_W, ty = ry + (SR - UI_TOGGLE_H) / 2;
        if (rows[i].dim) ui_toggle(tx, ty, rows[i].on, UI_DISABLED);
        else toggle(tx, ty, rows[i].on, rows[i].act, true);
        if (i < 3) row_sep(p, x + 1, ry + SR - 1, cw - 2);
    }
    y += 4 * SR + 16;
    card(p, x, y, cw, 2 * SR);
    row_label(p, x + SP, y, cw - 200, "Pip's Home", "Chat, stats and dress-up.");
    row_button(p, x, y, cw, SR, "Open Home", false, A_PIP_HOME, 0);
    row_sep(p, x + 1, y + SR, cw - 2);
    row_label(p, x + SP, y + SR, cw - 200, "Reset Pip", "Back to the defaults above and his roaming habits. Keeps his name, outfit and memories.");
    bool armed = s_pip_reset_ms && timer_ms() - s_pip_reset_ms < 3000;
    const char *rl = armed ? "Sure?" : "Reset";
    row_button(p, x, y + SR, cw, SR, rl, armed, A_PIP_RESET, 0);
    y += 2 * SR;
    return y - y0 + 6;
}

/* -- Flows ------------------------------------------------------------------- */
static i32 sec_flows(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    y += gfx_str_role_wrap(x, y, cw, "Each Flow is a desktop of its own: it keeps its windows, where they sit and how you left the view. "
                           "Make up to six.", p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2) + 8;
    u32 n = wm_desktop_count();
    card(p, x, y, cw, (i32)n * SR);
    for (u32 i = 0; i < n; i++) {
        i32 ry = y + (i32)i * SR;
        if (i) row_sep(p, x + 1, ry, cw - 2);
        /* The dot cycles the Flow's accent. */
        gfx_circle_fill(x + SP + 6, ry + SR / 2, 6, theme_accent_color(wm_flow_accent(i), g_theme->is_dark));
        hit(rect_make(x + 4, ry + 7, 36, 36), A_FLOW_ACCENT, (i16)i, true);
        char meta[48];
        u32 wc = wm_flow_window_count(i);
        if (wc == 0) kstrcpy(meta, "Empty"); else ksprintf(meta, "%u %s", wc, wc == 1 ? "window" : "windows");
        if (i == g_current_desktop) kstrcat(meta, ", in front");
        i32 bx = x + cw - SP - UI_TOGGLE_W;
        toggle(bx, ry + (SR - UI_TOGGLE_H) / 2, wm_flow_focus(i), A_FLOW_FOCUS, true);
        s_hits[s_nhits - 1].arg = (i16)i;
        i32 fw = txt_w("Focus", 1, false);
        txt(bx - 10 - fw, gfx_role_label_y(ry, SR, FONT_ROLE_UI, 1, FONT_W_REGULAR), "Focus", p->muted, 1, false);
        bx -= 10 + fw + 16;
        if (n > 1) { i32 bw = sbtn_w("Remove"); bx -= bw; sbutton(p, bx, ry + 5, "Remove", false, A_FLOW_DEL, (i16)i, true); bx -= 8; }
        { i32 bw = sbtn_w("Rename"); bx -= bw; sbutton(p, bx, ry + 5, "Rename", false, A_FLOW_RENAME, (i16)i, true); }
        row_label(p, x + SP + 12 + 14, ry, bx - (x + SP + 26) - 12, wm_desktop_name(i), meta);
    }
    y += (i32)n * SR + 16;
    if (wm_flow_can_add()) { sbutton(p, x, y - 6, "New Flow", true, A_FLOW_NEW, 0, true); y += 28 + 16; }
    y += gfx_str_role_wrap(x, y, cw, "With Focus on, notifications wait in Later until you leave the Flow. "
                           "Notifications from other Flows always wait until you switch to them.",
                           g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2);
    return y - y0 + 6;
}

/* -- Keyboard ---------------------------------------------------------------- */
static int s_km_capture = -1;      /* the shortcut waiting for its new letter, or -1 */
static i32 sec_keyboard(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    i32 y0 = y;
    static const char *const CK[2] = { "Super", "Ctrl Space" };
    card(p, x, y, cw, SR);
    {
        i32 segw = seg_w(CK, 2);
        row_label(p, x + SP, y, cw - segw - 50, "Care key",
                  canvas_on() ? "Both open Home. Pick Ctrl Space to hold it like Super, for a virtual machine."
                              : "Opens Home. Both always work; this picks which one hints show.");
        segmented(p, x + cw - SP - segw, y + (SR - 44) / 2, CK, 2, wm_pref_care_key(), A_CAREKEY, true);
    }
    y += SR + 16;
    const char *care = CK[wm_pref_care_key() ? 1 : 0];
    static const char *const SPATIAL[][2] = {
        { "Open Home and search", "" }, { "Switch to Flow 1 to 6", "+ 1..6" }, { "Next window in this Flow", "Alt + Tab" },
        { "Go to the window beside this one", "+ Arrows" }, { "Go to this window, at 100 %", "+ Enter" },
        { "See every window", "@4" }, { "Back to 100 %", "+ 0" }, { "Zoom, or move around", "+ Scroll, Drag" },
        { "Snap, fill or minimize", "+ Shift + Arrows" }, { "Tile every window", "@1" }, { "Close window", "@2" },
        { "Lock", "@0" }, { "Clipboard history", "@3" },
    };
    static const char *const CLASSIC[][2] = {
        { "Open Home and search", "" }, { "Switch to Flow 1 to 6", "+ 1..6" }, { "Next window in this Flow", "Alt + Tab" },
        { "Snap left or right", "+ Left / Right" }, { "Fill the screen", "+ Up" }, { "Tile every window", "@1" },
        { "Minimize", "+ Down" }, { "Close window", "@2" }, { "Lock", "@0" }, { "Clipboard history", "@3" },
    };                                   /* "@n" rows are KM_* actions: click one, then press its new letter */
    const char *const (*ROWS)[2] = canvas_on() ? SPATIAL : CLASSIC;
    u32 nr = canvas_on() ? sizeof SPATIAL / sizeof SPATIAL[0] : sizeof CLASSIC / sizeof CLASSIC[0];
    card(p, x, y, cw, (i32)nr * 40);
    for (u32 i = 0; i < nr; i++) {
        i32 ry = y + (i32)i * 40;
        if (i) row_sep(p, x + 1, ry, cw - 2);
        txt(x + SP, gfx_role_label_y(ry, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), ROWS[i][0], p->ink, 1, false);
        char k[40];
        int act = ROWS[i][1][0] == '@' ? ROWS[i][1][1] - '0' : -1;
        if (act >= 0) {
            if (s_km_capture == act) kstrcpy(k, "Press a letter");
            else keymap_label((u32)act, k);
            hit(rect_make(x, ry, cw, 40), A_KEYMAP, (i16)act, true);
        } else if (ROWS[i][1][0] == '+') {
            /* Care + key shortcuts need the modifier held, which only Super can do. */
            ksprintf(k, "%s %s", canvas_on() ? care : "Super", ROWS[i][1]);
        } else if (ROWS[i][1][0]) kstrcpy(k, ROWS[i][1]);
        else kstrcpy(k, care);
        i32 kw = gfx_str_role_width(k, FONT_ROLE_MONO, 0, FONT_W_REGULAR) + 12;
        ui_kbd(x + cw - SP - kw, ry + (40 - 20) / 2, k);
    }
    y += (i32)nr * 40 + 16;
    y += gfx_str_role_wrap(x, y, cw, "Click Tile, Close, Lock or Clipboard history, then press the letter it should use with Super. "
                           "Inside a virtual machine the host usually keeps Super, so use Ctrl Space for Home there.",
                           p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR, 3) + 10;
    if (!keymap_is_default()) { sbutton(p, x, y, "Reset shortcuts", false, A_KEYRESET, 0, true); y += 44; }
    return y - y0 + 6;
}

/* -- Accessibility ------------------------------------------------------------ */
static i32 sec_access(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    const careos_settings_t *cfg = settings_get();
    /* trust: Seeing (kept per user in ~/.prefs, gui/userprefs.c). */
    static const char *const TS[3] = { "Default", "Large", "Larger" };
    u32 ts = a11y_text_scale(), tsel = ts >= 130 ? 2u : ts >= 115 ? 1u : 0u;
    i32 segw = seg_w(TS, 3);
    card(p, x, y, cw, 5 * SR);
    row_label(p, x + SP, y, cw - 120, "High contrast", "Stronger text, lines and focus edges");
    toggle(x + cw - SP - UI_TOGGLE_W, y + (SR - UI_TOGGLE_H) / 2, theme_high_contrast(), A_CONTRAST, true);
    row_sep(p, x + 1, y + SR, cw - 2);
    row_label(p, x + SP, y + SR, cw - segw - 60, "Text size", ts >= 130 ? "130 %" : ts >= 115 ? "115 %" : "100 %");
    segmented(p, x + cw - SP - segw, y + SR + (SR - 44) / 2, TS, 3, tsel, A_TEXTSIZE, true);
    row_sep(p, x + 1, y + 2 * SR, cw - 2);
    row_label(p, x + SP, y + 2 * SR, cw - 120, "Bigger pointer", "The arrow drawn at twice the size");
    toggle(x + cw - SP - UI_TOGGLE_W, y + 2 * SR + (SR - UI_TOGGLE_H) / 2, a11y_big_pointer(), A_BIGPTR, true);
    row_sep(p, x + 1, y + 3 * SR, cw - 2);
    row_label(p, x + SP, y + 3 * SR, cw - 120, "Reduce motion", "Windows, menus and Flows appear in place instead of moving");
    toggle(x + cw - SP - UI_TOGGLE_W, y + 3 * SR + (SR - UI_TOGGLE_H) / 2, wm_pref_reduce_motion(), A_MOTION, true);
    row_sep(p, x + 1, y + 4 * SR, cw - 2);
    row_label(p, x + SP, y + 4 * SR, cw - 120, "Reduce transparency", "Home and dialogs dim the desktop without blurring it");
    toggle(x + cw - SP - UI_TOGGLE_W, y + 4 * SR + (SR - UI_TOGGLE_H) / 2, cfg->reduce_transparency != 0, A_REDUCE, true);
    return 5 * SR;
}

typedef i32 (*sec_fn)(window_t *, const spal_t *, i32, i32, i32);
static i32 sec_apps(window_t *w, const spal_t *p, i32 x, i32 y, i32 cw) {
    (void)w;
    static const char *const WB[2] = { "Firefox", "CareOS Browser" };
    bool there = webopen_firefox() != 0;
    i32 segw = there ? seg_w(WB, 2) : txt_w(WB[1], 1, true);
    card(p, x, y, cw, SR);
    row_label(p, x + SP, y, cw - segw - 60, "Web browser", there ? "Opens links, searches and web pages" : "Firefox comes with the Linux disk, which this computer does not have");
    if (there) segmented(p, x + cw - SP - segw, y + (SR - 44) / 2, WB, 2, shellprefs_own_browser() ? 1 : 0, A_BROWSER, true);
    else txt(x + cw - SP - segw, y + (SR - lh(1)) / 2, WB[1], p->ink, 1, true);
    return SR;
}

static const sec_fn SECTION_FN[SET_COUNT] = {
    sec_network, sec_display, sec_appearance, sec_sound, sec_notify,
    sec_datetime, sec_accounts, sec_storage, sec_flows, sec_keyboard, sec_access, sec_pip, sec_apps, sec_updates, sec_about
};

/* -- App entry points ------------------------------------------------------ */
void app_settings_init(window_t *w){
    w->settings_tab = SET_APPEARANCE;
    w->settings_field = F_SEARCH;
    w->settings_old_pass[0] = '\0';
    w->settings_new_pass[0] = '\0';
    w->input_len = 0; w->input_buf[0] = '\0';
    w->settings_status[0] = '\0';
    s_name_loaded = false;
}

void app_settings_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    spal_t p = spal();
    s_nhits = 0;
    looks_hover_begin();                              /* the Looks page adds its cards again */
    if (w->settings_tab >= SET_COUNT) w->settings_tab = 0;

    /* Canvas ".side": 168 px, --pane, padding 10 / 8, 34 px rows 2 px apart.
     * No search field or account card: Home finds Settings pages, and the
     * Accounts page is in the list. */
    bool compact = cr.h > 0 && cr.w < 520;           /* icon rail instead of the full sidebar */
    i32 sb = compact ? 52 : TK_SIDE_W;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.body);
    gfx_rect(cr.x, cr.y, sb, cr.h, p.side);
    gfx_vline(cr.x + sb, cr.y, cr.h, p.line);
    i32 pmx, pmy; wm_pointer(&pmx, &pmy);

    i32 sx = cr.x + 8, sw = sb - 16;
    const i32 ROW = TK_ROW_H + 2;
    i32 list_top = cr.y + 10, list_h = cr.y + cr.h - 10 - list_top;
    if (list_h < ROW) list_h = ROW;
    i32 side_max = SET_COUNT * ROW - 2 - list_h; if (side_max < 0) side_max = 0;
    if (s_side_scroll > side_max) s_side_scroll = side_max;
    if (s_side_scroll < 0) s_side_scroll = 0;
    s_side_view = rect_make(cr.x, list_top, sb, list_h);
    gfx_set_clip(cr.x, list_top, sb, list_h);
    i32 y = list_top - s_side_scroll;
    for (u32 k = 0; k < SET_COUNT; k++) {
        u32 i = SETTINGS_ORDER[k];
        rect_t r = rect_make(sx, y, sw, TK_ROW_H);
        bool sel = i == w->settings_tab;
        ui_row(r, SECTION_GLYPH[i], compact ? NULL : SETTINGS_SECTIONS[i].title, rect_contains(r, pmx, pmy), sel, p.side);
        i32 h0 = r.y < list_top ? list_top : r.y;                   /* hit only the visible part */
        i32 h1 = r.y + r.h > list_top + list_h ? list_top + list_h : r.y + r.h;
        if (h1 > h0) hit(rect_make(r.x, h0, r.w, h1 - h0), A_SECTION, (i16)i, false);
        y += ROW;
    }
    gfx_clear_clip();
    if (side_max > 0) {
        i32 th = list_h * list_h / (list_h + side_max); if (th < 24) th = 24;
        i32 ty = list_top + (list_h - th) * s_side_scroll / side_max;
        gfx_rect_rounded_blend(cr.x + sb - 6, ty, 3, th, 1, p.ink, 70);
    }

    /* Canvas ".page": padding 22 / 26, h2 Display 24 bold, 16 px gap. */
    i32 padx = compact ? 14 : (cr.w - sb >= 560 ? 26 : 18);
    i32 mx = cr.x + sb + 1 + padx, mw = cr.x + cr.w - padx - mx;
    i32 top = cr.y + (cr.h < 380 ? 12 : 22);
    u32 sec = w->settings_tab;
    gfx_title(mx, top, SETTINGS_SECTIONS[sec].title, p.ink);          /* canvas: 24 px page title */
    i32 title_h = gfx_title_h();
    i32 body_top = top + title_h + 16;
    s_view = rect_make(cr.x + sb + 1, body_top, cr.w - sb - 1, cr.y + cr.h - body_top);
    i32 max_scroll = s_content_h - s_view.h + 22;
    if (max_scroll < 0) max_scroll = 0;
    if ((i32)w->scroll * 12 > max_scroll) w->scroll = (u32)((max_scroll + 11) / 12);
    i32 off = (i32)w->scroll * 12;
    if (off > max_scroll) off = max_scroll;
    gfx_set_clip(s_view.x, s_view.y, s_view.w, s_view.h);
    s_content_h = SECTION_FN[sec](w, &p, mx, body_top - off, mw);
    gfx_clear_clip();
    if (max_scroll > 0) {
        i32 th = s_view.h * s_view.h / (s_content_h + 22); if (th < 30) th = 30;
        i32 ty = s_view.y + (s_view.h - th) * off / max_scroll;
        gfx_rect_rounded_blend(cr.x + cr.w - 8, ty, 4, th, 2, p.ink, 70);
    }
}

/* -- Actions --------------------------------------------------------------- */
static void apply_theme_mode(u32 mode) {
    settings_set_theme_mode(mode);
    bool dark = mode == 0;
    if (mode == 2) dark = theme_auto_dark();
    if (mode <= 1) user_set_current_theme_preference(mode);
    theme_switch(dark);
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

static u32 slider_pct(rect_t r, i32 x) {
    i32 v = (x - (r.x + 10)) * 100 / (r.w - 20);
    return v < 0 ? 0 : v > 100 ? 100 : (u32)v;
}

/* Live value while dragging; nothing is saved until release. */
static void slider_live(u8 act, u32 pct) {
    const careos_settings_t *cfg = settings_get();
    if (act == A_BRIGHT)  { s_drag_val = 10 + pct * 90 / 100; gui_set_brightness_live(s_drag_val); }
    if (act == A_POINTER) { s_drag_val = 40 + pct * 160 / 100; s_drag_val -= s_drag_val % 10; }
    if (act == A_GLASS)   { s_drag_val = 100 - pct * 60 / 100; theme_set_glass(s_drag_val, cfg->reduce_transparency != 0); }
}

void app_settings_release(window_t *w) {
    (void)w;
    if (!s_drag_act) return;
    const careos_settings_t *cfg = settings_get();
    if (s_drag_act == A_BRIGHT)  settings_set_brightness(s_drag_val);
    if (s_drag_act == A_POINTER) settings_set_mouse_sensitivity(s_drag_val);
    if (s_drag_act == A_GLASS)   settings_set_glass(s_drag_val, cfg->reduce_transparency != 0);
    s_drag_act = 0;
}

/* Wheel over the sidebar scrolls the section list; elsewhere the page. */
bool app_settings_scroll(window_t *w, i32 x, i32 y, i32 delta) {
    (void)w;
    if (!rect_contains(s_side_view, x, y)) return false;
    s_side_scroll -= delta * 40;
    if (s_side_scroll < 0) s_side_scroll = 0;
    return true;
}

void app_settings_drag(window_t *w, i32 x, i32 y) {
    (void)w; (void)y;
    if (!s_drag_act) return;
    slider_live(s_drag_act, slider_pct(s_drag_r, x));
}

extern u8 *arp_lookup(u32 ip);
extern void arp_request(u32 tgt);

/* Each step runs only when the one before it passed; later ones are marked
 * skipped. The gateway step asks for its hardware address (ARP). */
static void run_diagnostics(void) {
    char a[24];
    s_dg_ran = true; s_dg_wait = false;
    for (u32 i = 0; i < DG_N; i++) { s_dg_st[i] = 3; kstrcpy(s_dg_meta[i], "skipped"); }
    u32 mbps = e1000_link_mbps();
    if (!e1000_is_up()) { s_dg_st[DG_LINK] = 2; kstrcpy(s_dg_meta[DG_LINK], "no adapter"); return; }
    if (!mbps) { s_dg_st[DG_LINK] = 2; kstrcpy(s_dg_meta[DG_LINK], "down"); return; }
    s_dg_st[DG_LINK] = 1;
    kstrcpy(s_dg_meta[DG_LINK], "up|"); kutoa(mbps, a, 10); kstrcat(s_dg_meta[DG_LINK], a); kstrcat(s_dg_meta[DG_LINK], " Mb/s");
    net_status_t net; net_status(&net);
    if (net.how == NET_ASKING) { kstrcpy(s_dg_meta[DG_ADDR], "asking"); s_dg_wait = true; return; }
    if (!net.ip) { s_dg_st[DG_ADDR] = 2; kstrcpy(s_dg_meta[DG_ADDR], "none"); return; }
    if (net.how == NET_FALLBACK) { s_dg_st[DG_ADDR] = 2; kstrcpy(s_dg_meta[DG_ADDR], "no answer, using "); }      /* and it may do */
    else s_dg_st[DG_ADDR] = net.how == NET_DHCP ? 1 : 3;
    term_ip_to_str(net.ip, s_dg_meta[DG_ADDR] + (net.how == NET_FALLBACK ? kstrlen(s_dg_meta[DG_ADDR]) : 0));
    if (!net_trylock()) {
        s_dg_st[DG_GW] = 2; kstrcpy(s_dg_meta[DG_GW], "network busy, try again");
        return;
    }
    u32 gw = net_get_gateway();
    if (!gw) { s_dg_st[DG_GW] = 2; kstrcpy(s_dg_meta[DG_GW], "no gateway"); }
    else {
        u32 t0 = timer_ms();
        if (!arp_lookup(gw)) {
            arp_request(gw);
            while (!arp_lookup(gw) && timer_ms() - t0 < 400) net_poll();
        }
        if (arp_lookup(gw)) { s_dg_st[DG_GW] = 1; term_ip_to_str(gw, s_dg_meta[DG_GW]); }
        else { s_dg_st[DG_GW] = 2; kstrcpy(s_dg_meta[DG_GW], "no answer"); }
    }
    if (s_dg_st[DG_GW] != 1) { net_unlock(); return; }
    u32 addr = 0;
    int rc = dns_resolve("example.com", &addr);
    net_unlock();
    if (rc == 0 && addr) { s_dg_st[DG_DNS] = 1; kstrcpy(s_dg_meta[DG_DNS], "example.com"); }
    else { s_dg_st[DG_DNS] = 2; kstrcpy(s_dg_meta[DG_DNS], net_get_dns_server() ? "no answer" : "no DNS server"); }
}

void app_settings_net_changed(void) { if (s_dg_wait) run_diagnostics(); }

static void apply_password(window_t *w) {
    int rc = user_change_password(user_current_name(),
        w->settings_old_pass[0] ? w->settings_old_pass : NULL, w->settings_new_pass);
    if (rc == 0) {
        settings_set_status(w, "Password updated", g_theme->success);
        w->settings_old_pass[0] = '\0'; w->settings_new_pass[0] = '\0';
    } else if (rc == -2) settings_set_status(w, "Use 8+ characters with upper, lower case and a digit", g_theme->warning);
    else if (rc == -4) settings_set_status(w, "The current password didn't match", g_theme->error);
    else settings_set_status(w, "Couldn't update the password", g_theme->error);
}

static void save_name(window_t *w) {
    user_profile_t prof; kmemset(&prof, 0, sizeof prof);
    user_profile_get(user_current_name(), &prof);
    kstrncpy(prof.display_name, s_name, sizeof prof.display_name - 1);
    prof.display_name[sizeof prof.display_name - 1] = '\0';
    if (user_profile_set(user_current_name(), &prof) == 0) settings_set_status(w, "Name saved", g_theme->success);
    else settings_set_status(w, "Couldn't save the name", g_theme->error);
}

static void do_action(window_t *w, const shit_t *h, i32 x) {
    const careos_settings_t *cfg = settings_get();
    switch (h->act) {
    case A_SECTION: w->settings_tab = (u32)h->arg; w->scroll = 0; w->settings_status[0] = '\0'; s_stor_valid = false; break;
    case A_SEARCH:  w->settings_field = F_SEARCH; break;
    case A_ACCOUNT: w->settings_tab = SET_ACCOUNTS; w->scroll = 0; break;
    case A_THEME:   apply_theme_mode((u32)h->arg); shellprefs_set_look(""); break;
    case A_LOOK:    looks_apply((u32)h->arg); break;
    case A_LOOK_SCROLL: s_look_first += h->arg; break;
    case A_TOKENS:  s_tok_open = !s_tok_open; break;
    case A_TOK_ALL_RESET: theme_unset("all"); shellprefs_set_look(""); break;
    case A_TOK_RESET: theme_unset(look_def(h->arg)->name); shellprefs_set_look(""); break;
    case A_TOK_DEC: case A_TOK_INC: {
        const look_def_t *d = look_def(h->arg);
        i32 v = theme_num(h->arg) + (h->act == A_TOK_INC ? tok_step(d) : -tok_step(d));
        if (v < d->lo) v = d->lo;
        if (v > d->hi) v = d->hi;
        char s[24];
        if (d->type == LT_RATIO) ksprintf(s, "%u.%u%u%u", (u32)v / 1000, (u32)v / 100 % 10, (u32)v / 10 % 10, (u32)v % 10);
        else ksprintf(s, "%d", v);
        looks_set(d->name, s);
        break;
    }
    case A_TOK_WORD: {
        int id = h->arg / 16; u32 k = (u32)(h->arg % 16);
        const char *lab[6]; static char store[6][16];
        if (k < words_of(look_def(id)->words, lab, store, 6)) looks_set(look_def(id)->name, lab[k]);
        break;
    }
    case A_TOK_EDIT:
        if (s_tok_id != h->arg || w->settings_field != F_TOKEN) {
            s_tok_id = h->arg; w->settings_field = F_TOKEN;
            s_tok_buf[0] = 0;                     /* typed afresh; the field shows the format meanwhile */
        }
        break;
    case A_PACK_EXPORT: {
        char path[96]; const char *why;
        if (looks_export(path, sizeof path, &why)) ksprintf(s_pack_msg, "Saved as %s", path);
        else kstrcpy(s_pack_msg, why);
        s_pack_msg[sizeof s_pack_msg - 1] = 0;
        break;
    }
    case A_PACK_IMPORT: {
        const char *why;
        if (looks_import(looks_pack_path((u32)h->arg), &why)) ksprintf(s_pack_msg, "Using %s", looks_pack_name((u32)h->arg));
        else kstrcpy(s_pack_msg, why);
        break;
    }
    case A_WALL:
        wallpics_none();                                  /* a picture of their own comes first otherwise */
        settings_set_wallpaper((u32)h->arg);
        shellprefs_set_look("");
        break;
    case A_OWNPIC:
        if (!wallpics_use(wallpics_path((u32)h->arg))) settings_set_status(w, "That picture can't be opened", g_theme->error);
        else shellprefs_set_look("");
        break;
    case A_OWNDIR: { char dl[96]; careflow_downloads_path(dl); app_files_open_path(dl); } break;
    case A_WALLCOLORS: shellprefs_set_wall_colors(!shellprefs_wall_colors()); break;
    case A_ACCENT:
        if (wm_flow_follow()) wm_flow_set_accent(g_current_desktop, (u32)h->arg);
        else settings_set_accent((u32)h->arg);
        shellprefs_set_look("");
        gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
        break;
    case A_FOLLOW:  wm_flow_set_follow(!wm_flow_follow()); gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); break;
    case A_MOTION:  wm_pref_set_reduce_motion(!wm_pref_reduce_motion()); break;
    case A_SPATIAL:   shellprefs_set_spatial(!shellprefs_spatial()); break;
    case A_WIDGET: { wh_info_t v; if (widgethost_info((u32)h->arg, &v)) widgethost_set((u32)h->arg, !(v.on && !v.paused)); } break;
    case A_WIDGET_EDIT: { const char *bad = widgethost_edit((u32)h->arg); if (bad) settings_set_status(w, bad, g_theme->error); } break;
    case A_WIDGET_DIR: {
        fs_node_t *f = carehub_home_file("Widgets", false), *any = f ? f : carehub_home_file(".widgets", true);
        if (!f && any && any->parent) f = vfs_mkdir(any->parent, "Widgets");
        if (f) { char d[96]; ksprintf(d, "/home/%s/Widgets", user_current_name()); app_files_open_path(d); }
        else settings_set_status(w, "Widgets can be changed once you have an account", g_theme->error);
        } break;
    case A_WHEELZOOM: shellprefs_set_wheel_zooms(!shellprefs_wheel_zooms()); break;
    case A_BROWSER: shellprefs_set_own_browser(h->arg == 1); break;
    case A_CONTRAST: theme_set_high_contrast(!theme_high_contrast()); break;
    case A_TEXTSIZE: { static const u32 PCT[3] = { 100, 115, 130 }; a11y_set_text_scale(PCT[h->arg > 2 ? 2 : h->arg]); } break;
    case A_BIGPTR:   a11y_set_big_pointer(!a11y_big_pointer()); break;
    case A_UISOUND: wm_pref_set_ui_sounds(!wm_pref_ui_sounds()); break;
    case A_NIGHT:       nightlight_set(!nightlight_enabled(), nightlight_strength(), nightlight_scheduled()); break;
    case A_NIGHT_LEVEL: { static const u32 LV[3] = { 25, 45, 70 }; nightlight_set(true, LV[h->arg > 2 ? 2 : h->arg], nightlight_scheduled()); } break;
    case A_UPD_CHECK:   updates_check(); break;
    case A_NIGHT_SCHED: nightlight_set(nightlight_enabled(), nightlight_strength(), !nightlight_scheduled()); break;
    case A_CAREKEY: wm_pref_set_care_key((u32)h->arg); break;
    case A_KEYMAP: s_km_capture = s_km_capture == h->arg ? -1 : h->arg; break;
    case A_KEYRESET: keymap_reset(); s_km_capture = -1; break;
    case A_FLOW_ACCENT: wm_flow_set_accent((u32)h->arg, (wm_flow_accent((u32)h->arg) + 1) % TK_AC_COUNT); break;
    case A_FLOW_FOCUS:  wm_flow_set_focus((u32)h->arg, !wm_flow_focus((u32)h->arg)); break;
    case A_FLOW_NEW:    shell_flow_new(false); break;
    case A_FLOW_DEL:    shell_flow_remove((u32)h->arg); break;
    case A_FLOW_RENAME: shell_flow_rename((u32)h->arg); break;
    case A_REDUCE:
        settings_set_glass(cfg->glass_alpha_pct, !cfg->reduce_transparency);
        theme_set_glass(cfg->glass_alpha_pct, cfg->reduce_transparency != 0);
        break;
    case A_FONT:
        { u32 reg = font_choice_reg((u32)h->arg); settings_set_font_family(reg);
        user_set_current_font_preference(reg); }
        gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
        break;
    case A_RES: {
        vesa_mode_t vm = vesa_mode_get((u32)h->arg);
        if (vesa_set_mode(vm.w, vm.h) == 0) settings_set_vesa_mode((u32)vm.w, (u32)vm.h);
        break;
    }
    case A_BRIGHT: case A_POINTER: case A_GLASS:
        s_drag_act = h->act; s_drag_r = h->r;
        slider_live(h->act, slider_pct(h->r, x));
        break;
    case A_SOUND:   speaker_set_muted(!speaker_muted()); break;
    case A_DND:     { bool on = !notify_dnd(); notify_set_dnd(on); settings_set_dnd(on); break; }
    case A_CLEAR_NOTES: notify_clear_all(); break;
    case A_NOTE_APP:
        if (h->arg >= 0 && (u32)h->arg < s_nsend_n)
            notify_set_app_muted(s_nsend[h->arg].name, !notify_app_muted(s_nsend[h->arg].name));
        break;
    case A_24H:     settings_set_clock_24h(!cfg->clock_24h); break;
    case A_TZ: {
        i32 cur = 0;
        for (i32 i = 0; i < TZ_N; i++) if (TZ_LIST[i] == cfg->tz_offset_min) cur = i;
        cur += h->arg;
        if (cur < 0) cur = 0;
        if (cur >= TZ_N) cur = TZ_N - 1;
        settings_set_tz_offset(TZ_LIST[cur]);
        break;
    }
    case A_FIELD:   w->settings_field = (u32)h->arg; break;
    case A_PW_APPLY: apply_password(w); break;
    case A_NAME_SAVE: save_name(w); break;
    case A_AVATAR: {
        user_profile_t prof; kmemset(&prof, 0, sizeof prof);
        user_profile_get(user_current_name(), &prof);
        prof.avatar_color = (u8)h->arg;
        user_profile_set(user_current_name(), &prof);
        break;
    }
    case A_DIAG:    run_diagnostics(); break;
    case A_DISK_SETUP: disk_setup_start(); s_stor_valid = false; break;
    case A_EMPTY_TRASH: {
        char home[64], msg[96];
        home_dir(home);
        u32 n = trash_count(home);
        ksprintf(msg, "%u %s will be deleted for good. This cannot be undone.", n, n == 1 ? "item" : "items");
        if (n && dialog_confirm("Empty Trash?", msg, "Empty Trash", "Cancel") == DLG_YES) trash_empty(home);
        s_stor_valid = false;
        break;
    }
    case A_SHOW_PICS: {
        char home[64], path[96];
        home_dir(home); ksprintf(path, "%s/Pictures", home);
        app_files_open_path(path);
        break;
    }
    case A_DHCP:
        if (net_trylock()) { net_dhcp_renew(); net_unlock(); }
        s_dg_wait = true;                      /* the next change of the network brings the result */
        for (u32 i = DG_ADDR; i < DG_N; i++) { s_dg_st[i] = 3; kstrcpy(s_dg_meta[i], i == DG_ADDR ? "asking" : "skipped"); }
        break;
    case A_FASTBOOT: settings_set_boot_fast(!cfg->boot_fast); break;
    case A_PIP_ON: {
        pip_brain_t *pb = pip_brain();
        pb->enabled = !pb->enabled;
        if (pb->enabled) { pb->show = true; pip_event(PE_GREET); pip_say("I'm back!", 2500); }
        pip_mark_dirty(); pip_save_now();
        break;
    }
    case A_PIP_SHOW: pip_brain()->show = !pip_brain()->show; pip_mark_dirty(); pip_save_now(); break;
    case A_PIP_ANIM: pip_brain()->anim = !pip_brain()->anim; pip_mark_dirty(); pip_save_now(); gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); break;
    case A_PIP_TIPS: pip_brain()->tips = !pip_brain()->tips; pip_mark_dirty(); pip_save_now(); break;
    case A_PIP_HOME: pip_open_home(); break;
    case A_PIP_RESET:
        if (s_pip_reset_ms && timer_ms() - s_pip_reset_ms < 3000) {
            pip_brain_defaults(pip_brain());
            s_pip_reset_ms = 0;
            pip_mark_dirty(); pip_save_now();
            pip_event(PE_GREET); pip_say("All reset!", 2500);
        } else s_pip_reset_ms = timer_ms();
        break;
    default: break;
    }
}

void app_settings_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    (void)m;
    for (u32 i = s_nhits; i-- > 0;) {
        const shit_t *h = &s_hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->content && !rect_contains(s_view, x, y)) continue;
        do_action(w, h, x);
        userprefs_save();          /* trust: ~/.prefs, written only when a kept value changed */
        return;
    }
}

static void edit_buf(char *buf, u32 cap, u32 *len_io, char c) {
    u32 len = len_io ? *len_io : (u32)kstrlen(buf);
    if (c == '\b') { if (len) buf[--len] = '\0'; }
    else if (c >= 32 && c < 127 && len + 1 < cap) { buf[len++] = c; buf[len] = '\0'; }
    if (len_io) *len_io = len;
}

void app_settings_key(window_t *w, char c) {
    u8 k = (u8)c;
    if (s_km_capture >= 0) {                          /* the next letter becomes that shortcut; anything else cancels */
        keymap_set((u32)s_km_capture, c);
        s_km_capture = -1;
        return;
    }
    if (k == KEY_NAV_UP || k == KEY_NAV_DOWN) {
        if (w->settings_field != F_SEARCH) return;
        /* Up / Down walk the sidebar in its order. */
        u32 cur = 0;
        for (u32 i = 0; i < SET_COUNT; i++) if (SETTINGS_ORDER[i] == w->settings_tab) cur = i;
        cur = k == KEY_NAV_UP ? (cur + SET_COUNT - 1) % SET_COUNT : (cur + 1) % SET_COUNT;
        w->settings_tab = SETTINGS_ORDER[cur]; w->scroll = 0;
        return;
    }
    if (k == KEY_NAV_PGDN) { w->scroll += 20; return; }
    if (k == KEY_NAV_PGUP) { w->scroll = w->scroll > 20 ? w->scroll - 20 : 0; return; }
    if (c == 0x1B) {
        if (w->settings_field != F_SEARCH) w->settings_field = F_SEARCH;
        else { w->input_len = 0; w->input_buf[0] = '\0'; }
        return;
    }
    if (c == '\t' && w->settings_tab == SET_ACCOUNTS) {
        w->settings_field = w->settings_field == F_SEARCH ? F_NAME : w->settings_field == F_NAME ? F_OLDPW :
                            w->settings_field == F_OLDPW ? F_NEWPW : F_SEARCH;
        return;
    }
    switch (w->settings_field) {
    case F_TOKEN:
        if (c == '\n') {
            if (s_tok_id >= 0 && !looks_set(look_def(s_tok_id)->name, s_tok_buf))
                settings_set_status(w, "Type a colour as #rrggbb", g_theme->warning);
            w->settings_field = F_SEARCH; s_tok_id = -1;
            return;
        }
        edit_buf(s_tok_buf, 8, NULL, c);
        return;
    case F_NAME:
        if (c == '\n') { save_name(w); return; }
        edit_buf(s_name, sizeof s_name, NULL, c);
        return;
    case F_OLDPW:
        if (c == '\n') { w->settings_field = F_NEWPW; return; }
        edit_buf(w->settings_old_pass, sizeof w->settings_old_pass, NULL, c);
        return;
    case F_NEWPW:
        if (c == '\n') { apply_password(w); return; }
        edit_buf(w->settings_new_pass, sizeof w->settings_new_pass, NULL, c);
        return;
    default:
        /* No search field on the sidebar: Home finds Settings pages. */
        return;
    }
}

void app_settings_apply_theme(u32 mode) { apply_theme_mode(mode); }

void app_settings_show(u32 section) {
    extern void shell_launch(app_id_t app, const char *title); extern const char *shell_app_name(app_id_t app);
    shell_launch(APP_SETTINGS, shell_app_name(APP_SETTINGS));
    window_t *w = wm_find_app(APP_SETTINGS);
    if (w) { w->settings_tab = section; w->scroll = 0; w->input_buf[0] = 0; w->input_len = 0; s_stor_valid = false; wm_touch(w); }
}
