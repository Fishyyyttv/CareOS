/* CareOS kernel/linux/lx_stack.c -- build a Linux process's initial stack:
 *   rsp -> argc, argv[..], 0, envp[..], 0, auxv pairs..., AT_NULL
 * with the strings and the 16 AT_RANDOM bytes above. Pure (host-tested in
 * tests/host/test_lx_stack.c). An AT_PLATFORM (15) entry whose value is 0
 * is pointed at a copied "x86_64". */
#include "lx.h"

#define LX_AT_PLATFORM 15

static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static u32 count(const char *const *v) { u32 n = 0; if (v) while (v[n]) n++; return n; }

/* The most lx_stack_build takes of the stack for these. */
u64 lx_stack_need(const char *const *argv, const char *const *envp, u32 naux, const char *execfn) {
    u64 n = 16 + slen(execfn) + 1 + 16 + 7 + 15 + (5 + 2 * ((u64)naux + 3)) * 8;
    for (u32 i = 0; argv && argv[i]; i++) n += slen(argv[i]) + 1 + 8;
    for (u32 i = 0; envp && envp[i]; i++) n += slen(envp[i]) + 1 + 8;
    return n;
}

int lx_stack_build(u8 *img, u64 img_size, u64 top_uva,
                   const char *const *argv, const char *const *envp,
                   const lx_auxv_t *aux, u32 naux, const u8 random16[16],
                   const char *execfn, u64 *out_rsp) {
    u32 argc = count(argv), envc = count(envp);
    bool want_platform = false;
    for (u32 i = 0; i < naux; i++) if (aux[i].type == LX_AT_PLATFORM && aux[i].val == 0) want_platform = true;

    /* Bytes above the pointer block: strings + random bytes. */
    u64 strbytes = slen(execfn) + 1 + 16 + (want_platform ? 7 : 0);
    for (u32 i = 0; i < argc; i++) strbytes += slen(argv[i]) + 1;
    for (u32 i = 0; i < envc; i++) strbytes += slen(envp[i]) + 1;
    u64 words = 1 + (argc + 1) + (envc + 1) + 2 * ((u64)naux + 3);   /* + AT_RANDOM, AT_EXECFN, AT_NULL */
    u64 strtop = 16 + ((strbytes + 15) & ~15ULL);                    /* 16 bytes of guard at the very top */
    u64 total = strtop + words * 8 + 8;
    if (total > img_size) return -1;

    /* Strings go down from top_uva - 16. */
    u64 sp = top_uva - 16;
    #define U2K(uva) (img + img_size - (top_uva - (uva)))
    #define PUSH_BYTES(src, n) (sp -= (n), lx_memcpy(U2K(sp), (src), (n)), sp)
    u64 rnd_uva = PUSH_BYTES(random16, 16);
    u64 fn_uva = PUSH_BYTES(execfn, slen(execfn) + 1);
    u64 plat_uva = want_platform ? PUSH_BYTES("x86_64", 7) : 0;
    for (u32 i = 0; i < argc; i++) sp -= slen(argv[i]) + 1;
    for (u32 i = 0; i < envc; i++) sp -= slen(envp[i]) + 1;

    u64 str = sp;                              /* argv's, then envp's, upwards from here as on Linux: who renames itself (npm) writes over them */

    sp &= ~15ULL;
    if (words & 1) sp -= 8;                    /* final rsp 16-aligned */
    sp -= words * 8;
    if (top_uva - sp > img_size) return -1;
    u64 w = sp;
    #define PUT(v) do { u64 _v = (v); lx_memcpy(U2K(w), &_v, 8); w += 8; } while (0)
    PUT(argc);
    for (u32 i = 0; i < argc; i++) { u64 l = slen(argv[i]) + 1; lx_memcpy(U2K(str), argv[i], l); PUT(str); str += l; }
    PUT(0);
    for (u32 i = 0; i < envc; i++) { u64 l = slen(envp[i]) + 1; lx_memcpy(U2K(str), envp[i], l); PUT(str); str += l; }
    PUT(0);
    for (u32 i = 0; i < naux; i++) {
        PUT(aux[i].type);
        PUT(aux[i].type == LX_AT_PLATFORM && aux[i].val == 0 ? plat_uva : aux[i].val);
    }
    PUT(LX_AT_RANDOM); PUT(rnd_uva);
    PUT(LX_AT_EXECFN); PUT(fn_uva);
    PUT(LX_AT_NULL); PUT(0);
    #undef PUT
    #undef PUSH_BYTES
    #undef U2K
    *out_rsp = sp;
    return 0;
}
