/* tests/host/test_lx_stack.c -- initial Linux process stack (kernel/linux/lx_stack.c). */
#include <stdio.h>
#include "linux/lx.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

#define TOP 0x7ffffffff000ULL
static u8 img[8192];
/* Translate a user address inside the image to a host pointer. */
static void *at(u64 uva) { return img + sizeof img - (TOP - uva); }
static u64 word(u64 uva) { u64 v; memcpy(&v, at(uva), 8); return v; }

static void stack_layout(void) {
    const char *argv[] = {"prog", "a", NULL};
    const char *envp[] = {"X=1", NULL};
    lx_auxv_t aux[] = {{6, 4096}, {9, 0x1234}, {17, 100}};
    u8 rnd[16]; for (int i = 0; i < 16; i++) rnd[i] = (u8)(0xA0 + i);
    u64 rsp = 0;
    CHECK(lx_stack_build(img, sizeof img, TOP, argv, envp, aux, 3, rnd, "/bin/prog", &rsp) == 0);
    CHECK(rsp % 16 == 0);
    CHECK(rsp < TOP && rsp > TOP - sizeof img);
    CHECK(word(rsp) == 2);
    CHECK(strcmp(at(word(rsp + 8)), "prog") == 0);
    CHECK(strcmp(at(word(rsp + 16)), "a") == 0);
    CHECK(word(rsp + 24) == 0);
    CHECK(strcmp(at(word(rsp + 32)), "X=1") == 0);
    CHECK(word(rsp + 40) == 0);
    u64 a = rsp + 48; int seen_pg = 0, seen_rnd = 0, seen_fn = 0, n = 0;
    for (; word(a) != LX_AT_NULL && n < 32; a += 16, n++) {
        u64 t = word(a), v = word(a + 8);
        if (t == 6 && v == 4096) seen_pg = 1;
        if (t == LX_AT_RANDOM) seen_rnd = memcmp(at(v), rnd, 16) == 0;
        if (t == LX_AT_EXECFN) seen_fn = strcmp(at(v), "/bin/prog") == 0;
    }
    CHECK(n == 5);
    CHECK(seen_pg && seen_rnd && seen_fn);
}

static void stack_too_small(void) {
    const char *argv[] = {"prog", NULL};
    const char *envp[] = {NULL};
    u8 rnd[16] = {0}; u64 rsp;
    CHECK(lx_stack_build(img, 64, TOP, argv, envp, NULL, 0, rnd, "/p", &rsp) == -1);
}

int main(void) {
    stack_layout(); stack_too_small();
    if (fails) { printf("test_lx_stack: %d failures\n", fails); return 1; }
    printf("test_lx_stack: ok\n");
    return 0;
}
