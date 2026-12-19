/* kernel/spectrum.h -- 64 bands of what is being played (pure, integers only,
 * host-tested). A 1024 point FFT at 48 kHz, grouped so that every band is the
 * same step in pitch. */
#ifndef CAREOS_SPECTRUM_H
#define CAREOS_SPECTRUM_H
#include "pure.h"

#define SPECTRUM_N     1024
#define SPECTRUM_BANDS 64

void spectrum_fft(i32 *re, i32 *im);                                  /* in place; the result is divided by N */
void spectrum_bands(const i16 *mono, u8 out[SPECTRUM_BANDS]);         /* newest N samples; 0..100, 60 dB of range */
/* Up fast, down slowly, whatever the frame rate. */
void spectrum_smooth(u8 shown[SPECTRUM_BANDS], const u8 now[SPECTRUM_BANDS], u32 dt_ms);
#endif
