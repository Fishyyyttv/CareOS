/* kernel/spectrum.c -- see spectrum.h. */
#include "spectrum.h"

/* sin(2 pi i / 1024) for the first quarter, Q15, from the rotation below. */
static i32 s_sin[SPECTRUM_N / 4 + 1];
static u16 s_edge[SPECTRUM_BANDS + 1];
static bool s_ready;

/* Bands from 40 Hz to 18 kHz: each starts 450^(1/64) = 1.10016 times higher than the one before. */
static void prepare(void) {
    /* Rotation by 2 pi / 1024, Q30: cos = 0.99998117528, sin = 0.00613588465. */
    i64 c = 1073721611, s = 6588356, x = 1ll << 30, y = 0;
    for (u32 i = 0; i <= SPECTRUM_N / 4; i++) {
        s_sin[i] = (i32)((y + (1 << 14)) >> 15);
        if (s_sin[i] > 32767) s_sin[i] = 32767;
        i64 nx = (x * c - y * s + (1 << 29)) >> 30, ny = (y * c + x * s + (1 << 29)) >> 30;
        x = nx; y = ny;
    }
    u64 hz = 40ull << 16;
    for (u32 i = 0; i <= SPECTRUM_BANDS; i++) {
        u32 bin = (u32)((hz * SPECTRUM_N / 48000 + (1 << 15)) >> 16);
        if (bin < 1) bin = 1;
        if (bin > SPECTRUM_N / 2) bin = SPECTRUM_N / 2;
        s_edge[i] = (u16)bin;
        hz = hz * 72100 >> 16;
    }
    s_ready = true;
}
static i32 sine(u32 i) {                                   /* i of 1024 */
    i &= SPECTRUM_N - 1;
    u32 q = i & (SPECTRUM_N / 2 - 1);
    i32 v = s_sin[q <= SPECTRUM_N / 4 ? q : SPECTRUM_N / 2 - q];
    return i < SPECTRUM_N / 2 ? v : -v;
}

void spectrum_fft(i32 *re, i32 *im) {
    if (!s_ready) prepare();
    for (u32 i = 1, j = 0; i < SPECTRUM_N; i++) {
        u32 b = SPECTRUM_N >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j ^= b;
        if (i < j) { i32 t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (u32 len = 2; len <= SPECTRUM_N; len <<= 1) {
        u32 half = len >> 1, step = SPECTRUM_N / len;
        for (u32 k = 0; k < half; k++) {
            i64 wr = sine(k * step + SPECTRUM_N / 4), wi = -sine(k * step);
            for (u32 i = k; i < SPECTRUM_N; i += len) {
                u32 j = i + half;
                i32 tr = (i32)((wr * re[j] - wi * im[j]) >> 15), ti = (i32)((wr * im[j] + wi * re[j]) >> 15);
                i32 ur = re[i], ui = im[i];
                re[i] = (ur + tr) >> 1; im[i] = (ui + ti) >> 1;
                re[j] = (ur - tr) >> 1; im[j] = (ui - ti) >> 1;
            }
        }
    }
}

/* log2 of v in 1/256. */
static i32 log2q8(u64 v) {
    i32 n = 0;
    for (u64 t = v; t >>= 1;) n++;
    u64 f = n >= 8 ? v >> (n - 8) : v << (8 - n);          /* 256..511: the rest as a straight line */
    return n * 256 + (i32)f - 256;
}

void spectrum_bands(const i16 *mono, u8 out[SPECTRUM_BANDS]) {
    static i32 re[SPECTRUM_N], im[SPECTRUM_N];
    if (!s_ready) prepare();
    for (u32 i = 0; i < SPECTRUM_N; i++) {                 /* Hann window; 4 bits more to work with */
        i32 w = (32768 - sine(i + SPECTRUM_N / 4)) >> 1;
        re[i] = (i32)(((i64)mono[i] * w) >> 11); im[i] = 0;
    }
    spectrum_fft(re, im);
    for (u32 b = 0; b < SPECTRUM_BANDS; b++) {
        u32 lo = s_edge[b], hi = s_edge[b + 1];
        if (hi <= lo) hi = lo + 1;
        u64 top = 0;
        for (u32 k = lo; k < hi && k < SPECTRUM_N / 2; k++) {
            u64 m = (u64)((i64)re[k] * re[k] + (i64)im[k] * im[k]);
            if (m > top) top = m;
        }
        /* A full tone has amplitude 32768 * 16 / 4 = 2^17 here, 2^34 squared; 60 dB below that is 0. */
        i32 v = top ? (log2q8(top) - (34 * 256 - 5103)) * 100 / 5103 : 0;
        out[b] = (u8)(v < 0 ? 0 : v > 100 ? 100 : v);
    }
}

void spectrum_smooth(u8 shown[SPECTRUM_BANDS], const u8 now[SPECTRUM_BANDS], u32 dt_ms) {
    u32 up = dt_ms >= 40 ? 256 : dt_ms * 256 / 40, down = dt_ms / 4 + 1;         /* 250 points a second */
    for (u32 i = 0; i < SPECTRUM_BANDS; i++) {
        i32 d = (i32)now[i] - shown[i];
        if (d > 0) shown[i] = (u8)(shown[i] + ((u32)d * up + 255) / 256);
        else if (d < 0) shown[i] = (u8)((u32)-d <= down ? now[i] : shown[i] - down);
    }
}
