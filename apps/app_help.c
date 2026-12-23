/* CareOS -- apps/app_help.c -- Help (CareOS Next)
 *
 * What the keys do and how windows behave, in groups: an action on the left,
 * its key on the right. The list matches the shortcuts the shell really
 * handles (gui/gui.c) and the Keyboard page in Settings. Scroll with the wheel
 * or j / k / Space. */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "shellprefs.h"
#include "canvas.h"

typedef struct { const char *what; const char *key; } hrow_t;
typedef struct { const char *title; const hrow_t *rows; u32 n; } hsec_t;

static const hrow_t R_MOVE[] = {
    { "Open Home and search", "Super" },
    { "Open Home inside a virtual machine", "Ctrl Space" },
    { "Switch to Flow 1 to 6", "Ctrl 1..6" },
    { "Previous or next Flow", "Ctrl Left / Right" },
    { "Take the window to the next Flow", "Ctrl Shift Left / Right" },
    { "Next window in this Flow", "Alt Tab" },
    { "Lock", "Super L" },
};
static const hrow_t R_WIN[] = {
    { "Snap left or right", "Super Left / Right" },
    { "Fill the screen", "Super Up" },
    { "Tile every window", "Super T" },
    { "Minimize", "Super Down" },
    { "Close window", "Super W" },
    { "Fill, or come back from it", "Double-click the bar" },
    { "Snap by dragging", "Drag to an edge" },
    { "Fill, halves, center, tile", "Middle capsule button" },
};
static const hrow_t R_SPACE[] = {                     /* instead of R_WIN on the spatial desktop */
    { "Zoom at the pointer", "Scroll on the canvas" },
    { "Zoom, also over a window", "Super Scroll" },
    { "Move around", "Middle-drag, or Super drag" },
    { "Go to the window beside this one", "Super Arrows" },
    { "Go to this window, at 100 %", "Super Enter" },
    { "Go to a window", "Double-click the bar" },
    { "See every window", "Super O" },
    { "Back to 100 %", "Super 0" },
    { "Snap, fill or minimize", "Super Shift Arrows" },
    { "Tile every window", "Super T" },
    { "Close window", "Super W" },
};
static const hrow_t R_APPS[] = {
    { "Copy, cut, paste", "Ctrl C / X / V" },
    { "Clipboard history", "Ctrl Shift V" },
    { "Save (Notes saves on its own)", "Ctrl S" },
    { "Filter the folder in Files", "Ctrl F" },
    { "Another window of Files, Notes, Terminal, Photos...", "Shift-click its Shelf icon" },
    { "Another window, pin or unpin an app", "Right-click its Shelf icon" },
    { "Put back what you just deleted in Files", "Undo on the toast" },
    { "Clear the Terminal", "Ctrl L" },
    { "Complete a command or path", "Tab" },
    { "Every Terminal command", "Type help" },
};
static const hrow_t R_FLOW[] = {
    { "Each Flow is a desktop of its own and stays as you left it", "" },
    { "Apps open in the Flow you are in", "" },
    { "Send a window to another Flow", "Right-click its title bar" },
    { "Notifications from another Flow wait in Later", "" },
    { "Windows come back in their Flows after you sign in", "" },
    { "Add, rename or remove Flows, up to six", "Click the Flow's name" },
    { "Set their accent and Focus", "Settings, Flows" },
};
static const hsec_t SECS[] = {
    { "Getting around", R_MOVE, sizeof R_MOVE / sizeof R_MOVE[0] },
    { "Windows", R_WIN, sizeof R_WIN / sizeof R_WIN[0] },
    { "In apps", R_APPS, sizeof R_APPS / sizeof R_APPS[0] },
    { "Flows", R_FLOW, sizeof R_FLOW / sizeof R_FLOW[0] },
};
#define NSEC ((u32)(sizeof SECS / sizeof SECS[0]))
#define ROW_H 38
static hsec_t section(u32 i) {
    if (i == 1 && canvas_on()) return (hsec_t){ "Windows", R_SPACE, sizeof R_SPACE / sizeof R_SPACE[0] };
    return SECS[i];
}

static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

static i32 content_h(void) {
    i32 h = 22 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 4 + lh(1) + 18;
    for (u32 i = 0; i < NSEC; i++) h += lh(0) + 8 + (i32)section(i).n * ROW_H + 18;
    return h;
}

void app_help_init(window_t *w){ w->scroll = 0; }

void app_help_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    u32 body = g_theme->window_body;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, body);
    i32 pad = cr.w >= 560 ? 26 : 16, x = cr.x + pad, cw = cr.w - 2 * pad;
    if (cw < 200) return;

    i32 max = content_h() - cr.h;
    if (max < 0) max = 0;
    i32 off = (i32)w->scroll * 14;
    if (off > max) { off = max; w->scroll = (u32)((max + 13) / 14); }
    i32 y = cr.y + 22 - off;

    gfx_set_clip(cr.x, cr.y, cr.w, cr.h);
    gfx_str_role(x, y, "Help", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    y += gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 4;
    gfx_str_role_fit(x, y, cw, "Keys and habits that work everywhere in CareOS.", g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += lh(1) + 18;

    for (u32 si = 0; si < NSEC; si++) {
        const hsec_t sec = section(si), *s = &sec;
        ui_label(x + 2, y, s->title);
        y += lh(0) + 8;
        ui_group(rect_make(x, y, cw, (i32)s->n * ROW_H), body);
        for (u32 i = 0; i < s->n; i++) {
            i32 ry = y + (i32)i * ROW_H;
            if (i) gfx_hline(x + 1, ry, cw - 2, tk_hair(body));
            /* The letters the user can change come from their map. */
            const char *key = s->rows[i].key; char kb[16];
            if (!kstrcmp(key, "Super L")) { keymap_label(KM_LOCK, kb); key = kb; }
            else if (!kstrcmp(key, "Super T")) { keymap_label(KM_TILE, kb); key = kb; }
            else if (!kstrcmp(key, "Super W")) { keymap_label(KM_CLOSE, kb); key = kb; }
            else if (!kstrcmp(key, "Super O")) { keymap_label(KM_OVERVIEW, kb); key = kb; }
            i32 kw = key[0] ? gfx_str_role_width(key, FONT_ROLE_MONO, 0, FONT_W_REGULAR) + 12 : 0;
            gfx_str_role_fit(x + 14, gfx_role_label_y(ry, ROW_H, FONT_ROLE_UI, 1, FONT_W_REGULAR), cw - 28 - kw - (kw ? 12 : 0), s->rows[i].what, g_theme->ink,
                             FONT_ROLE_UI, 1, FONT_W_REGULAR);
            if (kw) ui_kbd(x + cw - 14 - kw, ry + (ROW_H - 20) / 2, key);
        }
        y += (i32)s->n * ROW_H + 18;
    }
    gfx_clear_clip();
    if (max > 0) {                                     /* a quiet scroll thumb */
        i32 th = cr.h * cr.h / (cr.h + max); if (th < 30) th = 30;
        gfx_rect_rounded_blend(cr.x + cr.w - 7, cr.y + (cr.h - th) * off / max, 3, th, 1, g_theme->ink, 70);
    }
}

void app_help_key(window_t *w, char c){
    if (c == 'j' || c == ' ' || (u8)c == KEY_NAV_DOWN) w->scroll += 3;
    if (c == 'k' || (u8)c == KEY_NAV_UP) w->scroll = w->scroll >= 3 ? w->scroll - 3 : 0;
    if ((u8)c == KEY_NAV_HOME) w->scroll = 0;
}
