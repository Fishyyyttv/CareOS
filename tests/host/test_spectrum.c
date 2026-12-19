#include "pure.h"
#include "spectrum.h"
#include <assert.h>
#include <math.h>
static i16 s[SPECTRUM_N];
static int top(const u8 *b) { int k = 0; for (int i = 1; i < SPECTRUM_BANDS; i++) if (b[i] > b[k]) k = i; return k; }
static void tone(double hz, double amp) { for (int i = 0; i < SPECTRUM_N; i++) s[i] = (i16)(amp * sin(2 * M_PI * hz * i / 48000)); }
int main(void) {
    u8 b[SPECTRUM_BANDS], c[SPECTRUM_BANDS];
    memset(s, 0, sizeof s); spectrum_bands(s, b);
    for (int i = 0; i < SPECTRUM_BANDS; i++) assert(b[i] == 0);
    /* The FFT agrees with the definition. */
    i32 re[SPECTRUM_N], im[SPECTRUM_N];
    for (int i = 0; i < SPECTRUM_N; i++) { re[i] = (i32)(20000 * cos(2 * M_PI * 37 * i / SPECTRUM_N)); im[i] = 0; }
    spectrum_fft(re, im);
    assert(abs(re[37] - 10000) < 40 && abs(re[SPECTRUM_N - 37] - 10000) < 40);
    for (int i = 0; i < SPECTRUM_N; i++) if (i != 37 && i != SPECTRUM_N - 37) assert(abs(re[i]) < 40 && abs(im[i]) < 40);
    /* Higher notes are further right, and a loud one is near the top. */
    int last = -1;
    for (double hz = 200; hz < 16000; hz *= 2) { tone(hz, 30000); spectrum_bands(s, b); int k = top(b); printf("%.0f Hz band %d level %d\n", hz, k, b[k]); assert(k > last && b[k] >= 85); last = k; }
    tone(1000, 30000); spectrum_bands(s, b); tone(1000, 3000); spectrum_bands(s, c);
    int d = b[top(b)] - c[top(c)]; printf("20 dB = %d\n", d); assert(d > 25 && d < 42);
    for (int i = 0; i < SPECTRUM_N; i++) s[i] = i & 1 ? 32767 : -32768;
    spectrum_bands(s, b); for (int i = 0; i < SPECTRUM_BANDS; i++) assert(b[i] <= 100);
    u8 v[SPECTRUM_BANDS] = {0}, hi[SPECTRUM_BANDS], lo[SPECTRUM_BANDS] = {0}; memset(hi, 100, sizeof hi);
    spectrum_smooth(v, hi, 33); assert(v[5] > 60);
    for (int i = 0; i < 10; i++) spectrum_smooth(v, hi, 33); assert(v[5] == 100);
    spectrum_smooth(v, lo, 33); assert(v[5] > 75 && v[5] < 100);
    for (int i = 0; i < 90; i++) spectrum_smooth(v, lo, 33); assert(v[5] == 0);
    puts("spectrum ok"); return 0;
}
