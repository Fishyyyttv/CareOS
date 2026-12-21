/* tests/host/test_lx_mm.c -- Linux process memory regions (kernel/linux/lx_mm.c). */
#include <stdio.h>
#include "linux/lx.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void fresh(lx_mm_t *m) { memset(m, 0, sizeof *m); lx_mm_reset(m); }
static int unmapped; static void count_unmap(void *ctx, u64 va) { (void)ctx; (void)va; unmapped++; }

static void pick_topdown(void) {
    lx_mm_t m; fresh(&m);
    u64 a = lx_mm_pick(&m, 0, 0x5000, false);
    CHECK(a != LX_MAP_FAIL && (a & 0xFFF) == 0);
    CHECK(lx_mm_insert(&m, a, a + 0x5000, LX_PROT_R, 0) == 0);
    u64 b = lx_mm_pick(&m, 0, 0x3000, false);
    CHECK(b != LX_MAP_FAIL && b + 0x3000 <= a);
    CHECK(b >= LX_USER_MIN);
}

static void fixed_replaces(void) {
    lx_mm_t m; fresh(&m);
    u64 A = 0x600000000000ULL;
    CHECK(lx_mm_insert(&m, A, A + 0x5000, LX_PROT_R, 0) == 0);
    CHECK(lx_mm_pick(&m, A + 0x1000, 0x2000, true) == A + 0x1000);
    CHECK(lx_mm_insert(&m, A + 0x1000, A + 0x3000, LX_PROT_R | LX_PROT_W, 0) == 0);
    CHECK(m.n == 3);
    CHECK(m.r[0].start == A && m.r[0].end == A + 0x1000 && m.r[0].prot == LX_PROT_R);
    CHECK(m.r[1].start == A + 0x1000 && m.r[1].end == A + 0x3000 && m.r[1].prot == (LX_PROT_R | LX_PROT_W));
    CHECK(m.r[2].start == A + 0x3000 && m.r[2].end == A + 0x5000);
    CHECK(lx_mm_pick(&m, A + 0x10, 0x1000, true) == LX_MAP_FAIL);      /* fixed must be aligned */
}

static void remove_splits(void) {
    lx_mm_t m; fresh(&m);
    u64 A = 0x600000000000ULL;
    lx_mm_insert(&m, A, A + 0x4000, LX_PROT_R, 0);
    unmapped = 0;
    CHECK(lx_mm_remove(&m, A + 0x1000, A + 0x2000, count_unmap, 0) == 0);
    CHECK(unmapped == 1);
    CHECK(m.n == 2 && m.r[0].end == A + 0x1000 && m.r[1].start == A + 0x2000);
    unmapped = 0;
    CHECK(lx_mm_remove(&m, A - 0x10000, A + 0x10000, count_unmap, 0) == 0);  /* covers both + holes */
    CHECK(unmapped == 3 && m.n == 0);
}

static void protect_ranges(void) {
    lx_mm_t m; fresh(&m);
    u64 A = 0x600000000000ULL;
    lx_mm_insert(&m, A, A + 0x3000, LX_PROT_R | LX_PROT_W, 0);
    CHECK(lx_mm_protect(&m, A + 0x1000, A + 0x2000, LX_PROT_R) == 0);
    CHECK(m.n == 3 && m.r[1].prot == LX_PROT_R && m.r[2].prot == (LX_PROT_R | LX_PROT_W));
    CHECK(lx_mm_protect(&m, A + 0x2000, A + 0x5000, LX_PROT_R) == -LX_ENOMEM);   /* partly unmapped */
}

static void len_zero_and_huge(void) {
    lx_mm_t m; fresh(&m);
    CHECK(lx_mm_pick(&m, 0, 0, false) == LX_MAP_FAIL);
    CHECK(lx_mm_pick(&m, 0, 1ULL << 47, false) == LX_MAP_FAIL);
    u64 h = 0x600000000123ULL;
    CHECK(lx_mm_pick(&m, h, 0x1000, false) == 0x600000000000ULL);           /* unaligned hint rounded */
    CHECK(lx_mm_pick(&m, 0x1000, 0x1000, true) == LX_MAP_FAIL);              /* below LX_USER_MIN */
    CHECK(lx_mm_pick(&m, LX_USER_MAX - 0x1000, 0x2000, true) == LX_MAP_FAIL); /* past the top */
}

static void table_full(void) {
    lx_mm_t m; fresh(&m);
    u64 A = 0x600000000000ULL;
    for (u32 i = 0; i < LX_MM_MAX; i++) CHECK(lx_mm_insert(&m, A + i * 0x2000ULL, A + i * 0x2000ULL + 0x1000, LX_PROT_R, 0) == 0);
    lx_mm_t before = m;
    CHECK(lx_mm_insert(&m, A - 0x10000, A - 0xF000, LX_PROT_R, 0) == -LX_ENOMEM);
    CHECK(memcmp(&before, &m, sizeof m) == 0);
    CHECK(lx_mm_remove(&m, A + 0x200, A + 0x400, count_unmap, 0) != 0 || m.n <= LX_MM_MAX);
}

/* A file-backed region keeps each byte's file offset through splits and merges. */
static void file_offsets(void) {
    static int F, G;
    lx_mm_t m; fresh(&m);
    const u64 A = LX_USER_MIN + 0x100000;
    CHECK(lx_mm_insert_file(&m, A, A + 0x4000, LX_PROT_R, 0, &F, 0x10000) == 0);
    CHECK(lx_mm_protect(&m, A + 0x1000, A + 0x2000, LX_PROT_R | LX_PROT_W) == 0);
    CHECK(m.n == 3);
    CHECK(m.r[0].file == &F && m.r[0].foff == 0x10000);
    CHECK(m.r[1].file == &F && m.r[1].foff == 0x11000);
    CHECK(m.r[2].file == &F && m.r[2].foff == 0x12000 && m.r[2].start == A + 0x2000);
    CHECK(lx_mm_remove(&m, A + 0x2000, A + 0x3000, 0, 0) == 0);           /* cut the head of r[2] */
    CHECK(m.n == 3 && m.r[2].start == A + 0x3000 && m.r[2].foff == 0x13000);
    fresh(&m);
    CHECK(lx_mm_insert_file(&m, A, A + 0x2000, LX_PROT_R, 0, &F, 0) == 0);
    CHECK(lx_mm_insert_file(&m, A + 0x2000, A + 0x3000, LX_PROT_R, 0, &F, 0x2000) == 0);   /* continues: merges */
    CHECK(m.n == 1 && m.r[0].end == A + 0x3000 && m.r[0].foff == 0);
    CHECK(lx_mm_insert_file(&m, A + 0x3000, A + 0x4000, LX_PROT_R, 0, &F, 0x9000) == 0);   /* jumps: stays apart */
    CHECK(lx_mm_insert_file(&m, A + 0x4000, A + 0x5000, LX_PROT_R, 0, &G, 0xA000) == 0);   /* other file */
    CHECK(lx_mm_insert(&m, A + 0x5000, A + 0x6000, LX_PROT_R, 0) == 0);                    /* anonymous */
    CHECK(m.n == 4 && m.r[3].file == 0);
}

int main(void) {
    pick_topdown(); fixed_replaces(); remove_splits(); protect_ranges(); len_zero_and_huge(); table_full();
    file_offsets();
    if (fails) { printf("test_lx_mm: %d failures\n", fails); return 1; }
    printf("test_lx_mm: ok\n");
    return 0;
}
