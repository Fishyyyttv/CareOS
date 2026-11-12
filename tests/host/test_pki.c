/* Certificate checking (net/pki.c) against chains real servers sent
 * (tests/host/pki/, refreshed by tests/host/pki_fetch.sh) and against
 * signatures made with openssl. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#include "../../net/pki.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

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

static int chain(const char *host, const char *as_host, u64 now, int flip, const char **why, pki_key_t *key) {
    char path[256];
    u32 len;
    snprintf(path, sizeof path, "tests/host/pki/%s.chain", host);
    u8 *b = slurp(path, &len);
    if (!b || !len) { *why = "no fixture"; return -2; }
    const u8 *der[16]; u32 dl[16]; int n = 0;
    for (u32 off = 0; off + 2 <= len && n < 16; ) {
        u32 l = ((u32)b[off] << 8) | b[off + 1];
        der[n] = b + off + 2; dl[n] = l; n++;
        off += 2 + l;
    }
    if (flip) b[2 + dl[0] / 2] ^= 1;          /* one bit in the middle of the server's certificate */
    int r = pki_verify_chain(der, dl, n, as_host, now, key, why);
    free(b);
    return r;
}

static void sig(const char *name, u16 alg, bool want) {
    char path[256];
    u32 cl, ml, sl;
    snprintf(path, sizeof path, "tests/host/pki/%s.crt", name); u8 *c = slurp(path, &cl);
    u8 *m = slurp("tests/host/pki/msg.bin", &ml);
    snprintf(path, sizeof path, "tests/host/pki/%s.sig", name); u8 *s = slurp(path, &sl);
    pki_key_t key;
    CHECK(c && m && s && pki_cert_key(c, cl, &key), "%s: fixture", name);
    if (c && m && s) {
        CHECK(pki_verify_tls13(&key, alg, m, ml, s, sl) == want, "%s alg %04x: expected %d", name, alg, want);
        m[0] ^= 1;
        CHECK(!pki_verify_tls13(&key, alg, m, ml, s, sl), "%s: changed message accepted", name);
    }
    free(c); free(m); free(s);
}

int main(void) {
    u8 d[64];
    static const u8 abc384[] = { 0xcb,0x00,0x75,0x3f,0x45,0xa3,0x5e,0x8b,0xb5,0xa0,0x3d,0x69,0x9a,0xc6,0x50,0x07 };
    static const u8 abc512[] = { 0xdd,0xaf,0x35,0xa1,0x93,0x61,0x7a,0xba,0xcc,0x41,0x73,0x49,0xae,0x20,0x41,0x31 };
    sha384((const u8 *)"abc", 3, d); CHECK(!memcmp(d, abc384, 16), "sha384");
    sha512((const u8 *)"abc", 3, d); CHECK(!memcmp(d, abc512, 16), "sha512");
    { u8 big[300]; memset(big, 'a', sizeof big); u8 a[64], b[64];
      sha512(big, 111, a); sha512(big, 112, b); CHECK(memcmp(a, b, 64), "sha512 padding edge"); }

    u32 nl; u8 *nt = slurp("tests/host/pki/now.txt", &nl);
    u64 now = nt ? strtoull((char *)nt, NULL, 10) : 0;
    free(nt);
    CHECK(now > 1700000000, "now.txt");

    static const char *good[] = { "www.google.com", "github.com", "en.wikipedia.org", "news.ycombinator.com", "httpbin.org",
                                  "www.bbc.com", "developer.mozilla.org", "www.cloudflare.com", "letsencrypt.org",
                                  "www.amazon.com", "www.microsoft.com", "duckduckgo.com" };
    const char *why;
    pki_key_t key;
    for (unsigned i = 0; i < sizeof good / sizeof *good; i++) {
        why = "";
        int r = chain(good[i], good[i], now, 0, &why, &key);
        CHECK(r == 0, "%s: %s", good[i], why);
        CHECK(chain(good[i], good[i], now, 1, &why, &key) != 0, "%s: accepted with a flipped bit", good[i]);
        CHECK(chain(good[i], "careos.example", now, 0, &why, &key) != 0, "%s: accepted for another name", good[i]);
        CHECK(chain(good[i], good[i], now + 5ull * 365 * 86400, 0, &why, &key) != 0, "%s: accepted five years on", good[i]);
        CHECK(chain(good[i], good[i], now - 5ull * 365 * 86400, 0, &why, &key) != 0, "%s: accepted five years ago", good[i]);
    }
    CHECK(chain("expired.badssl.com", "expired.badssl.com", now, 0, &why, &key) != 0 && strstr(why, "expired"), "expired: %s", why);
    CHECK(chain("self-signed.badssl.com", "self-signed.badssl.com", now, 0, &why, &key) != 0 && strstr(why, "trusts"), "self-signed: %s", why);
    CHECK(chain("untrusted-root.badssl.com", "untrusted-root.badssl.com", now, 0, &why, &key) != 0 && strstr(why, "trusts"), "untrusted root: %s", why);
    CHECK(chain("wrong.host.badssl.com", "wrong.host.badssl.com", now, 0, &why, &key) != 0 && strstr(why, "different"), "wrong host: %s", why);
    /* a wildcard covers one label only */
    CHECK(chain("wrong.host.badssl.com", "host.badssl.com", now, 0, &why, &key) == 0, "wildcard, one label: %s", why);
    CHECK(chain("wrong.host.badssl.com", "badssl.com", now, 0, &why, &key) == 0, "the bare name: %s", why);

    sig("p256", 0x0403, true);  sig("p256", 0x0503, false);
    sig("p384", 0x0503, true);  sig("p384", 0x0403, false);
    sig("rsa2048-256", 0x0804, true); sig("rsa2048-256", 0x0805, false);
    sig("rsa3072-384", 0x0805, true);
    sig("rsa4096-512", 0x0806, true);
    sig("rsa2049-256", 0x0804, true);         /* a modulus whose top bit is not on a byte edge */

    if (!fails) printf("pki: ok\n");
    return fails != 0;
}
