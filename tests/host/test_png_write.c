/* gui/png_write.c read back by CareOS's own PNG reader; "test_png_write DIR" leaves the files for another reader. */
#include "../../gui/png_write.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "../../web/third_party/stb_image.h"
#include <time.h>
static int fails;
int main(int argc, char **argv) {
    static const u32 S[][3] = { { 1, 1, 0 }, { 7, 3, 1 }, { 1920, 1080, 2 }, { 640, 480, 1 }, { 300, 2, 3 }, { 1, 700, 1 }, { 1366, 768, 3 }, { 2, 2, 0 } };
    for (u32 k = 0; k < sizeof S / sizeof *S; k++) {
        u32 w = S[k][0], h = S[k][1], n = 0; u32 *px = malloc((size_t)w * h * 4); srand(k);
        for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++)
            px[y * w + x] = S[k][2] == 0 ? 0xFF102030 : S[k][2] == 1 ? (u32)rand() * 3u : S[k][2] == 2 ? ((x / 9 ^ y / 17) % 5 ? 0xF4EFE6 : (x * 7 + y) % 255 * 0x010101u) : (x * 255 / w) << 16 | (y * 255 / h) << 8 | 90;
        clock_t t = clock(); u8 *p = png_write(px, w, h, &n); double ms = (double)(clock() - t) * 1000 / CLOCKS_PER_SEC;
        int iw = 0, ih = 0, c; u8 *q = p ? stbi_load_from_memory(p, (int)n, &iw, &ih, &c, 3) : 0; bool ok = q && iw == (int)w && ih == (int)h && c == 3;
        for (u32 i = 0; ok && i < w * h; i++) ok = ((u32)q[i * 3] << 16 | (u32)q[i * 3 + 1] << 8 | q[i * 3 + 2]) == (px[i] & 0xFFFFFF);
        if (!ok) { fails++; printf("FAIL %ux%u kind %u\n", w, h, S[k][2]); }
        if (argc > 1) { char f[256]; snprintf(f, sizeof f, "%s/%u.png", argv[1], k); FILE *o = fopen(f, "wb"); fwrite(p, 1, n, o); fclose(o); printf("%ux%u: %u of %u bytes, %.0f ms\n", w, h, n, w * h * 3, ms); }
        free(px); free(p); free(q);
    }
    if (!fails) puts("png_write: ok");
    return fails != 0;
}
