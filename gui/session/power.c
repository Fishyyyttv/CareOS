/* gui/session/power.c -- "Done for now?" (CareOS Next power dialog).
 *
 * Modal over whatever is on screen: that frame blurred and dimmed with the
 * scrim, and a centred dialog (520 wide, 18 radius). In a session it lists the
 * Flows and what each holds, then offers Lock, Log out, Restart and Shut down.
 * From the login screen only Restart and Shut down are offered.
 *
 * Only real choices: Sleep waits for ACPI sleep. Flows survive a lock, not yet
 * a restart (that needs the session file), so the dialog says exactly that
 * instead of promising "your Flows are saved". */
#include "kernel.h"
#include "session/session.h"
#include "glass.h"
#include "tokens.h"

#define PW_W    520
#define PW_PAD  26
#define PW_GAP  18
#define PW_TILE 84
#define PW_ROW  40

enum { T_LOCK, T_LOGOUT, T_RESTART, T_SHUTDOWN, T_COUNT };

typedef struct {
    rect_t card, group, tiles[T_COUNT], cancel;
    u8     kind[T_COUNT];
    u32    ntiles, nflows;
    i32    title_y, sub_y;
} playout_t;

static void playout(playout_t *P, bool from_login) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    kmemset(P, 0, sizeof *P);
    if (from_login) { P->kind[0] = T_RESTART; P->kind[1] = T_SHUTDOWN; P->ntiles = 2; }
    else { P->kind[0] = T_LOCK; P->kind[1] = T_LOGOUT; P->kind[2] = T_RESTART; P->kind[3] = T_SHUTDOWN; P->ntiles = 4; }
    P->nflows = from_login ? 0 : wm_desktop_count();
    i32 title_h = gfx_role_line_h(FONT_ROLE_DISPLAY, 2), sub_h = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 h = PW_PAD + title_h + 4 + 2 * sub_h + PW_GAP
          + (P->nflows ? (i32)P->nflows * PW_ROW + PW_GAP : 0)
          + PW_TILE + PW_GAP + TK_BTN_H + PW_PAD;
    i32 x = (sw - PW_W) / 2, y = (sh - h) / 2;
    P->card = rect_make(x, y, PW_W, h);
    P->title_y = y + PW_PAD;
    P->sub_y = P->title_y + title_h + 4;
    i32 cy = P->sub_y + 2 * sub_h + PW_GAP, inner = PW_W - 2 * PW_PAD;
    if (P->nflows) { P->group = rect_make(x + PW_PAD, cy, inner, (i32)P->nflows * PW_ROW); cy += P->group.h + PW_GAP; }
    i32 tw = (inner - (i32)(P->ntiles - 1) * 8) / (i32)P->ntiles;
    for (u32 i = 0; i < P->ntiles; i++) P->tiles[i] = rect_make(x + PW_PAD + (i32)i * (tw + 8), cy, tw, PW_TILE);
    cy += PW_TILE + PW_GAP;
    i32 cw = gfx_str_role_width("Cancel", FONT_ROLE_UI, 1, FONT_W_BOLD) + 28;
    P->cancel = rect_make(x + PW_W - PW_PAD - cw, cy, cw, TK_BTN_H);
}

/* A power action: --card tile, 13 radius, glyph over label. */
static void tile(rect_t r, ui_glyph_t g, const char *label, bool hover) {
    u32 bg = hover ? g_theme->hover2 : g_theme->card;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, 13, bg);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, 13, tk_hair(bg));
    i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1), top = r.y + (r.h - 20 - 8 - lh) / 2;
    ui_glyph(g, r.x + (r.w - 20) / 2, top, 20, g_theme->ink);
    i32 tw = gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(r.x + (r.w - tw) / 2, top + 20 + 8, label, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

power_choice_t session_power_menu(mouse_t *m, bool from_login) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    u32 n = (u32)sw * (u32)sh;
    u32 *bg = (u32 *)kmalloc((size_t)n * 4u);
    u32 *scratch = ui_reduce_transparency() ? NULL : (u32 *)kmalloc((size_t)glass_scratch_words((u32)sw, (u32)sh) * 4u);
    if (bg && g_target && g_target->pixels) {
        u32 st = g_target->pitch / 4u;
        /* The scrim over the screen blurred 10 px (unblurred with Reduce transparency). */
        if (scratch) glass_blur(g_target->pixels, st, (u32)sw, (u32)sh, 10, bg, scratch);
        else for (i32 y = 0; y < sh; y++) kmemcpy(bg + (u32)y * (u32)sw, g_target->pixels + (u32)y * st, (size_t)sw * 4u);
        for (u32 i = 0; i < n; i++) bg[i] = ui_mix(bg[i], g_theme->scrim, g_theme->scrim_alpha);
    }
    if (scratch) kfree(scratch);

    playout_t P;
    playout(&P, from_login);
    static const ui_glyph_t G[T_COUNT] = { UI_GLYPH_LOCK, UI_GLYPH_LOGOUT, UI_GLYPH_RESTART, UI_GLYPH_POWER };
    static const char *const LBL[T_COUNT] = { "Lock", "Log out", "Restart", "Shut down" };
    power_choice_t result = POWER_CANCEL;
    keyboard_flush();

    while (1) {
        bool done = false;
        while (keyboard_haschar()) if (gui_read_key() == 27) done = true;
        mouse_update(m);
        if (m->left_clicked) {
            if (!rect_contains(P.card, m->x, m->y) || rect_contains(P.cancel, m->x, m->y)) done = true;
            for (u32 i = 0; i < P.ntiles; i++) {
                if (!rect_contains(P.tiles[i], m->x, m->y)) continue;
                switch (P.kind[i]) {
                case T_RESTART:  if (!from_login) wm_session_save(); serial_write("[power] restart\n"); power_reboot(); break;
                case T_SHUTDOWN: if (!from_login) wm_session_save(); serial_write("[power] shut down\n"); power_shutdown(); break;
                case T_LOGOUT:   result = POWER_LOGOUT; done = true; break;
                default:         g_lock_request = true; done = true; break;
                }
            }
        }
        if (done) break;

        if (bg) gfx_blit_argb(0, 0, bg, sw, sh, 0, 0, sw, sh);
        else gfx_rect(0, 0, sw, sh, g_theme->scrim);
        ui_shadow(P.card, TK_R_DIALOG, true);
        gfx_rect_rounded(P.card.x, P.card.y, P.card.w, P.card.h, TK_R_DIALOG, g_theme->pop);
        gfx_rect_rounded_outline(P.card.x, P.card.y, P.card.w, P.card.h, TK_R_DIALOG, tk_hair2(g_theme->pop));

        i32 x = P.card.x + PW_PAD, sub_h = gfx_role_line_h(FONT_ROLE_UI, 1);
        gfx_str_role(x, P.title_y, "Done for now?", g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        if (from_login) {
            gfx_str_role(x, P.sub_y, "Nobody is signed in, so nothing is open.", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        } else {
            gfx_str_role(x, P.sub_y, "Your Flows are saved: the same windows open next time.", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            gfx_str_role(x, P.sub_y + sub_h, "Unsaved text inside an app is not part of that yet.", g_theme->dim,
                         FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }

        if (P.nflows) {
            ui_group(P.group, g_theme->pop);
            for (u32 i = 0; i < P.nflows; i++) {
                i32 ry = P.group.y + (i32)i * PW_ROW;
                if (i) gfx_hline(P.group.x + 1, ry, P.group.w - 2, tk_hair(g_theme->pop));
                ui_dot(P.group.x + 14 + 4, ry + PW_ROW / 2, 4, theme_accent_color(wm_flow_accent(i), g_theme->is_dark));
                char meta[24];
                u32 wc = wm_flow_window_count(i);
                if (wc == 0) kstrcpy(meta, "Empty"); else ksprintf(meta, "%u %s", wc, wc == 1 ? "window" : "windows");
                i32 mw = gfx_str_role_width(meta, FONT_ROLE_UI, 0, FONT_W_REGULAR);
                gfx_str_role_fit(P.group.x + 14 + 9 + 14, ry + (PW_ROW - sub_h) / 2, P.group.w - 51 - mw - 14,
                                 wm_desktop_name(i), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
                gfx_str_role(P.group.x + P.group.w - 14 - mw, ry + (PW_ROW - gfx_role_line_h(FONT_ROLE_UI, 0)) / 2, meta,
                             g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            }
        }
        for (u32 i = 0; i < P.ntiles; i++)
            tile(P.tiles[i], G[P.kind[i]], LBL[P.kind[i]], rect_contains(P.tiles[i], m->x, m->y));
        ui_button(P.cancel, "Cancel", UI_BTN_GHOST, ui_state_for(P.cancel, m, false, false));
        session_frame_end(m);
    }
    if (bg) kfree(bg);
    keyboard_flush();
    return result;
}
