/* CareOS gui/png_write.c -- see png_write.h. Each row is stored as differences
 * to its left or upper neighbour, then packed with LZ77 and deflate's fixed
 * codes: for screens about as small as other programs get it, and quick. */
#include "png_write.h"

#define HASH 32768u
#define FAR  32768u
typedef struct { u8 *b; u32 n; u32 bits; u32 have; } z_t;

static void bits(z_t *z, u32 v, u32 n) {                    /* low bit first */
    z->bits |= v << z->have; z->have += n;
    while (z->have >= 8) { z->b[z->n++] = (u8)z->bits; z->bits >>= 8; z->have -= 8; }
}
static u32 turned(u32 v, u32 n) { u32 r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static u16 s_code[288]; static u8 s_len[288];
static void codes(void) {
    if (s_len[0]) return;
    for (u32 i = 0; i < 288; i++) {
        u32 n = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        u32 c = i < 144 ? 0x30 + i : i < 256 ? 0x190 + i - 144 : i < 280 ? i - 256 : 0xC0 + i - 280;
        s_code[i] = (u16)turned(c, n); s_len[i] = (u8)n;
    }
}
static void sym(z_t *z, u32 s) { bits(z, s_code[s], s_len[s]); }
static void match(z_t *z, u32 len, u32 dist) {
    static const u16 LB[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const u16 DB[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    u32 l = 28; while (LB[l] > len) l--;
    sym(z, 257 + l);
    if (l >= 8 && l < 28) bits(z, len - LB[l], (l - 4) / 4);
    u32 d = 29; while (DB[d] > dist) d--;
    bits(z, turned(d, 5), 5);
    if (d >= 4) bits(z, dist - DB[d], (d - 2) / 2);
}
static u32 key(const u8 *p) { u32 v = (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; return v * 2654435761u >> 17; }

static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 crc(const u8 *p, u32 n) {
    static u32 t[256];
    if (!t[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); t[i] = c; }
    u32 c = ~0u; while (n--) c = c >> 8 ^ t[(c ^ *p++) & 255];
    return ~c;
}
static u32 chunk(u8 *b, const char *type, u32 n) {          /* its data is at b + 8 already */
    put32(b, n); for (u32 i = 0; i < 4; i++) b[4 + i] = (u8)type[i];
    put32(b + 8 + n, crc(b + 4, n + 4));
    return n + 12;
}
u8 *png_write(const u32 *px, u32 w, u32 h, u32 *size) {
    if (!w || !h || w > 16384 || h > 16384) return 0;
    u32 row = w * 3 + 1, raw = row * h;
    u8 *r = (u8 *)kmalloc(raw), *f = (u8 *)kmalloc(raw + raw / 8 + 256); u32 *at = (u32 *)kmalloc(HASH * 4);
    if (!r || !f || !at) { if (r) kfree(r); if (f) kfree(f); if (at) kfree(at); return 0; }
    u32 a = 1, b = 0;
    for (u32 y = 0; y < h; y++) {
        const u32 *p = px + (size_t)y * w; u8 *o = r + (size_t)y * row;
        u32 left = 0, up = 0;                               /* which neighbour is the better guess? */
        for (u32 x = 0; x < w; x++) { left += (p[x] ^ (x ? p[x - 1] : 0)) & 0xFFFFFF ? 1 : 0; up += (p[x] ^ (y ? p[(i32)x - (i32)w] : 0)) & 0xFFFFFF ? 1 : 0; }
        bool above = y && up <= left;
        *o++ = above ? 2 : 1;
        for (u32 x = 0; x < w; x++) {
            u32 v = p[x], q = above ? p[(i32)x - (i32)w] : x ? p[x - 1] : 0;
            *o++ = (u8)((v >> 16) - (q >> 16)); *o++ = (u8)((v >> 8) - (q >> 8)); *o++ = (u8)(v - q);
        }
    }
    for (u32 i = 0; i < raw;) { u32 e = raw - i < 5552 ? raw : i + 5552; for (; i < e; i++) { a += r[i]; b += a; } a %= 65521; b %= 65521; }
    kmemcpy(f, "\x89PNG\r\n\x1a\n", 8); u32 n = 8;
    u8 *d = f + n + 8; put32(d, w); put32(d + 4, h); d[8] = 8; d[9] = 2; d[10] = d[11] = d[12] = 0;
    n += chunk(f + n, "IHDR", 13);
    codes(); kmemset(at, 0, HASH * 4);
    z_t z = { f + n + 8, 0, 0, 0 };
    z.b[z.n++] = 0x78; z.b[z.n++] = 1;
    bits(&z, 3, 3);                                         /* one block, fixed codes */
    for (u32 i = 0; i < raw;) {
        u32 len = 0, from = 0;
        if (i + 4 <= raw) {
            u32 k = key(r + i); from = at[k]; at[k] = i + 1;
            if (from-- && i - from <= FAR) { u32 max = raw - i < 258 ? raw - i : 258; while (len < max && r[from + len] == r[i + len]) len++; }
        }
        if (len < 4) { sym(&z, r[i++]); continue; }
        match(&z, len, i - from);
        for (u32 e = i + len, s = len > 32 ? 8 : 1; ++i < e;) if (!((e - i) % s) && i + 4 <= raw) at[key(r + i)] = i + 1;
    }
    sym(&z, 256);
    if (z.have) bits(&z, 0, 8 - z.have);
    put32(z.b + z.n, b << 16 | a); z.n += 4;
    n += chunk(f + n, "IDAT", z.n); n += chunk(f + n, "IEND", 0);
    kfree(r); kfree(at);
    *size = n;
    return f;
}
