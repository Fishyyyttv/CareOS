/* gui/vfont.c -- see vfont.h (SSE2; built with FP_CFLAGS). */
#include "vfont.h"
#ifdef HOST_TEST
#include <stdlib.h>
#define kmalloc malloc
#define kfree free
#else
void *kmalloc(size_t n);
void  kfree(void *p);
#endif

static int  ifloor(double x) { int i = (int)x; return i - (x < (double)i); }
static int  iceil(double x)  { int i = (int)x; return i + (x > (double)i); }
static size_t length(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
#define STBTT_STATIC
#define STBTT_ifloor(x)   ifloor(x)
#define STBTT_iceil(x)    iceil(x)
#define STBTT_sqrt(x)     sse_root(x)
#define STBTT_fabs(x)     ((x) < 0 ? -(x) : (x))
#define STBTT_pow(x, y)   ((void)(y), (x))        /* these four: only for distance fields, which are not used */
#define STBTT_fmod(x, y)  ((void)(y), (x))
#define STBTT_cos(x)      (x)
#define STBTT_acos(x)     (x)
#define STBTT_malloc(n, u) ((void)(u), kmalloc(n))
#define STBTT_free(p, u)   ((void)(u), kfree(p))
#define STBTT_assert(x)   ((void)0)
#define STBTT_strlen(s)   length(s)
#define STBTT_memcpy      __builtin_memcpy
#define STBTT_memset      __builtin_memset
#include <emmintrin.h>
static inline double sse_root(double x) { __m128d v = _mm_set_sd(x); return _mm_cvtsd_f64(_mm_sqrt_sd(v, v)); }
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wcast-qual"
#include "../web/third_party/stb_truetype.h"
#pragma GCC diagnostic pop

typedef struct { bool ok; stbtt_fontinfo info; i32 up, down, gap, cap; } vface_t;        /* in the font's own units */
static vface_t s_face[VF_COUNT];

/* ---- The store: an open hash, emptied as a whole when it is full ------------------------ */
#define SLOTS 4096u
typedef struct { u32 key, cp; u8 *cov; i16 w, h, ox, oy; i32 adv; int gid; u32 from; } slot_t;      /* from: the face that had it */
static slot_t s_slot[SLOTS];
static u32 s_n, s_bytes, s_made;

void vfont_forget(void) {
    for (u32 i = 0; i < SLOTS; i++) if (s_slot[i].cov) kfree(s_slot[i].cov);
    __builtin_memset(s_slot, 0, sizeof s_slot);
    s_n = s_bytes = 0;
}
void vfont_stats(u32 *bytes, u32 *glyphs, u32 *made) { *bytes = s_bytes; *glyphs = s_n; *made = s_made; }

static i32 fit(i32 px) { return px < VF_MIN ? VF_MIN : px > VF_MAX ? VF_MAX : px; }

bool vfont_use(u32 face, const u8 *ttf, u32 len) {
    if (face >= VF_COUNT || !ttf || len < 256) return false;
    int at = stbtt_GetFontOffsetForIndex(ttf, 0);
    vface_t *f = &s_face[face];
    if (at < 0 || !stbtt_InitFont(&f->info, ttf, at)) return false;
    stbtt_GetFontVMetrics(&f->info, &f->up, &f->down, &f->gap);
    f->down = -f->down;
    int x0, y0, x1, y1;
    f->cap = stbtt_GetCodepointBox(&f->info, 'H', &x0, &y0, &x1, &y1) ? y1 : f->up * 7 / 10;
    return f->ok = true;
}

static float scale_of(const vface_t *f, i32 px) { return stbtt_ScaleForMappingEmToPixels(&f->info, (float)px); }
static const vface_t *face_at(u32 face) { return face < VF_COUNT && s_face[face].ok ? &s_face[face] : 0; }

bool vfont_metrics(u32 face, i32 px, vmetrics_t *m) {
    const vface_t *f = face_at(face);
    if (!f) return false;
    float k = scale_of(f, fit(px));
    m->ascent = iceil((float)f->up * k); m->descent = iceil((float)f->down * k);
    m->line_h = m->ascent + m->descent + ifloor((float)f->gap * k + 0.5f);
    m->cap = ifloor((float)f->cap * k + 0.5f);
    return true;
}

/* quarter: how many quarters of a pixel further right it is drawn. */
static const slot_t *glyph_at(u32 face, i32 px, u32 quarter, u32 cp) {
    const vface_t *f = face_at(face);
    if (!f) return 0;
    u32 key = 0x80000000u | face << 16 | quarter << 12 | (u32)px, at = (key * 2654435761u ^ cp * 40503u) % SLOTS;
    for (u32 i = 0; i < SLOTS; i++, at = (at + 1) % SLOTS) {
        if (!s_slot[at].key) break;
        if (s_slot[at].key == key && s_slot[at].cp == cp) return &s_slot[at];
    }
    slot_t g = { .key = key, .cp = cp, .gid = stbtt_FindGlyphIndex(&f->info, (int)cp), .from = face };
    /* Not in this typeface: the interface one may have it (Cyrillic), or the one for code (Greek). */
    bool bold = face != VF_UI && face != VF_MONO;
    const u32 OTHER[2] = { bold ? VF_UI_BOLD : VF_UI, bold ? VF_MONO_BOLD : VF_MONO };
    for (u32 i = 0; i < 2 && !g.gid && cp != 0xFFFD; i++) {
        const vface_t *o = face_at(OTHER[i]);
        int id = o ? stbtt_FindGlyphIndex(&o->info, (int)cp) : 0;
        if (id) { f = o; g.gid = id; g.from = OTHER[i]; }
    }
    float k = scale_of(f, px), shift = (float)quarter * 0.25f;
    int adv, lsb, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(&f->info, g.gid, &adv, &lsb);
    stbtt_GetGlyphBitmapBoxSubpixel(&f->info, g.gid, k, k, shift, 0, &x0, &y0, &x1, &y1);
    g.adv = ifloor((float)adv * k * 64.0f + 0.5f);
    u32 bytes = 0;
    if (x1 > x0 && y1 > y0 && x1 - x0 <= 4 * VF_MAX && y1 - y0 <= 4 * VF_MAX) {
        bytes = (u32)(x1 - x0) * (u32)(y1 - y0);
        if ((g.cov = (u8 *)kmalloc(bytes))) {
            g.w = (i16)(x1 - x0); g.h = (i16)(y1 - y0); g.ox = (i16)x0; g.oy = (i16)y0;
            __builtin_memset(g.cov, 0, bytes);
            stbtt_MakeGlyphBitmapSubpixel(&f->info, g.cov, g.w, g.h, g.w, k, k, shift, 0, g.gid);
        } else bytes = 0;
    }
    s_made++;
    if (s_n >= SLOTS * 3 / 4 || s_bytes + bytes > VF_CACHE_BYTES) {
        vfont_forget();
        at = (key * 2654435761u ^ cp * 40503u) % SLOTS;
    }
    s_slot[at] = g; s_n++; s_bytes += bytes;
    return &s_slot[at];
}

static const slot_t *glyph(u32 face, i32 px, u32 cp) { return glyph_at(face, px, 0, cp); }

bool vfont_glyph(u32 face, i32 px, u32 cp, vglyph_t *g) {
    const slot_t *s = glyph(face, fit(px), cp);
    if (!s) return false;
    *g = (vglyph_t){ s->cov, s->w, s->h, s->ox, s->oy, s->adv };
    return true;
}

u32 vfont_utf8(const char **s, const char *end) {
    const u8 *p = (const u8 *)*s, *e = (const u8 *)end;
    if (p >= e) return 0;
    u32 c = *p++, n = c < 0x80 ? 0 : c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 9;
    if (n == 9) { *s = (const char *)p; return 0xFFFD; }
    if (n) {
        static const u32 LEAST[4] = { 0, 0x80, 0x800, 0x10000 };
        u32 v = c & (0x3Fu >> n), k = 0;
        while (k < n && p + k < e && (p[k] & 0xC0) == 0x80) v = v << 6 | (p[k++] & 0x3Fu);
        if (k < n || v < LEAST[n] || v >= 17u << 16 || (v >= 0xD800 && v < 0xE000)) { *s = (const char *)(p + k); return 0xFFFD; }
        p += n; c = v;
    }
    *s = (const char *)p;
    return c;
}

/* One walk along the line, for measuring, drawing and fitting: the pen moves in 1/64 px.
 * With `fits` it stops before the letter that would end past `room`. */
static i32 walk(u32 face, i32 px, i32 track, i32 x, i32 base, const char *s, u32 n, vfont_put_t put, void *u, i32 room, u32 *fits) {
    const vface_t *f = face_at(face);
    if (fits) *fits = 0;
    if (!f || !s) return 0;
    px = fit(px);
    u32 len = 0; while (len < n && s[len]) len++;
    const char *end = s + len, *from = s;
    float k = scale_of(f, px);
    i32 pen = 0, extra = px * track * 64 / 1000; int last = 0; u32 last_from = face;
    for (u32 cp; (cp = vfont_utf8(&s, end)); ) {
        const slot_t *g = glyph(face, px, cp);
        if (!g) break;
        if (last && last_from == face && g->from == face) pen += ifloor((float)stbtt_GetGlyphKernAdvance(&f->info, last - 1, g->gid) * k * 64.0f + 0.5f);
        if (fits) { if ((pen + g->adv + 32) >> 6 > room) break; *fits = (u32)(s - from); }
        if (put && g->cov) put(u, x + ((pen + 32) >> 6) + g->ox, base + g->oy, g->cov, g->w, g->h);
        pen += g->adv + extra; last = g->gid + 1; last_from = g->from;
    }
    if (last) pen -= extra;
    return pen;
}
i32 vfont_width(u32 face, i32 px, i32 track, const char *s, u32 n) { return (walk(face, px, track, 0, 0, s, n, 0, 0, 0, 0) + 32) >> 6; }
void vfont_draw(u32 face, i32 px, i32 track, i32 x, i32 base, const char *s, u32 n, vfont_put_t put, void *u) { walk(face, px, track, x, base, s, n, put, u, 0, 0); }

void vfont_draw_wide(u32 face, i32 px, i32 track, i32 x, i32 base, const char *s, u32 n, i32 width, vfont_put_t put, void *u) {
    const vface_t *f = face_at(face);
    if (!f || !s) return;
    px = fit(px);
    u32 len = 0, all = 0; while (len < n && s[len]) len++;
    const char *end = s + len;
    for (const char *p = s; vfont_utf8(&p, end); ) all++;
    i32 more = width && all ? width - walk(face, px, track, 0, 0, s, len, 0, 0, 0, 0) : 0, extra = px * track * 64 / 1000, pen = x;
    float k = scale_of(f, px); int last = 0; u32 last_from = face;
    for (u32 cp, i = 0; (cp = vfont_utf8(&s, end)); i++) {
        const slot_t *g = glyph(face, px, cp);
        if (!g) return;
        if (last && last_from == face && g->from == face) pen += ifloor((float)stbtt_GetGlyphKernAdvance(&f->info, last - 1, g->gid) * k * 64.0f + 0.5f);
        i32 at = pen + (i32)((i64)more * (i32)i / (i32)all) + 8, adv = g->adv; last = g->gid + 1; last_from = g->from;
        if (g->cov && (g = glyph_at(face, px, (u32)(at >> 4) & 3u, cp)) && g->cov) put(u, (at >> 6) + g->ox, base + g->oy, g->cov, g->w, g->h);
        pen += adv + extra;
    }
}

static u32 line(const char *s) { u32 n = 0; while (s[n] && s[n] != '\n') n++; return n; }
u32 vfont_fit(u32 face, i32 px, i32 track, const char *s, i32 w) {
    u32 n; walk(face, px, track, 0, 0, s, line(s), 0, 0, w, &n);
    return n;
}
u32 vfont_break(u32 face, i32 px, i32 track, const char *s, i32 w, u32 *skip) {
    u32 all = line(s), n = vfont_fit(face, px, track, s, w);
    if (n == all) { *skip = n + (s[n] == '\n'); return n; }
    if (!n) { const char *p = s; vfont_utf8(&p, s + all); return *skip = (u32)(p - s); }
    for (u32 k = n; k > 0; k--) if (s[k] == ' ') { *skip = k + 1; return k; }
    return *skip = n;
}
