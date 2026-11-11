/* apps/app_themestudio.c -- Theme Studio: a visual editor for CareOS themes and widgets.
 *
 * Pick the accent, background, surface and text colours from a palette or by hex,
 * choose dock position, glass and which desktop widgets show, and watch a live
 * miniature desktop change. Contrast is checked as you go. Apply recolours the
 * running desktop (and is remembered), Export writes a shareable theme package
 * (a .care file CareHub can install), Reset restores the designed look.
 * The package format and the colour maths are gui/theme_pkg.c (host-tested). */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "widgets.h"

#define SHITS 96
enum { SV_COLOURS = 0, SV_LAYOUT };
enum {
    SA_NONE = 0, SA_TAB, SA_MODE, SA_SEL, SA_SWATCH, SA_HEX, SA_NAME, SA_STEP, SA_DOCK, SA_AUTOHIDE,
    SA_GLASS, SA_WIDGET, SA_APPLY, SA_RESET, SA_EXPORT, SA_INSTALL, SA_DEFAULT
};
typedef struct { rect_t r; u8 act; i32 arg; } shit_t;

typedef struct {
    theme_pkg_t cur;
    u32  view, sel;              /* sel: 0 accent, 1 background, 2 surface, 3 text */
    u8   focus;                  /* 0 none, 1 name, 2 hex */
    char hex[8]; u32 hex_len;
    char name[32]; u32 name_len;
    shit_t hits[SHITS]; u32 nhits;
    char status[64];
} sstate_t;

static const u32 PALETTE[24] = {
    0xFF7A59, 0xFF5F57, 0xF5B83D, 0xFFD166, 0x34C759, 0x2FA39A, 0x559AFF, 0x8C9BFF,
    0xA855F7, 0xE879B9, 0xFFFFFF, 0xE9ECF7, 0x9AA3BD, 0x4A5168, 0x2D3243, 0x151B2E,
    0x0D1120, 0x0B1020, 0x000000, 0x161A2B, 0xFAFAFD, 0xFFF4E6, 0xE6F4EA, 0x1E293B,
};
static const char *const SLOT_NAME[4] = { "Accent", "Background", "Surface", "Text" };

static u32 *slot(sstate_t *s, u32 i) {
    return i == 0 ? &s->cur.primary : i == 1 ? &s->cur.bg : i == 2 ? &s->cur.surface : &s->cur.text;
}
static i32 slh(u32 n) { return gfx_role_line_h(FONT_ROLE_UI, n); }
static void sh(sstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < SHITS) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 bw(const char *l) { return gfx_str_role_width(l, FONT_ROLE_UI, 1, FONT_W_BOLD) + 26; }

static void load_hex(sstate_t *s) {
    theme_color_hex(*slot(s, s->sel), s->hex);
    s->hex_len = 6;
}

static void set_name(sstate_t *s, const char *n) {
    kstrncpy(s->name, n, 31); s->name[31] = '\0'; s->name_len = (u32)kstrlen(s->name);
    kstrcpy(s->cur.name, s->name);
}

static sstate_t *sst(window_t *w) {
    if (!w->app_state) {
        sstate_t *s = (sstate_t *)kmalloc(sizeof(sstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        w->app_state = s;
        theme_pkg_default(&s->cur, g_theme->is_dark);
        s->cur.primary = g_theme->care;
        s->cur.glass_pct = settings_get()->glass_alpha_pct;
        s->cur.dock_pos = settings_get()->dock_position;
        s->cur.dock_autohide = settings_get()->dock_autohide != 0;
        s->cur.widgets = widgets_get_mask();
        set_name(s, "My theme");
        load_hex(s);
    }
    return (sstate_t *)w->app_state;
}

void app_themestudio_init(window_t *w) { sstate_t *s = sst(w); (void)s; }

/* Load a theme package (.care) or a bare .ctheme file into the editor. */
void app_themestudio_open_pkg(const char *path) {
    fs_node_t *f = vfs_resolve_path(path);
    if (!f || f->type != FS_FILE) { notify_push("Theme Studio", "File not found", g_theme->error); return; }
    theme_pkg_t t;
    const char *txt = vfs_file_str(f);
    if (!theme_pkg_from_care(txt, f->size, &t) && !theme_pkg_parse(txt, f->size, &t)) {
        notify_push("Theme Studio", "That isn't a theme package", g_theme->error); return;
    }
    window_t *w = wm_open(APP_THEMESTUDIO, "Theme Studio", 60, 40, 980, 640);
    sstate_t *s = w ? sst(w) : NULL;
    if (!s) return;
    s->cur = t; set_name(s, t.name); s->sel = 0; load_hex(s);
}

static void pill(sstate_t *s, rect_t r, const char *label, bool on, u8 act, i32 arg) {
    /* Actions are buttons; choices are chips that show which one is picked. */
    i32 mx, my; wm_pointer(&mx, &my);
    ui_state_t st = rect_contains(r, mx, my) ? UI_HOVER : UI_NORMAL;
    if (act == SA_APPLY || act == SA_EXPORT || act == SA_INSTALL || act == SA_RESET || act == SA_DEFAULT)
        ui_button(r, label, on ? UI_BTN_PRIMARY : UI_BTN_SECONDARY, st);
    else ui_chip(r, label, UI_ICON_COUNT, on, st);
    sh(s, r, act, arg);
}

static void field(sstate_t *s, rect_t r, const char *text, u32 len, const char *hint, bool focus, u8 act) {
    ui_field_frame(r, TK_R_BUTTON, focus);
    i32 ty = r.y + (r.h - slh(1)) / 2;
    if (len) gfx_str_role_fit(r.x + 10, ty, r.w - 20, text, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else gfx_str_role_fit(r.x + 10, ty, r.w - 20, hint, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (focus && ((timer_ms() / 500) & 1) == 0) {
        i32 cx = r.x + 10 + (len ? gfx_str_role_width(text, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0);
        if (cx < r.x + r.w - 6) gfx_rect(cx + 1, ty + 1, 2, slh(1) - 2, g_theme->ac);
    }
    sh(s, r, act, 0);
}

static void label(i32 x, i32 y, const char *t) { gfx_str_role(x, y, t, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD); }

/* The live miniature desktop. Everything is drawn from the draft, not from g_theme. */
static void draw_preview(const theme_pkg_t *t, rect_t p) {
    gfx_set_clip(p.x, p.y, p.w, p.h);
    gfx_rect_rounded(p.x, p.y, p.w, p.h, 16, t->bg);
    u32 bar = theme_color_mix(t->surface, t->bg, 60);
    /* window */
    i32 dock_h = 34, wx = p.x + 24, wy = p.y + 34, ww = p.w * 56 / 100, wh = p.h - 34 - 22;
    if (t->dock_pos == 0) wh -= dock_h + 8;
    else wx += dock_h + 8;
    gfx_shadow_soft(wx, wy, ww, wh, 10);
    gfx_rect_rounded(wx, wy, ww, wh, 10, t->surface);
    gfx_rect_rounded(wx, wy, ww, 22, 10, theme_color_mix(t->surface, t->text, 18));
    gfx_rect(wx, wy + 12, ww, 10, theme_color_mix(t->surface, t->text, 18));
    gfx_rect_rounded(wx + ww - 46, wy + 6, 38, 10, 5, theme_color_mix(t->surface, t->text, 44));   /* the capsule */
    gfx_str_role_fit(wx + 14, wy + 30, ww - 28, "Hello from your theme", t->text, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role_fit(wx + 14, wy + 30 + slh(1) + 2, ww - 28, "Secondary text sits a little quieter.", theme_color_mix(t->text, t->surface, 100), FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_rect_rounded(wx + 14, wy + 30 + slh(1) + slh(0) + 12, ww - 28, 22, 8, theme_color_mix(t->primary, t->surface, 110));
    gfx_str_role_fit(wx + 22, wy + 30 + slh(1) + slh(0) + 12 + (22 - slh(0)) / 2, ww - 44, "Selected item", t->text, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    i32 by = wy + wh - 38;
    u32 onp = theme_color_luma(t->primary) > 150 ? 0x2A120Au : 0xFFFFFFu;
    gfx_rect_rounded(wx + 14, by, 88, 26, 13, t->primary);
    gfx_str_role(wx + 14 + (88 - gfx_str_role_width("Button", FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2, by + (26 - slh(0)) / 2, "Button", onp, FONT_ROLE_UI, 0, FONT_W_BOLD);
    /* widgets (right column) */
    i32 cwid = p.w - ww - 24 - 24 - (t->dock_pos == 0 ? 0 : dock_h + 8) - 12;
    if (cwid > 40) {
        i32 cx = wx + ww + 12, cy = wy;
        /* The glance card of the Next desktop: the day, then two meters. */
        i32 gh = 10 + slh(1) + 8 + 2 * 16 + 4;
        gfx_rect_rounded(cx, cy, cwid, gh, 10, t->surface);
        gfx_str_role_fit(cx + 10, cy + 10, cwid - 20, "Today", t->text, FONT_ROLE_UI, 1, FONT_W_BOLD);
        for (i32 i = 0; i < 2; i++) {
            i32 my = cy + 10 + slh(1) + 10 + i * 16;
            gfx_rect_rounded(cx + 10, my, cwid - 20, 4, 2, theme_color_mix(t->surface, t->text, 40));
            gfx_rect_rounded(cx + 10, my, (cwid - 20) * (i ? 30 : 55) / 100, 4, 2, t->primary);
        }
    }
    /* dock */
    u8 ga = (u8)(t->glass_pct * 255 / 100);
    i32 n = 5, ic = 20, gap = 8;
    if (t->dock_pos == 0) {
        i32 dx = p.x + 6, dy = p.y + p.h - dock_h;      /* the Shelf: the full width, flat */
        (void)ga;
        gfx_rect(p.x, dy, p.w, dock_h, bar);
        for (i32 i = 0; i < n; i++) gfx_rect_rounded(dx + gap + i * (ic + gap), dy + (dock_h - ic) / 2, ic, ic, 6, i == 1 ? t->primary : theme_color_mix(t->surface, t->text, 60));
    } else {
        i32 dh = n * (ic + gap) + gap, dy = p.y + 20 + (p.h - 20 - dh) / 2;
        i32 dx = t->dock_pos == 1 ? p.x + 8 : p.x + p.w - dock_h - 8;
        gfx_rect_rounded_blend(dx, dy, dock_h, dh, 12, t->surface, ga);
        for (i32 i = 0; i < n; i++) gfx_rect_rounded(dx + (dock_h - ic) / 2, dy + gap + i * (ic + gap), ic, ic, 6, i == 1 ? t->primary : theme_color_mix(t->surface, t->text, 60));
    }
    gfx_clear_clip();
}

static void contrast_line(i32 x, i32 y, i32 maxw, const char *what, u32 a, u32 b, u32 need) {
    u32 c = theme_contrast_x10(a, b);
    char m[64]; ksprintf(m, "%s  %u.%u:1  %s", what, (unsigned)(c / 10), (unsigned)(c % 10), c >= need ? "OK" : "low");
    gfx_str_role_fit(x, y, maxw, m, c >= need ? g_theme->success : g_theme->warning, FONT_ROLE_UI, 0, FONT_W_BOLD);
}

void app_themestudio_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    sstate_t *s = sst(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    if (!s) return;
    s->nhits = 0;
    theme_pkg_t *t = &s->cur;
    i32 lw = cr.w >= 900 ? 380 : 330;
    i32 x = cr.x + 20, y = cr.y + 18, cw = lw - 20;
    gfx_vline(cr.x + lw + 4, cr.y, cr.h, g_theme->line);

    /* name + tabs */
    field(s, rect_make(x, y, cw, 36), s->name, s->name_len, "Theme name", s->focus == 1, SA_NAME);
    y += 50;
    /* The old Layout tab (dock side, auto-hide, glass strength) is not offered:
     * the Shelf has none of those, so its controls would do nothing. */
    s->view = SV_COLOURS;

    if (s->view == SV_COLOURS) {
        label(x + 2, y, "MODE");
        y += slh(0) + 6;
        pill(s, rect_make(x, y, bw("Dark"), 28), "Dark", t->dark, SA_MODE, 1);
        pill(s, rect_make(x + bw("Dark") + 6, y, bw("Light"), 28), "Light", !t->dark, SA_MODE, 0);
        pill(s, rect_make(x + cw - bw("Start over"), y, bw("Start over"), 28), "Start over", false, SA_DEFAULT, 0);
        y += 42;
        for (u32 i = 0; i < 4; i++) {
            bool on = s->sel == i;
            rect_t r = rect_make(x, y, cw, 34);
            gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, on ? tk_soft(g_theme->window_body) : g_theme->card);
            gfx_rect_rounded(r.x + 8, r.y + 6, 22, 22, 6, *slot(s, i));
            gfx_rect_rounded_outline(r.x + 8, r.y + 6, 22, 22, 6, g_theme->hairline);
            gfx_str_role(r.x + 40, r.y + (34 - slh(1)) / 2, SLOT_NAME[i], g_theme->ink, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
            char hx[7]; theme_color_hex(*slot(s, i), hx);
            gfx_str_role(r.x + r.w - 12 - gfx_str_role_width(hx, FONT_ROLE_MONO, 0, FONT_W_REGULAR), r.y + (34 - slh(0)) / 2, hx, g_theme->tx3, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
            sh(s, r, SA_SEL, (i32)i);
            y += 38;
        }
        y += 6;
        label(x, y, "PICK A COLOUR FOR " );
        gfx_str_role(x + gfx_str_role_width("PICK A COLOUR FOR ", FONT_ROLE_UI, 0, FONT_W_BOLD), y, SLOT_NAME[s->sel], g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
        y += slh(0) + 6;
        i32 sw = (cw - 7 * 6) / 8;
        for (u32 i = 0; i < 24; i++) {
            rect_t r = rect_make(x + (i32)(i % 8) * (sw + 6), y + (i32)(i / 8) * (sw + 6), sw, sw);
            gfx_rect_rounded(r.x, r.y, r.w, r.h, 8, PALETTE[i]);
            gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, 8, *slot(s, s->sel) == PALETTE[i] ? g_theme->ink : tk_hair(g_theme->window_body));
            sh(s, r, SA_SWATCH, (i32)i);
        }
        y += 3 * (sw + 6) + 4;
        label(x, y + 9, "HEX");
        field(s, rect_make(x + 36, y, 96, 30), s->hex, s->hex_len, "rrggbb", s->focus == 2, SA_HEX);
        static const char *const CH[6] = { "R-", "R+", "G-", "G+", "B-", "B+" };
        i32 sx = x + 144, sbw = (cw - 144 - 5 * 4) / 6;
        for (u32 i = 0; i < 6; i++) {
            rect_t r = rect_make(sx + (i32)i * (sbw + 4), y, sbw, 30);
            gfx_rect_rounded(r.x, r.y, r.w, r.h, 8, g_theme->card);
            gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, 8, tk_hair(g_theme->card));
            i32 tw = gfx_str_role_width(CH[i], FONT_ROLE_UI, 0, FONT_W_BOLD);
            gfx_str_role(r.x + (r.w - tw) / 2, r.y + (30 - slh(0)) / 2, CH[i], g_theme->ink, FONT_ROLE_UI, 0, FONT_W_BOLD);
            sh(s, r, SA_STEP, (i32)i);
        }
        y += 40;
        contrast_line(x, y, cw, "Text on surface", t->text, t->surface, 45); y += slh(0) + 3;
        contrast_line(x, y, cw, "Text on background", t->text, t->bg, 45); y += slh(0) + 3;
        contrast_line(x, y, cw, "Accent on background", t->primary, t->bg, 30);
    } else {
        label(x, y, "DOCK");
        y += slh(0) + 4;
        static const char *const DP[3] = { "Bottom", "Left", "Right" };
        i32 dx = x;
        for (u32 i = 0; i < 3; i++) { pill(s, rect_make(dx, y, bw(DP[i]), 32), DP[i], t->dock_pos == i, SA_DOCK, (i32)i); dx += bw(DP[i]) + 8; }
        y += 42;
        pill(s, rect_make(x, y, bw(t->dock_autohide ? "Auto-hide on" : "Auto-hide off"), 32), t->dock_autohide ? "Auto-hide on" : "Auto-hide off", t->dock_autohide, SA_AUTOHIDE, 0);
        y += 46;
        char g[48]; ksprintf(g, "GLASS  %u%%", (unsigned)t->glass_pct);
        label(x, y, g);
        y += slh(0) + 6;
        rect_t tr = rect_make(x, y, cw, 20);
        gfx_rect_rounded(tr.x, tr.y + 7, tr.w, 6, 3, g_theme->hover2);
        i32 kx = tr.x + (i32)(t->glass_pct - 40) * (tr.w - 16) / 60;
        gfx_rect_rounded(tr.x, tr.y + 7, kx - tr.x + 8, 6, 3, g_theme->care);
        gfx_circle_fill(kx + 8, tr.y + 10, 9, 0xFFFFFF);
        gfx_circle(kx + 8, tr.y + 10, 9, g_theme->care);
        sh(s, rect_make(tr.x, tr.y - 6, tr.w, 32), SA_GLASS, 0);
        y += 40;
        gfx_str_role(x, y, "Lower is more see-through. Reduce Transparency in Settings still wins.", g_theme->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        y += slh(0) + 16;
        label(x, y, "DESKTOP WIDGETS");
        y += slh(0) + 4;
        static const char *const WN[3] = { "Clock", "Calendar", "System" };
        dx = x;
        for (u32 i = 0; i < 3; i++) { pill(s, rect_make(dx, y, bw(WN[i]), 32), WN[i], (t->widgets >> i) & 1u, SA_WIDGET, (i32)i); dx += bw(WN[i]) + 8; }
    }

    /* right: preview + actions */
    i32 px = cr.x + lw + 24, pw = cr.w - lw - 44;
    i32 ph = cr.h - 18 - 20 - 60;
    if (ph > pw * 3 / 4) ph = pw * 3 / 4;
    draw_preview(t, rect_make(px, cr.y + 18, pw, ph));
    i32 ay = cr.y + 18 + ph + 14;
    i32 ax = px;
    pill(s, rect_make(ax, ay, bw("Apply"), TK_BTN_H), "Apply", true, SA_APPLY, 0); ax += bw("Apply") + 8;
    pill(s, rect_make(ax, ay, bw("Export package"), TK_BTN_H), "Export package", false, SA_EXPORT, 0); ax += bw("Export package") + 8;
    pill(s, rect_make(ax, ay, bw("Export and install"), TK_BTN_H), "Export and install", false, SA_INSTALL, 0); ax += bw("Export and install") + 8;
    pill(s, rect_make(ax, ay, bw("Reset desktop"), TK_BTN_H), "Reset desktop", false, SA_RESET, 0);
    if (s->status[0]) gfx_str_role_fit(px, ay + 44, pw, s->status, g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

static void hex_commit(sstate_t *s) {
    u32 c;
    if (s->hex_len == 6 && theme_color_parse(s->hex, &c)) *slot(s, s->sel) = c;
}

void app_themestudio_key(window_t *w, char c) {
    sstate_t *s = sst(w);
    if (!s) return;
    if (c == 0x1B) { s->focus = 0; return; }
    if (s->focus == 1) {
        if (c == '\b') { if (s->name_len) s->name[--s->name_len] = '\0'; }
        else if (c >= 32 && c < 127 && s->name_len + 1 < sizeof s->name) { s->name[s->name_len++] = c; s->name[s->name_len] = '\0'; }
        kstrcpy(s->cur.name, s->name);
    } else if (s->focus == 2) {
        if (c == '\b') { if (s->hex_len) s->hex[--s->hex_len] = '\0'; }
        else if (c == '#') { }
        else if (((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) && s->hex_len < 6) { s->hex[s->hex_len++] = c; s->hex[s->hex_len] = '\0'; }
        hex_commit(s);
    }
}

static void export_pkg(sstate_t *s, bool install) {
    if (!s->name_len) { kstrcpy(s->status, "Give the theme a name first."); return; }
    static char buf[1024];
    kstrcpy(s->cur.name, s->name);
    kstrncpy(s->cur.author, user_current_name() ? user_current_name() : "", 31);
    u32 n = theme_pkg_make_care(&s->cur, "1.0.0", buf, sizeof buf);
    char id[32], home[64], dl[80], path[128];
    theme_pkg_id(s->name, id, sizeof id);
    if (!id[0]) { kstrcpy(s->status, "Use letters or numbers in the name."); return; }
    app_home_path(home);
    kstrcpy(dl, home); kstrcat(dl, "/Downloads");
    fs_node_t *dir = vfs_resolve_path(dl);
    if (!dir || dir->type != FS_DIR) { dir = vfs_resolve_path(home); kstrcpy(dl, home); }
    if (!dir) { kstrcpy(s->status, "No folder to save into."); return; }
    kstrcpy(path, dl); kstrcat(path, "/"); kstrcat(path, id); kstrcat(path, ".care");
    char fname[48]; kstrcpy(fname, id); kstrcat(fname, ".care");
    fs_node_t *f = vfs_find(dir, fname);
    if (!f) f = vfs_mkfile(dir, fname);
    if (!f || vfs_write(f, buf, n) < 0) { kstrcpy(s->status, "Couldn't save the package."); return; }
    if (install) {
        if (carepkg_is_installed(id)) carepkg_remove(id);
        int rc = carepkg_install(path);
        ksprintf(s->status, rc == 0 ? "Installed %s. It is in CareHub under Themes." : "Saved %s but install failed.", id);
    } else ksprintf(s->status, "Saved %s", path);
    notify_push("Theme Studio", install ? "Theme package installed" : "Theme package saved", g_theme->success);
}

void app_themestudio_click(window_t *w, i32 x, i32 y) {
    sstate_t *s = sst(w);
    if (!s) return;
    for (u32 i = s->nhits; i-- > 0;) {
        const shit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act != SA_NAME && h->act != SA_HEX) s->focus = 0;
        s->status[0] = '\0';
        switch (h->act) {
        case SA_TAB: s->view = (u32)h->arg; break;
        case SA_MODE:
            if ((h->arg != 0) != s->cur.dark) {                 /* switching mode starts from that mode's base colours */
                bool keep_accent = true; u32 acc = s->cur.primary;
                theme_pkg_default(&s->cur, h->arg != 0);
                if (keep_accent) s->cur.primary = acc;
                kstrcpy(s->cur.name, s->name);
                s->cur.glass_pct = settings_get()->glass_alpha_pct; load_hex(s);
            }
            break;
        case SA_DEFAULT: theme_pkg_default(&s->cur, s->cur.dark); kstrcpy(s->cur.name, s->name); load_hex(s); break;
        case SA_SEL: s->sel = (u32)h->arg; load_hex(s); break;
        case SA_SWATCH: *slot(s, s->sel) = PALETTE[h->arg]; load_hex(s); break;
        case SA_HEX: s->focus = 2; break;
        case SA_NAME: s->focus = 1; break;
        case SA_STEP: {
            u32 c = *slot(s, s->sel), sh_ = (u32)(2 - h->arg / 2) * 8u;
            i32 ch = (i32)((c >> sh_) & 0xFF) + ((h->arg & 1) ? 12 : -12);
            if (ch < 0) ch = 0; if (ch > 255) ch = 255;
            *slot(s, s->sel) = (c & ~(0xFFu << sh_)) | ((u32)ch << sh_);
            load_hex(s);
            break;
        }
        case SA_DOCK: s->cur.dock_pos = (u32)h->arg; break;
        case SA_AUTOHIDE: s->cur.dock_autohide = !s->cur.dock_autohide; break;
        case SA_GLASS: {
            i32 rel = x - h->r.x - 8; i32 span = h->r.w - 16;
            if (rel < 0) rel = 0; if (rel > span) rel = span;
            s->cur.glass_pct = 40u + (u32)(rel * 60 / span);
            break;
        }
        case SA_WIDGET: s->cur.widgets ^= 1u << h->arg; break;
        case SA_APPLY:
            kstrcpy(s->cur.name, s->name);
            theme_apply_custom(&s->cur); theme_custom_remember(&s->cur);
            kstrcpy(s->status, "Applied. Reset desktop brings the original look back.");
            break;
        case SA_RESET: theme_custom_reset(); kstrcpy(s->status, "Back to the designed theme."); break;
        case SA_EXPORT: export_pkg(s, false); break;
        case SA_INSTALL: export_pkg(s, true); break;
        default: break;
        }
        return;
    }
    s->focus = 0;
}
