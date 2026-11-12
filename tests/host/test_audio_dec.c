/* apps/audio_dec.c on the host: decode a file to raw 16-bit little-endian PCM,
 * or compare it with a reference decode.
 *   test_audio_dec <file> <reference.s16> <tolerance>     prints "ok" or what differs
 *   test_audio_dec --refuse <file>                         expects a refusal by name */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
#include "../../apps/audio_dec.h"

static u8 *slurp(const char *path, u32 *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { *len = 0; return NULL; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) n = 0;
    fclose(f);
    *len = (u32)n;
    return b;
}

/* --loose: lossy formats are decoded with small differences and a different
 * start (encoder delay): align, then require a small mean difference. */
static int loose(const char *file, const char *refp, int tol) {
    u32 n, rn;
    u8 *d = slurp(file, &n), *ref = slurp(refp, &rn);
    adec_t a; const char *why = "";
    if (!d || !ref || !adec_open(&a, d, n, &why)) { printf("%s: %s\n", file, why); return 1; }
    u32 cap = rn / 2 + 20000, got = 0;
    i16 *pcm = malloc(cap * sizeof(i16));
    for (;;) { u32 g = adec_read(&a, pcm + got, (cap - got) / a.out_ch > 4096 ? 4096 : (cap - got) / a.out_ch); if (!g) break; got += g * a.out_ch; }
    const i16 *r = (const i16 *)ref; u32 rs = rn / 2;
    long best = -1; int best_off = 0;
    for (int off = -3000; off <= 3000; off++) {
        long sum = 0; int cnt = 0;
        for (u32 i = 20000; i < 60000 && i < got; i += 3) {
            long j = (long)i + off * (int)a.out_ch;
            if (j < 0 || (u32)j >= rs) continue;
            sum += labs((long)pcm[i] - r[j]); cnt++;
        }
        if (cnt && (best < 0 || sum / cnt < best)) { best = sum / cnt; best_off = off; }
    }
    long frames_diff = (long)(got / a.out_ch) - (long)(rs / a.out_ch);
    bool ok = best >= 0 && best <= tol && labs(frames_diff) < 6000;
    printf("%s: %s  %u Hz, %u ch, mean difference %ld after aligning by %d frames, length differs by %ld frames\n",
           file, ok ? "ok" : "DIFFERS", a.rate, a.ch, best, best_off, frames_diff);
    adec_close(&a); free(pcm); free(d); free(ref);
    return !ok;
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "--loose")) return loose(argv[2], argv[3], atoi(argv[4]));
    if (argc == 3 && !strcmp(argv[1], "--refuse")) {
        u32 n; u8 *d = slurp(argv[2], &n);
        adec_t a; const char *why = "";
        if (!d) { printf("no file %s\n", argv[2]); return 1; }
        bool ok = adec_open(&a, d, n, &why);
        printf("%s: %s\n", argv[2], ok ? "ACCEPTED (wrong)" : why);
        return ok || !strstr(why, "cannot play");
    }
    if (argc < 4) return 2;
    u32 n, rn;
    u8 *d = slurp(argv[1], &n), *ref = slurp(argv[2], &rn);
    int tol = atoi(argv[3]);
    if (!d || !ref) { printf("%s: missing file\n", argv[1]); return 1; }
    adec_t a; const char *why = "";
    if (!adec_open(&a, d, n, &why)) { printf("%s: refused: %s\n", argv[1], why); return 1; }
    i16 buf[4096 * 2];
    const i16 *r = (const i16 *)ref;
    u64 at = 0, total_ref = rn / 2, bad = 0; int worst = 0;
    for (;;) {
        u32 got = adec_read(&a, buf, 4096 - (at % 7));       /* odd sizes: block edges are crossed mid-read */
        if (!got) break;
        for (u32 i = 0; i < got * a.out_ch; i++, at++) {
            if (at >= total_ref) { bad++; continue; }
            int diff = abs((int)buf[i] - (int)r[at]);
            if (diff > worst) worst = diff;
            if (diff > tol) bad++;
        }
    }
    bool ok = !bad && at == total_ref;
    printf("%s: %s  %u Hz, %u ch, %u bit, %llu samples (reference %llu), worst difference %d\n", argv[1], ok ? "ok" : "DIFFERS",
           a.rate, a.ch, a.bits, (unsigned long long)at, (unsigned long long)total_ref, worst);
    adec_close(&a);
    free(d); free(ref);
    return !ok;
}
