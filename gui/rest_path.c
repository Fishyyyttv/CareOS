/* gui/rest_path.c -- see rest_path.h. Whole numbers only (the kernel has no FPU state here). */
#include "rest_path.h"

#define PERIOD_X 420000u                /* seven minutes across */
#define PERIOD_Y 318000u                /* not a multiple of it, so the path does not repeat soon */

/* A smooth wave, -1024..1024, made of two parabolas: like a sine, without one. */
static i32 wave(u32 ms, u32 period) {
    i32 p = (i32)((u64)(ms % period) * 4096u / period);     /* 0..4095 */
    i32 half = p < 2048 ? p : p - 2048;
    i32 v = half * (2048 - half) / 1024;                      /* 0..1024 */
    return p < 2048 ? v : -v;
}
static i32 along(u32 ms, i32 room, u32 period) {
    if (room <= 0) return 0;
    i32 amp = room * 2 / 5;                                    /* from a tenth to nine tenths of the room */
    return room / 2 + amp * wave(ms, period) / 1024;
}
void rest_place(u32 ms, i32 w, i32 h, i32 bw, i32 bh, bool still, i32 *x, i32 *y) {
    u32 t = still ? ms / 60000u * 6000u : ms;                 /* still: a short step once a minute */
    *x = along(t, w - bw, PERIOD_X);
    *y = along(t, h - bh, PERIOD_Y);
}
u32 rest_fade(u32 ms, bool still) {
    if (still || ms >= REST_FADE_MS) return 255;
    u32 t = ms * 256u / REST_FADE_MS;                         /* 0..255 */
    u32 f = t * t * (768u - 2u * t) / 65536u;                 /* ease in and out */
    return f > 255 ? 255 : f;
}
