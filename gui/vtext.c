/* gui/vtext.c -- see vtext.h. */
#include "vtext.h"
#include "gui.h"
#include "theme.h"
#include "look.h"

#define CUT(n) extern const u8 vf_##n##_start[], vf_##n##_end[]
CUT(ui); CUT(ui_bold); CUT(display); CUT(display_big); CUT(mono); CUT(mono_bold);
extern const unsigned char web_font_mono_start[], web_font_mono_end[], web_font_mono_bold_start[], web_font_mono_bold_end[];      /* IBM Plex Mono */

static bool load(u32 face) {
    static const u8 *const FILE_[VF_COUNT][2] = { { vf_ui_start, vf_ui_end }, { vf_ui_bold_start, vf_ui_bold_end }, { vf_display_start, vf_display_end },
        { vf_display_big_start, vf_display_big_end }, { vf_mono_start, vf_mono_end }, { vf_mono_bold_start, vf_mono_bold_end } };
    static const u8 *s_in[VF_COUNT];
    static bool s_ok[VF_COUNT];
    const u8 *a = FILE_[face][0], *b = FILE_[face][1];
    if (face >= VF_MONO && theme_num(LK_FONT_MONO) == 1) {
        a = face == VF_MONO ? web_font_mono_start : web_font_mono_bold_start;
        b = face == VF_MONO ? web_font_mono_end : web_font_mono_bold_end;
    }
    if (s_in[face] != a) {
        if (s_in[face]) vfont_forget();
        s_in[face] = a; s_ok[face] = vfont_use(face, a, (u32)(b - a));
    }
    return s_ok[face];
}
/* All of them: what one typeface lacks is taken from another. */
bool vtext_ready(u32 face) {
    bool ok = false;
    for (u32 i = 0; i < VF_COUNT; i++) { bool one = load(i); if (i == face) ok = one; }
    return ok;
}
bool vtext_plain(const char *s) { for (; *s; s++) if ((u8)*s >= 0x80) return false; return true; }

static vmetrics_t of(vstyle_t t) { vmetrics_t m; if (!vtext_ready(t.face) || !vfont_metrics(t.face, t.px, &m)) kmemset(&m, 0, sizeof m); return m; }
i32 vtext_line_h(vstyle_t t) { return of(t).line_h; }
i32 vtext_cap_h(vstyle_t t)  { return of(t).cap; }
i32 vtext_width(vstyle_t t, const char *s) { return vtext_ready(t.face) ? vfont_width(t.face, t.px, t.track, s, 0xFFFFFFFFu) : 0; }

static void put(void *u, i32 x, i32 y, const u8 *cov, i32 w, i32 h) { gfx_blend_mask(x, y, cov, w, h, *(const u32 *)u); }
static void put_real(void *u, i32 x, i32 y, const u8 *cov, i32 w, i32 h) { u32 z = gfx_zoom_pause(); gfx_blend_mask(x, y, cov, w, h, *(const u32 *)u); gfx_zoom_resume(z); }
/* Enlarged (gfx_zoom_begin): as wide as it was measured, times that, and drawn at its real size. */
static bool draw_zoomed(vstyle_t t, i32 x, i32 base, const char *s, u32 n, u32 color) {
    i32 px = (i32)(((u64)(u32)t.px * gfx_zoom() + 32768) >> 16), w = 0, h = 0, ox = x, oy = base;
    if (px < VF_MIN || px > VF_MAX) return false;
    gfx_zoom_box(&ox, &oy, &w, &h);
    vfont_draw_wide(t.face, px, t.track, gfx_zoom_x64(x), oy, s, n, gfx_zoom_x64(x + vfont_width(t.face, t.px, t.track, s, n)) - gfx_zoom_x64(x), put_real, &color);
    return true;
}
static void draw(vstyle_t t, i32 x, i32 base, const char *s, u32 n, u32 color) {
    if (gfx_zoom() != 65536u && vtext_ready(t.face) && draw_zoomed(t, x, base, s, n, color)) return;
    if (vtext_ready(t.face)) vfont_draw(t.face, t.px, t.track, x, base, s, n, put, &color);
}
void vtext_base(vstyle_t t, i32 x, i32 base, const char *s, u32 color) { draw(t, x, base, s, 0xFFFFFFFFu, color); }
void vtext_at(vstyle_t t, i32 x, i32 y, const char *s, u32 color) { vtext_base(t, x, y + of(t).ascent, s, color); }
void vtext_room(vstyle_t t, i32 x, i32 y, i32 room, const char *s, u32 color) {
    if (vtext_width(t, s) <= room) { vtext_at(t, x, y, s, color); return; }
    u32 n = vfont_fit(t.face, t.px, t.track, s, room - vtext_width(t, "..."));
    draw(t, x, y + of(t).ascent, s, n, color);
    vtext_at(t, x + vfont_width(t.face, t.px, t.track, s, n), y, "...", color);
}
i32 vtext_wrap(vstyle_t t, i32 x, i32 y, i32 w, const char *s, u32 color, i32 gap) {
    vmetrics_t m = of(t);
    i32 yy = y;
    if (!m.line_h) return 0;
    while (*s) {
        u32 skip, n = vfont_break(t.face, t.px, t.track, s, w, &skip);
        if (color != COL_TRANSPARENT) draw(t, x, yy + m.ascent, s, n, color);
        yy += m.line_h + gap; s += skip;
    }
    return yy - y;
}
