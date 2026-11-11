/* tests/host/test_pkgrepo.c -- package repository model.
 * The sample index (pkgrepo_sample_index.inc) was produced by
 * tools/careos-repo.py with --key testkey, so the HMAC check here is a
 * cross-implementation test against Python's hmac/hashlib. */
#include "pure.h"
#include "pkgrepo.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Minimal SHA-256 for the test (the kernel passes net/sha256.c instead). */
static u32 R(u32 x, int n) { return (x >> n) | (x << (32 - n)); }
static void sha(const u8 *d, u32 len, u8 *out) {
    static const u32 K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    u32 h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    u32 total = ((len + 9 + 63) / 64) * 64;
    u8 *m = calloc(total, 1);
    memcpy(m, d, len); m[len] = 0x80;
    u64 bits = (u64)len * 8;
    for (int i = 0; i < 8; i++) m[total - 1 - i] = (u8)(bits >> (8 * i));
    for (u32 o = 0; o < total; o += 64) {
        u32 w[64];
        for (int i = 0; i < 16; i++) w[i] = (u32)m[o+4*i]<<24 | (u32)m[o+4*i+1]<<16 | (u32)m[o+4*i+2]<<8 | m[o+4*i+3];
        for (int i = 16; i < 64; i++) {
            u32 s0 = R(w[i-15],7)^R(w[i-15],18)^(w[i-15]>>3), s1 = R(w[i-2],17)^R(w[i-2],19)^(w[i-2]>>10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        u32 a=h[0],b=h[1],c=h[2],dd=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            u32 t1 = hh + (R(e,6)^R(e,11)^R(e,25)) + ((e&f)^(~e&g)) + K[i] + w[i];
            u32 t2 = (R(a,2)^R(a,13)^R(a,22)) + ((a&b)^(a&c)^(b&c));
            hh=g; g=f; f=e; e=dd+t1; dd=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=dd;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    for (int i = 0; i < 8; i++) { out[4*i]=(u8)(h[i]>>24); out[4*i+1]=(u8)(h[i]>>16); out[4*i+2]=(u8)(h[i]>>8); out[4*i+3]=(u8)h[i]; }
    free(m);
}

static const char SAMPLE[] =
#include "pkgrepo_sample_index.inc"
;

/* installed set for the resolver tests */
static const char *g_inst_name[4]; static const char *g_inst_ver[4]; static int g_ninst;
static bool inst(const char *n, char *v, void *c) {
    (void)c;
    for (int i = 0; i < g_ninst; i++) if (!strcmp(g_inst_name[i], n)) { strcpy(v, g_inst_ver[i]); return true; }
    return false;
}

static bool repo_parse_ok_again(const char *s, u32 n, repo_index_t *ix) {
    char e[64];
    return repo_index_parse(s, n, ix, NULL, 0, NULL, e, sizeof e);
}

int main(void) {
    char err[96], hex[65];
    u8 d[32];
    sha((const u8 *)"abc", 3, d); repo_hex_encode(d, 32, hex);
    assert(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    /* RFC 4231 test case 2 */
    repo_hmac_sha256(sha, (const u8 *)"Jefe", 4, (const u8 *)"what do ya want for nothing?", 28, d);
    repo_hex_encode(d, 32, hex);
    assert(!strcmp(hex, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));

    repo_index_t *ix = malloc(sizeof *ix);
    u32 n = (u32)strlen(SAMPLE);
    assert(repo_index_parse(SAMPLE, n, ix, (const u8 *)"testkey", 7, sha, err, sizeof err));   /* Python-made HMAC */
    assert(ix->signed_ok && ix->count == 3);
    assert(!strcmp(ix->title, "CareOS sample repo"));
    const repo_pkg_t *hp = repo_find(ix, "hello-pkg");
    assert(hp && !strcmp(hp->version, "1.0.0") && !strcmp(hp->deps, "textutil>=1.0.0") && hp->size == 274);
    assert(!repo_find(ix, "nope"));

    /* wrong key / unsigned-with-key / tampered body are rejected */
    assert(!repo_index_parse(SAMPLE, n, ix, (const u8 *)"wrong", 5, sha, err, sizeof err));
    assert(strstr(err, "signature"));
    char *t = strdup(SAMPLE);
    char *p = strstr(t, "quote-of-day"); p[0] = 'Q';
    assert(!repo_index_parse(t, n, ix, (const u8 *)"testkey", 7, sha, err, sizeof err));
    free(t);
    char *hm = strstr(SAMPLE, "HMAC ");
    assert(!repo_index_parse(SAMPLE, (u32)(hm - SAMPLE), ix, (const u8 *)"testkey", 7, sha, err, sizeof err));
    /* no key configured: parses, flagged as signed-but-unverified */
    assert(repo_index_parse(SAMPLE, n, ix, NULL, 0, NULL, err, sizeof err));
    assert(ix->has_hmac && !ix->signed_ok);
    assert(!repo_index_parse("garbage", 7, ix, NULL, 0, NULL, err, sizeof err));
    const char *trav = "CAREREPO 1\nPKG\nname=x\nfile=../../etc/x\nsha256=0a9d030f090cb977910ec51619c5c8ee81cfd4855e43a3ed4304b57fe39d97d5\n";
    assert(!repo_index_parse(trav, (u32)strlen(trav), ix, NULL, 0, NULL, err, sizeof err));
    assert(strstr(err, "unsafe"));
    const char *nosha = "CAREREPO 1\nPKG\nname=x\nfile=pkgs/x.care\n";
    assert(!repo_index_parse(nosha, (u32)strlen(nosha), ix, NULL, 0, NULL, err, sizeof err));
    assert(repo_index_parse(SAMPLE, n, ix, NULL, 0, NULL, err, sizeof err));

    /* package verification */
    u8 data[8] = "abc"; repo_pkg_t pk; memset(&pk, 0, sizeof pk);
    sha(data, 3, pk.sha256); pk.size = 3;
    assert(repo_verify_package(&pk, data, 3, sha));
    data[0] = 'x'; assert(!repo_verify_package(&pk, data, 3, sha));
    data[0] = 'a'; assert(!repo_verify_package(&pk, data, 2, sha));    /* size */

    /* dependency resolution */
    u32 order[8];
    g_ninst = 0;
    int c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c == 2 && !strcmp(ix->pkg[order[0]].name, "textutil") && !strcmp(ix->pkg[order[1]].name, "hello-pkg"));
    g_inst_name[0] = "textutil"; g_inst_ver[0] = "1.0.0"; g_ninst = 1;
    c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c == 1 && !strcmp(ix->pkg[order[0]].name, "hello-pkg"));         /* dep satisfied */
    c = repo_resolve(ix, "nope", inst, NULL, order, 8, err, sizeof err);
    assert(c < 0 && strstr(err, "no such package"));
    c = repo_resolve(ix, "textutil", inst, NULL, order, 8, err, sizeof err);
    assert(c == 1);                                                        /* target is always (re)installed */

    /* version constraint forcing an upgrade of an installed dependency */
    ix->pkg[1].deps[0] = 0;
    strcpy(ix->pkg[0].deps, "textutil>=1.1.0");
    c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c == 2 && !strcmp(ix->pkg[order[0]].name, "textutil"));
    strcpy(ix->pkg[0].deps, "textutil>=2.0.0");
    c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c < 0 && strstr(err, "satisfies"));
    strcpy(ix->pkg[0].deps, "ghost");
    c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c < 0 && strstr(err, "missing dependency"));
    /* cycle */
    strcpy(ix->pkg[0].deps, "textutil"); strcpy(ix->pkg[2].deps, "hello-pkg");
    g_ninst = 0;
    c = repo_resolve(ix, "hello-pkg", inst, NULL, order, 8, err, sizeof err);
    assert(c < 0 && strstr(err, "cycle"));

    /* upgrades and dependents */
    assert(repo_parse_ok_again(SAMPLE, n, ix));
    g_inst_name[0] = "textutil"; g_inst_ver[0] = "1.0.0";
    g_inst_name[1] = "quote-of-day"; g_inst_ver[1] = "1.0.0";
    g_inst_name[2] = "hello-pkg"; g_inst_ver[2] = "2.0.0"; g_ninst = 3;
    u32 up[8];
    u32 nu = repo_upgrades(ix, inst, NULL, up, 8);
    assert(nu == 1 && !strcmp(ix->pkg[up[0]].name, "textutil"));           /* 1.0.0 -> 1.1.0; others same/newer */
    u32 dep[8];
    assert(repo_dependents(ix, "textutil", dep, 8) == 1 && !strcmp(ix->pkg[dep[0]].name, "hello-pkg"));
    assert(repo_dependents(ix, "hello-pkg", dep, 8) == 0);
    free(ix);
    puts("pkgrepo OK");
    return 0;
}
