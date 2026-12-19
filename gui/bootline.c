/* gui/bootline.c -- see bootline.h. */
#include "bootline.h"

void bootline_tick(bootline_t *b, u32 ms, const u8 state[BOOT_ROWS], bool quick) {
    for (;;) {
        if (b->ready < b->n && state[b->ready] != BOOT_WAIT) { b->ready++; continue; }
        if (b->ready < b->n || b->n == BOOT_ROWS) break;                       /* it waits for that one */
        u32 from = quick ? 0 : b->n ? b->at[b->n - 1] + BOOT_ROW_MS : BOOT_FIRST_MS;
        if (ms < from) break;
        b->at[b->n++] = ms;
    }
    if (!b->done_at && b->ready == BOOT_ROWS && (quick || ms >= b->at[BOOT_ROWS - 1] + BOOT_ROW_MS)) b->done_at = ms | 1u;
}
bool bootline_over(const bootline_t *b, u32 ms, bool quick) {
    return b->done_at && (quick || (ms >= b->done_at && ms - b->done_at >= BOOT_HOLD_MS));
}
u32 bootline_typed(const bootline_t *b, u32 row, u32 ms, bool quick) {
    if (row >= b->n || ms < b->at[row]) return 0;
    u32 t = ms - b->at[row];
    return quick || t >= BOOT_ROW_MS ? 256 : t * 256 / BOOT_ROW_MS;
}

/* One coordinate of the curve at s: 3(1-s)^2 s a + 3(1-s) s^2 b + s^3, Q16. One
 * division at the end, so it never steps backwards. */
static i32 curve(i64 a, i64 b, i64 s) {
    i64 r = 65536 - s;
    return (i32)((3 * r * r * s * a + 3 * r * s * s * b + 100 * s * s * s) / (100ll << 32));
}
i32 bootline_bezier(i32 x1, i32 y1, i32 x2, i32 y2, i32 t) {
    if (t <= 0) return 0;
    if (t >= 65536) return 65536;
    i32 lo = 0, hi = 65536;
    while (hi - lo > 1) { i32 m = (lo + hi) / 2; if (curve(x1, x2, m) < t) lo = m; else hi = m; }
    return curve(y1, y2, hi);
}

static i64 root(u64 v) {
    u64 r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    for (; bit; bit >>= 2) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; }
    return (i64)r;
}
static u32 over(u32 d, u32 c, u32 a) {                    /* a of 256 */
    u32 rb = ((d & 0xFF00FFu) * (256 - a) + (c & 0xFF00FFu) * a) >> 8 & 0xFF00FFu;       /* not a colour: channel masks */
    return rb | (((d & 0x00FF00u) * (256 - a) + (c & 0x00FF00u) * a) >> 8 & 0x00FF00u);  /* not a colour */
}
void bootline_ring(u32 *dst, i32 w, i32 y, i32 cx, i32 cy, i32 r0, i32 r1, u32 color, u32 alpha) {
    i64 dy = (i64)y * 256 + 128 - cy, out = (i64)r1 + 128, in = (i64)r0 + 128;
    if (dy <= -out || dy >= out) return;
    i64 half = root((u64)(out * out - dy * dy));
    i64 hole = r0 > 128 && dy * dy < ((i64)r0 - 128) * (r0 - 128) ? root((u64)(((i64)r0 - 128) * (r0 - 128) - dy * dy)) : -1;      /* nothing within this of the middle */
    i64 x0 = (cx - half) >> 8, x1 = ((cx + half) >> 8) + 1;
    /* Between these only the inside of the band: no distance to work out. */
    i64 fo = (i64)r1 - 128, fi = in;
    i64 fullo = dy * dy < fo * fo ? root((u64)(fo * fo - dy * dy)) : -1, fulli = r0 <= 0 ? -1 : dy * dy < fi * fi ? root((u64)(fi * fi - dy * dy)) + 1 : -1;
    if (x0 < 0) x0 = 0;
    if (x1 > w) x1 = w;
    for (i64 x = x0; x < x1; x++) {
        i64 dx = x * 256 + 128 - cx, ax = dx < 0 ? -dx : dx;
        if (ax < hole) { x = (cx + hole) >> 8; if (x < x0) x = x0; dx = x * 256 + 128 - cx; ax = dx < 0 ? -dx : dx; if (x >= x1) break; if (ax < hole) continue; }
        u32 a = alpha;
        if (!(ax <= fullo && ax >= fulli)) {
            i64 d = root((u64)(dx * dx + dy * dy)), c = out - d, k = r0 > 0 ? d - (r0 - 128) : 256;
            if (k < c) c = k;
            if (c <= 0) continue;
            if (c < 256) a = (u32)((i64)alpha * c >> 8);
        }
        dst[x] = over(dst[x], color, a);
    }
}

/* Bhaskara's 16x(1-x) / (5 - 4x(1-x)) over half a turn: within 0.2 percent. */
i32 bootline_sin(i32 turn) {
    turn &= 65535;
    i32 sign = 1;
    if (turn >= 32768) { turn -= 32768; sign = -1; }
    i64 q = (i64)turn * (32768 - turn);                   /* x(1-x), Q30 */
    return sign * (i32)((16 * q << 16) / ((5ll << 30) - 4 * q));
}

void bootline_arc(u32 *dst, i32 w, i32 y, i32 cx, i32 cy, i32 r0, i32 r1, u32 color, u32 alpha, i32 turn) {
    if (turn <= 0) return;
    if (turn >= 65536) { bootline_ring(dst, w, y, cx, cy, r0, r1, color, alpha); return; }
    i64 ex = bootline_sin(turn), ey = -(i64)bootline_sin(turn + 16384), dy = (i64)y * 256 + 128 - cy;
    /* Runs of pixels on the right side of the end, each drawn as a piece of the ring. */
    i32 x0 = (i32)((cx - r1) >> 8) - 1, x1 = (i32)((cx + r1) >> 8) + 2;
    if (x0 < 0) x0 = 0;
    if (x1 > w) x1 = w;
    for (i32 x = x0, from = -1; x <= x1; x++) {
        i64 dx = (i64)x * 256 + 128 - cx;
        bool before = dx * ey - dy * ex >= 0, right = dx >= 0;
        bool in = x < x1 && (turn <= 32768 ? before && right : before || right);
        if (in && from < 0) from = x;
        if (!in && from >= 0) { bootline_ring(dst + from, x - from, y, cx - from * 256, cy, r0, r1, color, alpha); from = -1; }
    }
}

void bootline_mix(u32 *dst, const u32 *a, const u32 *b, u32 n, u32 t) {
    const u64 M = 0x00FF00FF00FF00FFull;                  /* not a colour: two pixels' channels */
    u64 s = 256 - t, k = t;
    u32 i = 0;
    for (; i + 2 <= n; i += 2) {
        u64 p, q;
        __builtin_memcpy(&p, a + i, 8); __builtin_memcpy(&q, b + i, 8);
        u64 v = (((p & M) * s + (q & M) * k) >> 8 & M) | (((p >> 8 & M) * s + (q >> 8 & M) * k) & ~M);
        __builtin_memcpy(dst + i, &v, 8);
    }
    for (; i < n; i++) dst[i] = over(a[i], b[i], t);
}
