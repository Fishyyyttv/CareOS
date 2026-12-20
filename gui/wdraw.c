/* gui/wdraw.c -- see wdraw.h. */
#include "wdraw.h"
#include "ui.h"
#include "image.h"
#include "perf.h"
#include "wallpics.h"
#include "vtext.h"
#include "font.h"
#include "font_roles.h"

u32 *wallpics_shrink(const image_t *img, i32 w, i32 h);

/* ---- Text --------------------------------------------------------------------------
 * The interface's own sizes are ready-made. Every other size, and letters outside ASCII,
 * are drawn from the outlines (gui/vtext.c). */
enum { FA_ROLE, FA_HEAD, FA_CLOCK, FA_ANY, FA_DIGITS };      /* DIGITS: any size, the height of the digits alone, like CLOCK */
typedef struct { u8 kind, role, slot; i32 px; vstyle_t any; } face_t;

static bool clock_only(const char *s) {
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || *s == ':' || *s == ' ' || *s == 'A' || *s == 'P' || *s == 'M')) return false;
    return true;
}
static vstyle_t any(u32 font, i32 size, bool bold) {
    i32 px = size * (i32)font_roles_scale() / 100;
    if (font == CW_FONT_MONO) return (vstyle_t){ bold ? VF_MONO_BOLD : VF_MONO, size, 0 };
    if (font == CW_FONT_UI && size < 22) return (vstyle_t){ bold ? VF_UI_BOLD : VF_UI, px, 0 };
    if (size < 48) return (vstyle_t){ VF_DISPLAY, px, -20 };
    return (vstyle_t){ VF_DISPLAY_BIG, size, size < 68 ? -20 : -40 };
}
static face_t face(const char *s, u32 font, i32 size, bool bold) {
    static const face_t MONO[] = { { FA_ROLE, FONT_ROLE_MONO, 0, 11, { 0 } }, { FA_ROLE, FONT_ROLE_MONO, 1, 13, { 0 } }, { FA_ROLE, FONT_ROLE_MONO, 3, 16, { 0 } }, { FA_ROLE, FONT_ROLE_MONO, 4, 20, { 0 } } };
    static const face_t UI[] = { { FA_ROLE, FONT_ROLE_UI, 0, 11, { 0 } }, { FA_ROLE, FONT_ROLE_UI, 1, 13, { 0 } }, { FA_ROLE, FONT_ROLE_UI, 2, 15, { 0 } }, { FA_ROLE, FONT_ROLE_UI, 3, 17, { 0 } }, { FA_ROLE, FONT_ROLE_UI, 4, 20, { 0 } } };
    static const face_t BIG[] = { { FA_ROLE, FONT_ROLE_DISPLAY, 0, 17, { 0 } }, { FA_ROLE, FONT_ROLE_DISPLAY, 1, 22, { 0 } }, { FA_HEAD, 0, 24, 24, { 0 } }, { FA_HEAD, 0, 26, 26, { 0 } }, { FA_ROLE, FONT_ROLE_DISPLAY, 2, 28, { 0 } }, { FA_HEAD, 0, 30, 30, { 0 } },
                                  { FA_HEAD, 0, 34, 34, { 0 } }, { FA_HEAD, 0, 36, 36, { 0 } }, { FA_ROLE, FONT_ROLE_DISPLAY, 3, 52, { 0 } }, { FA_ROLE, FONT_ROLE_DISPLAY, 4, 64, { 0 } },
                                  { FA_CLOCK, 0, 0, 72, { 0 } }, { FA_CLOCK, 0, 1, 96, { 0 } }, { FA_CLOCK, 0, 2, 120, { 0 } }, { FA_CLOCK, 0, 3, 144, { 0 } }, { FA_CLOCK, 0, 4, 168, { 0 } } };
    const face_t *t = font == CW_FONT_MONO ? MONO : font == CW_FONT_UI && size < 22 ? UI : BIG;
    bool digits = t == BIG && clock_only(s);
    u32 n = t == BIG ? (digits ? 15u : 10u) : t == MONO ? 4u : 5u, best = 0;
    for (u32 i = 1; i < n; i++) if (kabs(t[i].px - size) <= kabs(t[best].px - size)) best = i;
    face_t f = t[best];
    f.any = any(font, size, bold);
    /* Another typeface chosen in Settings exists in its own sizes only: the nearest. */
    if ((f.px == size && vtext_plain(s)) || (t == UI && font_active_index() && vtext_plain(s)) || !vtext_ready(f.any.face)) return f;
    f.kind = digits && size > 64 ? FA_DIGITS : FA_ANY;
    return f;
}
static i32 text_h(face_t f) {
    return f.kind == FA_ANY ? vtext_line_h(f.any) : f.kind == FA_DIGITS ? vtext_cap_h(f.any) : f.kind == FA_CLOCK ? gfx_clock_cap_h(f.slot) :
           f.kind == FA_HEAD ? gfx_head_line_h(f.slot) : gfx_role_line_h((font_role_t)f.role, f.slot);
}
static i32 text_w(face_t f, const char *s, bool bold) {
    return f.kind >= FA_ANY ? vtext_width(f.any, s) : f.kind == FA_CLOCK ? gfx_str_clock_width(s, f.slot) : f.kind == FA_HEAD ? gfx_str_head_width(s, f.slot)
                              : gfx_str_role_width(s, (font_role_t)f.role, f.slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}
static void text_at(face_t f, i32 x, i32 y, i32 room, const char *s, u32 c, bool bold) {
    if (f.kind == FA_ANY) vtext_room(f.any, x, y, room, s, c);
    else if (f.kind == FA_DIGITS) vtext_base(f.any, x, y + vtext_cap_h(f.any), s, c);
    else if (f.kind == FA_CLOCK) gfx_str_clock(x, y - gfx_clock_cap_top(f.slot), s, c, f.slot);
    else if (f.kind == FA_HEAD) gfx_str_head(x, y, s, c, f.slot);
    else gfx_str_role_fit(x, y, room, s, c, (font_role_t)f.role, f.slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}
/* The height of s wrapped at w, drawn too unless c is COL_TRANSPARENT; 0: kept on one line. */
static i32 text_wrap(face_t f, i32 x, i32 y, i32 w, const char *s, u32 c, bool bold) {
    if (f.kind == FA_CLOCK || f.kind == FA_DIGITS) return 0;
    if (f.kind == FA_ROLE) return gfx_str_role_wrap(x, y, w, s, c, (font_role_t)f.role, f.slot, bold ? FONT_W_BOLD : FONT_W_REGULAR, 2);
    return vtext_ready(f.any.face) ? vtext_wrap(f.any, x, y, w, s, c, 2) : 0;
}
void wdraw_measure(void *u, const char *s, u32 font, i32 size, bool bold, i32 wrap_w, i32 *w, i32 *h) {
    (void)u;
    face_t f = face(s, font, size, bold);
    *w = text_w(f, s, bold); *h = text_h(f);
    if (wrap_w > 0 && *w > wrap_w) {
        i32 all = text_wrap(f, 0, 0, wrap_w, s, COL_TRANSPARENT, bold);
        if (all) { *w = wrap_w; *h = all; }
    }
}

/* ---- Icons and pictures -------------------------------------------------------------- */
static const char *const ICON[UI_GLYPH_COUNT] = {
    [UI_GLYPH_WIFI] = "wifi", [UI_GLYPH_WIRED] = "wired", [UI_GLYPH_BLUETOOTH] = "bluetooth", [UI_GLYPH_SOUND] = "sound", [UI_GLYPH_MUTE] = "mute",
    [UI_GLYPH_BATTERY] = "battery", [UI_GLYPH_SEARCH] = "search", [UI_GLYPH_BELL] = "bell", [UI_GLYPH_MOON] = "moon", [UI_GLYPH_SUN] = "sun",
    [UI_GLYPH_LOCK] = "lock", [UI_GLYPH_POWER] = "power", [UI_GLYPH_RESTART] = "restart", [UI_GLYPH_USER] = "user", [UI_GLYPH_CLOCK] = "clock",
    [UI_GLYPH_PLUS] = "plus", [UI_GLYPH_SLIDERS] = "sliders", [UI_GLYPH_GRID] = "grid", [UI_GLYPH_CHEVRON_L] = "chevron_l", [UI_GLYPH_CHEVRON_R] = "chevron_r",
    [UI_GLYPH_CHEVRON_D] = "chevron_d", [UI_GLYPH_CLOSE] = "close", [UI_GLYPH_CHECK] = "check", [UI_GLYPH_ARROW_R] = "arrow_r", [UI_GLYPH_EYE] = "eye",
    [UI_GLYPH_CAMERA] = "camera", [UI_GLYPH_HOME] = "home", [UI_GLYPH_FOLDER] = "folder", [UI_GLYPH_TRASH] = "trash", [UI_GLYPH_HEART] = "heart",
    [UI_GLYPH_MINUS] = "minus", [UI_GLYPH_ARRANGE] = "arrange", [UI_GLYPH_FULL] = "full", [UI_GLYPH_HALF_L] = "half_l", [UI_GLYPH_HALF_R] = "half_r",
    [UI_GLYPH_CENTER] = "center", [UI_GLYPH_TILE] = "tile", [UI_GLYPH_LIST] = "list", [UI_GLYPH_FILE] = "file", [UI_GLYPH_DOC] = "doc", [UI_GLYPH_CODE] = "code",
    [UI_GLYPH_IMAGE] = "image", [UI_GLYPH_STAR] = "star", [UI_GLYPH_DOWNLOAD] = "download", [UI_GLYPH_PLAY] = "play", [UI_GLYPH_FOCUS] = "focus",
    [UI_GLYPH_UNDO] = "undo", [UI_GLYPH_MORE] = "more", [UI_GLYPH_LOGOUT] = "logout", [UI_GLYPH_LAYERS] = "layers", [UI_GLYPH_INFO] = "info",
    [UI_GLYPH_WARN] = "warn", [UI_GLYPH_MOTION] = "motion", [UI_GLYPH_PALETTE] = "palette", [UI_GLYPH_PIP] = "pip", [UI_GLYPH_KBD] = "kbd", [UI_GLYPH_DISK] = "disk",
    [UI_GLYPH_CPU] = "cpu", [UI_GLYPH_BOX] = "box", [UI_GLYPH_TERM] = "term", [UI_GLYPH_GLOBE] = "globe", [UI_GLYPH_PAUSE] = "pause", [UI_GLYPH_SPARK] = "spark",
    [UI_GLYPH_CHEVRON_U] = "chevron_u", [UI_GLYPH_PULSE] = "pulse", [UI_GLYPH_NIGHT] = "night", [UI_GLYPH_OVERVIEW] = "overview", [UI_GLYPH_CALENDAR] = "calendar",
    [UI_GLYPH_CALC] = "calc", [UI_GLYPH_TIMER] = "timer", [UI_GLYPH_STOPWATCH] = "stopwatch", [UI_GLYPH_ALARM] = "alarm", [UI_GLYPH_UPDATE] = "update",
    [UI_GLYPH_DISPLAY] = "display", [UI_GLYPH_PIN] = "pin", [UI_GLYPH_COPY] = "copy", [UI_GLYPH_SAVE] = "save", [UI_GLYPH_ZOOM] = "zoom", [UI_GLYPH_SHOT] = "shot",
    [UI_GLYPH_BOLT] = "bolt", [UI_GLYPH_EDIT] = "edit", [UI_GLYPH_SYNC] = "sync", [UI_GLYPH_SHIELD] = "shield", [UI_GLYPH_FLAG] = "flag", [UI_GLYPH_DOTS] = "dots",
};
static int icon_of(const char *name) { for (int i = 0; i < UI_GLYPH_COUNT; i++) if (ICON[i] && !kstrcmp(ICON[i], name)) return i; return -1; }
bool wdraw_icon_known(const char *name) { return icon_of(name) >= 0; }

void wdraw_drop(wimg_t *img) { for (u32 i = 0; i < WIMG_MAX; i++) if (img[i].px) kfree(img[i].px); kmemset(img, 0, WIMG_MAX * sizeof *img); }

static const u32 *picture(wdraw_t *d, const char *path, i32 w, i32 h) {
    static u32 turn;
    wimg_t *at = &d->img[0];
    for (u32 i = 0; i < WIMG_MAX; i++) {
        wimg_t *p = &d->img[i];
        if (p->w == w && p->h == h && !kstrcmp(p->path, path)) { p->used = ++turn; return p->px; }
        if (p->used < at->used) at = p;
    }
    if (at->px) kfree(at->px);
    kmemset(at, 0, sizeof *at);
    kstrncpy(at->path, path, CW_STR - 1);
    at->w = w; at->h = h; at->used = ++turn;
    u64 t0 = perf_now_us();
    image_t *img = wallpics_is_image(path) ? image_load(path) : NULL;
    if (img && img->pixels && img->width && img->height) at->px = wallpics_shrink(img, w, h);
    if (img) image_free(img);
    at->bad = !at->px;
    d->load_us += (u32)(perf_now_us() - t0);
    return at->px;
}

/* ---- Rings: angle and distance of every pixel of a circle, worked out once per size ---- */
typedef struct { i32 d; u32 used; struct { u16 ang, dist; } *at; } polar_t;
static const polar_t *polar(i32 d) {
    static polar_t s_map[3]; static u32 turn;
    polar_t *m = &s_map[0];
    for (u32 i = 0; i < 3; i++) { if (s_map[i].d == d && s_map[i].at) { s_map[i].used = ++turn; return &s_map[i]; } if (s_map[i].used < m->used) m = &s_map[i]; }
    if (m->at) kfree(m->at);
    m->d = d; m->used = ++turn;
    m->at = kmalloc((size_t)(u32)d * (u32)d * sizeof *m->at);
    if (!m->at) return NULL;
    for (i32 y = 0; y < d; y++) for (i32 x = 0; x < d; x++) {
        u32 a, r; cw_polar(2 * x + 1 - d, 2 * y + 1 - d, &a, &r);                /* in half pixels, so the middle is exact */
        m->at[y * d + x].ang = (u16)a; m->at[y * d + x].dist = (u16)(r / 2);
    }
    return m;
}
static u32 cover(i32 v) { return v <= 0 ? 0 : v >= 16 ? 16 : (u32)v; }

/* ---- One element, then what is inside it ------------------------------------------------ */
static gfx_buffer_t *s_to;
static rect_t s_box;                    /* what is being drawn anew */

static void dot(i32 x, i32 y, u32 c, u32 cov16) {
    if (!cov16 || x < s_box.x || y < s_box.y || x >= s_box.x + s_box.w || y >= s_box.y + s_box.h) return;
    u32 *p = s_to->pixels + (u32)(y - s_to->oy) * s_to->w + (u32)(x - s_to->ox);
    *p = cov16 >= 16 ? c : ui_mix(*p, c, (u8)(cov16 * 16 - 1));
}
static void ring_progress(const cw_item_t *t, u32 on, u32 off) {
    i32 d = t->w < t->h ? t->w : t->h, thick = d / 20 < 3 ? 3 : d / 20;
    const polar_t *m = d > 8 && d <= 1024 ? polar(d) : NULL;
    if (!m) return;
    u32 upto = (u32)((u64)(u32)t->num * 4096u / (u32)t->max);
    i32 ox = t->x + (t->w - d) / 2, oy = t->y + (t->h - d) / 2, out = d * 8, in = out - thick * 16;
    for (i32 y = 0; y < d; y++) for (i32 x = 0; x < d; x++) {
        i32 r = m->at[y * d + x].dist;
        if (r > out + 8 || r < in - 8) continue;
        u32 c = cover(out - r + 8), b = cover(r - in + 8);
        dot(ox + x, oy + y, m->at[y * d + x].ang < upto ? on : off, c < b ? c : b);
    }
}
static void ring_bars(const cw_item_t *t, const u8 *v, u32 on) {
    i32 d = t->w < t->h ? t->w : t->h, n = t->num;
    const polar_t *m = d > 16 && d <= 1024 && n > 0 ? polar(d) : NULL;
    if (!m) return;
    i32 ox = t->x + (t->w - d) / 2, oy = t->y + (t->h - d) / 2, in = d * 6, room = d * 8 - in;      /* from 3/4 of the radius outwards */
    for (i32 y = 0; y < d; y++) for (i32 x = 0; x < d; x++) {
        i32 r = m->at[y * d + x].dist, a = m->at[y * d + x].ang;
        if (r < in - 8 || r > d * 8 + 8) continue;
        i32 k = a * n / 4096, mid = (2 * k + 1) * 4096 / (2 * n), off = a - mid;
        i32 len = 24 + (room - 24) * (v[k] - 1) / 100;
        u32 c = cover(in + len - r + 8), b = cover(r - in + 8);
        /* Across the bar: the angle times the distance is how far it is from the bar's middle. */
        i32 half = 4096 * 3 / (10 * n);
        u32 e = cover((half - kabs(off)) * r / 652 + 8);                        /* 4096 / 2 pi = 652 */
        if (c > b) c = b;
        dot(ox + x, oy + y, on, c < e ? c : e);
    }
}

static void item(wdraw_t *d, u32 me);
static void inside(wdraw_t *d, u32 me) {
    const cw_item_t *t = &d->s->it[me];
    const char *text = d->s->pool + t->text, *src = d->s->pool + t->src;
    bool has_ink = t->color != CW_NONE;
    u32 ink = has_ink ? t->color : g_theme->ink, back = t->back, on = has_ink ? t->color : g_theme->ac, off = t->track != CW_NONE ? t->track : g_theme->track;
    i32 x = t->x, y = t->y, w = t->w, h = t->h, r = t->radius * 2 > (w < h ? w : h) ? (w < h ? w : h) / 2 : t->radius;

    if (t->kind == CK_BUTTON && back == CW_NONE) back = g_theme->card;
    if (t->kind == CK_INPUT && back == CW_NONE) back = g_theme->field;
    if (t->kind == CK_RECT && back == CW_NONE) back = t->color;
    if (back != CW_NONE && (int)me == d->hover && t->kind != CK_SLIDER) back = ui_mix(back, g_theme->ink, 24);
    if (back != CW_NONE) { if (r > 0) gfx_rect_rounded(x, y, w, h, r, back); else gfx_rect(x, y, w, h, back); }

    switch (t->kind) {
    case CK_TEXT: {
        face_t f = face(text, t->font, t->size, t->bold);
        i32 tw = text_w(f, text, t->bold), at = x, ic = src[0] ? t->size * 5 / 4 : 0;
        if (t->wrap && tw > w && text_wrap(f, x, y, w, text, ink, t->bold)) break;
        i32 all = tw + (ic ? ic + (tw ? 6 : 0) : 0);
        if (all < w) at += t->align == CW_CENTER ? (w - all) / 2 : t->align == CW_END ? w - all : 0;
        if (ic && icon_of(src) >= 0) ui_glyph((ui_glyph_t)icon_of(src), at, y + (h - ic) / 2, ic, ink);
        if (ic) at += ic + 6;
        if (text[0]) text_at(f, at, y + (h - text_h(f)) / 2, x + w - at, text, ink, t->bold);
        break; }
    case CK_BUTTON: {
        face_t f = face(text, t->font, t->size, t->bold);
        i32 tw = text[0] ? text_w(f, text, t->bold) : 0, ic = src[0] ? t->size * 5 / 4 : 0, all = tw + ic + (tw && ic ? 6 : 0);
        i32 at = x + (w > all ? (w - all) / 2 : 0);
        if (ic && icon_of(src) >= 0) ui_glyph((ui_glyph_t)icon_of(src), at, y + (h - ic) / 2, ic, ink);
        if (tw) text_at(f, at + (ic ? ic + 6 : 0), y + (h - text_h(f)) / 2, x + w - at, text, ink, t->bold);
        break; }
    case CK_INPUT: {
        bool me_on = (int)me == d->focus;
        const char *s = me_on && d->typed[0] ? d->typed : text;
        face_t f = face(s, t->font, t->size, false);
        i32 ty = y + (h - text_h(f)) / 2, room = w - 20, tw = text_w(f, s, false);
        if (me_on && d->typed[0]) while (tw > room && *s) { s++; tw = text_w(f, s, false); }       /* the end is what is being written */
        if (s[0]) text_at(f, x + 10, ty, room, s, me_on && d->typed[0] ? ink : g_theme->dim, false);
        if (me_on) gfx_rect(x + 10 + (d->typed[0] ? tw + 1 : 0), ty, 1, text_h(f), ink);
        gfx_rect_rounded_outline(x, y, w, h, r, me_on ? g_theme->ac : t->border != CW_NONE ? t->border : g_theme->line);
        break; }
    case CK_IMAGE:
        if (src[0] == '@') {
            i32 sz = w < h ? w : h;
            if (icon_of(src + 1) >= 0) ui_glyph((ui_glyph_t)icon_of(src + 1), x + (w - sz) / 2, y + (h - sz) / 2, sz > 96 ? 96 : sz, ink);
        } else if (src[0] && w > 0 && h > 0) {
            const u32 *px = picture(d, src, w, h);
            if (px) gfx_blit_argb_rounded(x, y, px, w, h, r);
        }
        break;
    case CK_PROGRESS:
        if (t->ring) { ring_progress(t, on, off); break; }
        gfx_rect_rounded(x, y, w, h, t->radius ? r : h / 2, off);
        { i32 fw = (i32)((i64)w * t->num / t->max); if (fw > 0) gfx_rect_rounded(x, y, fw < h ? (h < w ? h : w) : fw, h, t->radius ? r : h / 2, on); }
        break;
    case CK_SLIDER: {
        i32 kx = x + 8 + (i32)((i64)(w - 16) * t->num / t->max), cy = y + h / 2, kn = (int)me == d->hover ? 16 : 12;
        gfx_rect_rounded(x + 8, cy - 2, w - 16, 4, 2, off);
        if (kx > x + 9) gfx_rect_rounded(x + 8, cy - 2, kx - x - 8, 4, 2, on);
        gfx_rect_rounded(kx - kn / 2, cy - kn / 2, kn, kn, kn / 2, on);
        break; }
    case CK_BARS: {
        const u8 *v = (const u8 *)text; i32 n = t->num;
        if (t->ring == 1) { ring_bars(t, v, on); break; }
        for (i32 i = 0; i < n && w > 0; i++) {
            i32 x0 = x + i * w / n, x1 = x + (i + 1) * w / n, gap = (x1 - x0) / 3, bw = x1 - x0 - (gap < 1 && x1 - x0 > 1 ? 1 : gap);
            i32 bh = 2 + (h - 2) * (v[i] - 1) / 100;
            if (bw < 1) bw = 1;
            i32 by = t->align == CW_CENTER ? y + (h - bh) / 2 : y + h - bh, br = t->radius ? t->radius : bw / 2 > 3 ? 3 : bw / 2;
            if (off != g_theme->track && bh < h) gfx_rect_rounded(x0, y, bw, h, br, off);
            gfx_rect_rounded(x0, by, bw, bh, br * 2 > bh ? bh / 2 : br, on);
        }
        break; }
    default: break;
    }
    for (u32 k = me + 1; k < d->s->n && d->s->it[k].parent >= (i16)me; k++) if (d->s->it[k].parent == (i16)me) item(d, k);
    if (t->border != CW_NONE && t->kind != CK_INPUT) gfx_rect_rounded_outline(x, y, w, h, r, t->border);
}

static void item(wdraw_t *d, u32 me) {
    const cw_item_t *t = &d->s->it[me];
    if (t->opacity <= 0 || t->w <= 0 || t->h <= 0) return;
    i32 x0 = t->x > s_box.x ? t->x : s_box.x, y0 = t->y > s_box.y ? t->y : s_box.y;
    i32 x1 = t->x + t->w < s_box.x + s_box.w ? t->x + t->w : s_box.x + s_box.w, y1 = t->y + t->h < s_box.y + s_box.h ? t->y + t->h : s_box.y + s_box.h;
    if (x1 <= x0 || y1 <= y0) return;
    if (t->opacity >= 100) { inside(d, me); return; }
    /* Drawn as usual, then mixed with what was there before. */
    i32 w = x1 - x0, h = y1 - y0;
    u32 *was = (u32 *)kmalloc((size_t)(u32)w * (u32)h * 4u);
    if (!was) { inside(d, me); return; }
    for (i32 y = 0; y < h; y++) kmemcpy(was + (u32)(y * w), s_to->pixels + (u32)(y0 + y - s_to->oy) * s_to->w + (u32)(x0 - s_to->ox), (size_t)(u32)w * 4u);
    inside(d, me);
    for (i32 y = 0; y < h; y++) {
        u32 *p = s_to->pixels + (u32)(y0 + y - s_to->oy) * s_to->w + (u32)(x0 - s_to->ox);
        for (i32 x = 0; x < w; x++) if (p[x] != was[y * w + x]) p[x] = ui_mix(was[y * w + x], p[x], (u8)(t->opacity * 255 / 100));
    }
    kfree(was);
}

bool wdraw_box(wdraw_t *d, rect_t b, u32 *px) {
    i32 sw = d->s->w;
    if (b.x < 0) { b.w += b.x; b.x = 0; }
    if (b.y < 0) { b.h += b.y; b.y = 0; }
    if (b.x + b.w > sw) b.w = sw - b.x;
    if (b.y + b.h > d->s->h) b.h = d->s->h - b.y;
    if (b.w <= 0 || b.h <= 0 || !d->s->n) return true;
    size_t n = (size_t)(u32)b.w * (u32)b.h;
    u32 *two = (u32 *)kmalloc(n * 8u);
    if (!two) return false;
    /* On black and on white: how the two differ says how see-through a pixel is. */
    for (u32 k = 0; k < 2; k++) {
        u32 *p = two + k * n, c = k ? COL_WHITE : COL_BLACK;
        for (size_t i = 0; i < n; i++) p[i] = c;
        gfx_buffer_t t = { p, (u32)b.w, (u32)b.h, (u32)b.w * 4u, b.x, b.y };
        gfx_ctx_t saved;
        gfx_target_begin(&t, &saved);
        s_to = &t; s_box = b;
        item(d, 0);
        gfx_target_end(&saved);
    }
    for (i32 y = 0; y < b.h; y++) cw_unblend(two + (u32)(y * b.w), two + n + (u32)(y * b.w), px + (size_t)(u32)(b.y + y) * (u32)sw + (u32)b.x, (u32)b.w);
    kfree(two);
    return true;
}
