/* gui/hue.c -- hue rotation in YIQ space, Q10 fixed point. */
#include "hue.h"

/* sin(0..90 step 5) * 1024 */
static const i16 SIN90[19] = { 0, 89, 178, 265, 350, 433, 512, 587, 658, 724, 784, 839, 887, 928, 962, 989, 1008, 1020, 1024 };

static i32 sin5(u32 step) {                 /* step = degrees / 5, any value */
    step %= 72;
    if (step <= 18) return SIN90[step];
    if (step <= 36) return SIN90[36 - step];
    if (step <= 54) return -SIN90[step - 36];
    return -SIN90[72 - step];
}

static inline u8 clamp8(i32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u8)v; }

void hue_rotate_px(u32 *px, u32 count, u32 degrees) {
    u32 step = ((degrees % 360) + 2) / 5;
    if (step % 72 == 0) return;
    i32 s = sin5(step), c = sin5(step + 18);          /* cos(a) = sin(a + 90) */
    /* Rotate (I,Q) by the angle, in Q10. Coefficients are RGB<->YIQ in Q10. */
    i32 ci_r = 610, ci_g = -281, ci_b = -330;         /* I = .596 R - .274 G - .322 B */
    i32 cq_r = 216, cq_g = -536, cq_b =  320;         /* Q = .211 R - .523 G + .312 B */
    for (u32 n = 0; n < count; n++) {
        u32 p = px[n];
        i32 r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        i32 y  = (306 * r + 601 * g + 117 * b) >> 10;                  /* .299 .587 .114 */
        i32 i0 = (ci_r * r + ci_g * g + ci_b * b) >> 10;
        i32 q0 = (cq_r * r + cq_g * g + cq_b * b) >> 10;
        i32 i1 = (i0 * c - q0 * s) >> 10;
        i32 q1 = (i0 * s + q0 * c) >> 10;
        i32 r2 = y + ((979 * i1 + 636 * q1) >> 10);                    /* .956 .621 */
        i32 g2 = y - ((279 * i1 + 663 * q1) >> 10);                    /* .272 .647 */
        i32 b2 = y - ((1133 * i1 - 1744 * q1) >> 10);                  /* 1.106 -1.703 */
        px[n] = (p & 0xFF000000u) | ((u32)clamp8(r2) << 16) | ((u32)clamp8(g2) << 8) | clamp8(b2);
    }
}
