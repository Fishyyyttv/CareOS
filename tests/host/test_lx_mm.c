/* tests/host/test_lx_mm.c -- Linux process memory regions (kernel/linux/lx_mm.c). */
#include <stdio.h>
#include "linux/lx.h"

#include <stdlib.h>
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
const char *__asan_default_options(void) { return "detect_leaks=0"; }       /* the tables of the tests themselves; release is looked at below */
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void fresh(lx_mm_t *m) { memset(m, 0, sizeof *m); lx_mm_reset(m); }
static int unmapped; static void count_unmap(void *ctx, u64 s, u64 e) { (void)ctx; unmapped += (int)((e - s) >> 12); }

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

/* A program that opens and closes a page of its memory for writing, over and over, has no more regions for it. */
static void protect_and_back(void) {
    lx_mm_t m; fresh(&m);
    u64 A = 0x600000000000ULL;
    lx_mm_insert(&m, A, A + 0x4000000, LX_PROT_R, 0);
    for (u64 k = 1; k < 0x3000; k++) {
        CHECK(lx_mm_protect(&m, A + k * 0x1000, A + (k + 1) * 0x1000, LX_PROT_R | LX_PROT_W) == 0 && m.n == 3);
        CHECK(lx_mm_protect(&m, A + k * 0x1000, A + (k + 1) * 0x1000, LX_PROT_R) == 0 && m.n == 1);
    }
    CHECK(m.r[0].start == A && m.r[0].end == A + 0x4000000);
    CHECK(lx_mm_protect(&m, A + 0x1000, A + 0x2000, LX_PROT_W) == 0 && lx_mm_protect(&m, A + 0x2000, A + 0x3000, LX_PROT_W) == 0 && m.n == 3);     /* with the one before it */
    CHECK(lx_mm_protect(&m, A, A + 0x4000000, LX_PROT_W) == 0 && m.n == 1);                                                                    /* over all of them */
    static int F;
    fresh(&m);
    lx_mm_insert_file(&m, A, A + 0x3000, LX_PROT_R, 0, &F, 0x5000);
    CHECK(lx_mm_protect(&m, A + 0x1000, A + 0x2000, LX_PROT_W) == 0 && lx_mm_protect(&m, A + 0x1000, A + 0x2000, LX_PROT_R) == 0);
    CHECK(m.n == 1 && m.r[0].foff == 0x5000 && m.r[0].end == A + 0x3000);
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
    CHECK(LX_MM_MAX >= 65530);                                              /* Linux allows as many */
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

/* Every region pointing at a file holds one reference to it. */
static int refs_F, refs_G;
static int F2, G2;
static void count_ref(void *file, int delta) { if (file == &F2) refs_F += delta; else if (file == &G2) refs_G += delta; }
static int total_refs(const lx_mm_t *m, void *f) { int n = 0; for (u32 i = 0; i < m->n; i++) n += m->r[i].file == f; return n; }
static void file_refs(void) {
    static lx_mm_t m, c;
    fresh(&m); m.file_ref = count_ref;
    u64 A = 0x600000000000ULL;
    refs_F = refs_G = 0;
    CHECK(lx_mm_insert_file(&m, A, A + 0x4000, LX_PROT_R, 0, &F2, 0) == 0 && refs_F == 1);
    CHECK(lx_mm_remove(&m, A + 0x1000, A + 0x2000, 0, 0) == 0 && refs_F == 2 && total_refs(&m, &F2) == 2);   /* split */
    CHECK(lx_mm_protect(&m, A + 0x2000, A + 0x3000, LX_PROT_R | LX_PROT_W) == 0 && refs_F == 3 && total_refs(&m, &F2) == 3);
    CHECK(lx_mm_protect(&m, A + 0x2000, A + 0x3000, LX_PROT_R) == 0 && refs_F == total_refs(&m, &F2));
    CHECK(lx_mm_insert_file(&m, A + 0x1000, A + 0x2000, LX_PROT_R, 0, &F2, 0x1000) == 0);           /* fills the hole: merges */
    CHECK(refs_F == total_refs(&m, &F2));
    CHECK(lx_mm_insert_file(&m, A + 0x8000, A + 0x9000, LX_PROT_R, 0, &G2, 0) == 0 && refs_G == 1);
    CHECK(lx_mm_insert(&m, A + 0x8000, A + 0x9000, LX_PROT_R, 0) == 0 && refs_G == 0);              /* replaced */
    fresh(&c);
    CHECK(lx_mm_copy(&c, &m) == 0 && c.file_ref == count_ref && refs_F == 2 * total_refs(&m, &F2));  /* fork */
    lx_mm_release(&c);
    CHECK(c.n == 0 && !c.r && !c.cap && refs_F == total_refs(&m, &F2));
    CHECK(lx_mm_remove(&m, A, A + 0x10000, 0, 0) == 0);
    CHECK(refs_F == 0 && refs_G == 0);
    CHECK(lx_mm_insert_file(&m, A, A + 0x1000, LX_PROT_R, 0, &F2, 0) == 0);
    lx_mm_release(&m);
    CHECK(refs_F == 0 && m.n == 0);
}

/* A shared file mapping opened without write access never becomes writable. */
static void shared_write_needs_maywrite(void) {
    static lx_mm_t m;
    fresh(&m);
    u64 A = 0x610000000000ULL;
    CHECK(lx_mm_insert_file(&m, A, A + 0x2000, LX_PROT_R, 1u, &F2, 0) == 0);                       /* MAP_SHARED, read-only fd */
    CHECK(lx_mm_protect(&m, A, A + 0x1000, LX_PROT_R | LX_PROT_W) == -LX_EACCES && m.r[0].prot == LX_PROT_R);
    CHECK(lx_mm_insert_file(&m, A + 0x4000, A + 0x5000, LX_PROT_R, 1u | LX_REGION_MAYWRITE, &F2, 0) == 0);
    CHECK(lx_mm_protect(&m, A + 0x4000, A + 0x5000, LX_PROT_R | LX_PROT_W) == 0);
    CHECK(lx_mm_insert_file(&m, A + 0x8000, A + 0x9000, LX_PROT_R, 0, &F2, 0) == 0);                /* private: a copy */
    CHECK(lx_mm_protect(&m, A + 0x8000, A + 0x9000, LX_PROT_R | LX_PROT_W) == 0);
    lx_mm_release(&m);
}

/* Against a plain list of pages, whatever is done to it. */
static void against_model(void) {
    enum { N = 400 }; static u8 want[N], was[N]; static lx_mm_t m; fresh(&m); memset(want, 0, sizeof want);
    const u64 A = 0x620000000000ULL; u32 s = 7;
#define R(n) (s = s * 1103515245u + 12345u, (s >> 8) % (n))
    for (u32 k = 0; k < 60000; k++) {
        u32 a = R(N), b = a + 1 + R(R(4) ? 6 : N - a), op = R(4); if (b > N) b = N;
        memcpy(was, want, sizeof was);
        if (op < 2) { u32 pr = 1 + R(3); CHECK(!lx_mm_insert(&m, A + a * 0x1000ULL, A + b * 0x1000ULL, pr, 0)); memset(want + a, (int)pr, b - a); }
        else if (op == 2) { CHECK(!lx_mm_remove(&m, A + a * 0x1000ULL, A + b * 0x1000ULL, 0, 0)); memset(want + a, 0, b - a); }
        else { bool all = true; for (u32 i = a; i < b; i++) all = all && want[i]; CHECK((lx_mm_protect(&m, A + a * 0x1000ULL, A + b * 0x1000ULL, 2) == 0) == all); if (all) memset(want + a, 2, b - a); }
        for (u32 i = 0; i < N; i++) { const lx_region_t *r = lx_mm_at(&m, A + i * 0x1000ULL + R(4096)); if ((r ? r->prot : 0) != want[i]) { CHECK(!"the table differs"); return; } }
        for (u32 i = 1; i < m.n; i++) if (m.r[i].start < m.r[i - 1].end) { CHECK(!"out of order"); return; }
        u64 at = lx_mm_pick(&m, A + a * 0x1000ULL, (b - a) * 0x1000ULL, false); bool freeto = true; for (u32 i = a; i < b; i++) freeto = freeto && !want[i];
        CHECK((at == A + a * 0x1000ULL) == freeto);
    }
    CHECK(!lx_mm_at(&m, A - 1) && !lx_mm_at(&m, 0) && !lx_mm_at(&m, A + N * 0x1000ULL));
#undef R
}

int main(void) {
    against_model();
    shared_write_needs_maywrite();
    pick_topdown(); fixed_replaces(); remove_splits(); protect_ranges(); protect_and_back(); len_zero_and_huge(); table_full();
    file_offsets(); file_refs();
    if (fails) { printf("test_lx_mm: %d failures\n", fails); return 1; }
    printf("test_lx_mm: ok\n");
    return 0;
}
