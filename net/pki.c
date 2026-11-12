/* net/pki.c -- certificate checking for the TLS client.
 *
 * What a browser has to do before it trusts a server: read the X.509
 * certificates the server sent, check that each is signed by the next and that
 * the last is signed by a root this system ships, check the dates and the
 * name, and then check that the server really holds the certificate's key
 * (the TLS 1.3 CertificateVerify signature).
 *
 * Signatures understood: RSA PKCS#1 v1.5 and RSA-PSS with SHA-256/384/512,
 * ECDSA on P-256 and P-384. That covers the public web; SHA-1, Ed25519 and
 * PSS-signed certificates are refused.
 *
 * Nothing here is secret (it only ever handles public keys), so none of it is
 * constant-time. Builds on the host with -DPKI_HOST for tests/host/test_pki.c. */
#ifdef PKI_HOST
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#else
#include "kernel.h"
#endif
#include "pki.h"

void sha256(const u8 *data, u32 len, u8 *out);

static void cpy(void *d, const void *s, u32 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; while (n--) *a++ = *b++; }
static void zero(void *d, u32 n) { u8 *a = (u8 *)d; while (n--) *a++ = 0; }
static bool same(const u8 *a, const u8 *b, u32 n) { u8 d = 0; while (n--) d |= (u8)(*a++ ^ *b++); return d == 0; }

/* ── SHA-384 / SHA-512 ───────────────────────────────────────────── */

static const u64 K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void sha512_block(u64 *h, const u8 *b) {
    u64 w[80];
    for (int i = 0; i < 16; i++) {
        u64 v = 0;
        for (int k = 0; k < 8; k++) v = (v << 8) | b[i * 8 + k];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        u64 s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        u64 s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    u64 a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        u64 S1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41);
        u64 ch = (e & f) ^ (~e & g);
        u64 t1 = hh + S1 + ch + K512[i] + w[i];
        u64 S0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39);
        u64 mj = (a & bb) ^ (a & c) ^ (bb & c);
        u64 t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha512_run(u64 *h, const u8 *data, u32 len, u8 *out, u32 out_len) {
    u32 i = 0;
    for (; i + 128 <= len; i += 128) sha512_block(h, data + i);
    u8 last[256];
    u32 rem = len - i;
    zero(last, sizeof last);
    cpy(last, data + i, rem);
    last[rem] = 0x80;
    u32 total = rem + 1 + 16 <= 128 ? 128 : 256;
    u64 bits = (u64)len * 8;
    for (int k = 0; k < 8; k++) last[total - 1 - k] = (u8)(bits >> (8 * k));
    sha512_block(h, last);
    if (total == 256) sha512_block(h, last + 128);
    for (u32 k = 0; k < out_len; k++) out[k] = (u8)(h[k / 8] >> (56 - 8 * (k % 8)));
}

void sha384(const u8 *data, u32 len, u8 *out) {
    u64 h[8] = { 0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
                 0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL };
    sha512_run(h, data, len, out, 48);
}

void sha512(const u8 *data, u32 len, u8 *out) {
    u64 h[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
    sha512_run(h, data, len, out, 64);
}

/* hash: 256, 384 or 512. Returns the digest length. */
static u32 do_hash(int hash, const u8 *d, u32 n, u8 *out) {
    if (hash == 256) { sha256(d, n, out); return 32; }
    if (hash == 384) { sha384(d, n, out); return 48; }
    sha512(d, n, out); return 64;
}

/* ── Big numbers (little-endian 32-bit limbs) and Montgomery arithmetic ── */

#define BN_MAX 130                      /* 4096 bits and a little */

typedef struct { u32 n[BN_MAX], rr[BN_MAX]; u32 n0; int len; } mont_t;

static int bn_cmp(const u32 *a, const u32 *b, int len) {
    for (int i = len - 1; i >= 0; i--) if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    return 0;
}
static u32 bn_sub(u32 *r, const u32 *a, const u32 *b, int len) {
    u64 br = 0;
    for (int i = 0; i < len; i++) { u64 v = (u64)a[i] - b[i] - br; r[i] = (u32)v; br = (v >> 32) & 1; }
    return (u32)br;
}
static u32 bn_add(u32 *r, const u32 *a, const u32 *b, int len) {
    u64 c = 0;
    for (int i = 0; i < len; i++) { u64 v = (u64)a[i] + b[i] + c; r[i] = (u32)v; c = v >> 32; }
    return (u32)c;
}
static bool bn_is_zero(const u32 *a, int len) { u32 v = 0; for (int i = 0; i < len; i++) v |= a[i]; return v == 0; }

/* Big-endian bytes into len limbs. False when the number does not fit. */
static bool bn_from_bytes(u32 *r, int len, const u8 *b, u32 blen) {
    while (blen && !*b) { b++; blen--; }
    if (blen > (u32)len * 4) return false;
    for (int i = 0; i < len; i++) r[i] = 0;
    for (u32 i = 0; i < blen; i++) r[i / 4] |= (u32)b[blen - 1 - i] << (8 * (i % 4));
    return true;
}
static void bn_to_bytes(const u32 *a, int len, u8 *out, u32 out_len) {
    for (u32 i = 0; i < out_len; i++) {
        u32 limb = i / 4;
        out[out_len - 1 - i] = limb < (u32)len ? (u8)(a[limb] >> (8 * (i % 4))) : 0;
    }
}

static bool mont_init(mont_t *m, const u8 *mod, u32 mod_len) {
    while (mod_len && !*mod) { mod++; mod_len--; }
    int len = (int)((mod_len + 3) / 4);
    if (len < 1 || len > BN_MAX - 2) return false;
    m->len = len;
    bn_from_bytes(m->n, len, mod, mod_len);
    if (!(m->n[0] & 1)) return false;
    u32 inv = 1;
    for (int i = 0; i < 5; i++) inv *= 2 - m->n[0] * inv;       /* n^-1 mod 2^32 */
    m->n0 = (u32)(0 - inv);
    for (int i = 0; i < len; i++) m->rr[i] = 0;                  /* R^2 mod n, by doubling 1 */
    m->rr[0] = 1;
    if (len == 1 && m->n[0] == 1) return false;
    for (int k = 0; k < 64 * len; k++) {
        u32 c = 0;
        for (int i = 0; i < len; i++) { u32 nc = m->rr[i] >> 31; m->rr[i] = (m->rr[i] << 1) | c; c = nc; }
        if (c || bn_cmp(m->rr, m->n, len) >= 0) bn_sub(m->rr, m->rr, m->n, len);
    }
    return true;
}

/* r = a * b / R mod n. r may be a or b. */
static void mont_mul(const mont_t *m, u32 *r, const u32 *a, const u32 *b) {
    u32 t[BN_MAX + 2];
    int L = m->len;
    for (int i = 0; i < L + 2; i++) t[i] = 0;
    for (int i = 0; i < L; i++) {
        u64 c = 0, v;
        u32 bi = b[i];
        for (int j = 0; j < L; j++) { v = (u64)a[j] * bi + t[j] + c; t[j] = (u32)v; c = v >> 32; }
        v = (u64)t[L] + c; t[L] = (u32)v; t[L + 1] = (u32)(v >> 32);
        u32 q = t[0] * m->n0;
        c = ((u64)q * m->n[0] + t[0]) >> 32;
        for (int j = 1; j < L; j++) { v = (u64)q * m->n[j] + t[j] + c; t[j - 1] = (u32)v; c = v >> 32; }
        v = (u64)t[L] + c; t[L - 1] = (u32)v; t[L] = t[L + 1] + (u32)(v >> 32);
    }
    if (t[L] || bn_cmp(t, m->n, L) >= 0) bn_sub(r, t, m->n, L);
    else for (int i = 0; i < L; i++) r[i] = t[i];
}

/* r = base ^ exp mod n; base and r are ordinary numbers below n. */
static void mont_exp(const mont_t *m, u32 *r, const u32 *base, const u8 *exp, u32 exp_len) {
    u32 x[BN_MAX], acc[BN_MAX], one[BN_MAX];
    int L = m->len;
    for (int i = 0; i < L; i++) one[i] = 0;
    one[0] = 1;
    mont_mul(m, x, base, m->rr);
    mont_mul(m, acc, one, m->rr);
    for (u32 i = 0; i < exp_len; i++)
        for (int bit = 7; bit >= 0; bit--) {
            mont_mul(m, acc, acc, acc);
            if ((exp[i] >> bit) & 1) mont_mul(m, acc, acc, x);
        }
    mont_mul(m, r, acc, one);
}

/* ── RSA ─────────────────────────────────────────────────────────── */

/* sig ^ e mod n as k bytes (k = modulus length). */
static bool rsa_public(const pki_key_t *key, const u8 *sig, u32 sig_len, u8 *em, u32 *k_out, u32 *bits_out) {
    static mont_t m;                     /* 1 KB: kept off the stack; callers hold the network lock */
    const u8 *n = key->a; u32 nl = key->alen;
    while (nl && !*n) { n++; nl--; }
    if (nl < 128 || nl > 512 || !key->elen) return false;        /* 1024 to 4096 bits */
    if (!mont_init(&m, n, nl)) return false;
    u32 s[BN_MAX], out[BN_MAX];
    if (!bn_from_bytes(s, m.len, sig, sig_len)) return false;
    if (bn_cmp(s, m.n, m.len) >= 0) return false;
    mont_exp(&m, out, s, key->e, key->elen);
    bn_to_bytes(out, m.len, em, nl);
    *k_out = nl;
    u32 bits = nl * 8;
    for (u8 top = n[0]; !(top & 0x80); top <<= 1) bits--;
    *bits_out = bits;
    return true;
}

static const u8 DI_256[] = { 0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20 };
static const u8 DI_384[] = { 0x30,0x41,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30 };
static const u8 DI_512[] = { 0x30,0x51,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40 };

static bool rsa_pkcs1_verify(const pki_key_t *key, int hash, const u8 *digest, u32 dlen, const u8 *sig, u32 sig_len) {
    u8 em[512], want[512];
    u32 k, bits;
    if (!rsa_public(key, sig, sig_len, em, &k, &bits)) return false;
    const u8 *di = hash == 256 ? DI_256 : hash == 384 ? DI_384 : DI_512;
    u32 tl = 19 + dlen;
    if (k < tl + 11) return false;
    want[0] = 0; want[1] = 1;
    for (u32 i = 2; i < k - tl - 1; i++) want[i] = 0xff;
    want[k - tl - 1] = 0;
    cpy(want + k - tl, di, 19);
    cpy(want + k - dlen, digest, dlen);
    return same(em, want, k);
}

/* RSASSA-PSS, MGF1 with the same hash, salt as long as the hash (what TLS 1.3 uses). */
static bool rsa_pss_verify(const pki_key_t *key, int hash, const u8 *digest, u32 hl, const u8 *sig, u32 sig_len) {
    u8 emb[512], db[512], buf[8 + 64 + 64], h2[64];
    u32 k, bits;
    if (!rsa_public(key, sig, sig_len, emb, &k, &bits)) return false;
    u32 em_bits = bits - 1, em_len = (em_bits + 7) / 8;
    const u8 *em = emb;
    if (em_len < k) { if (emb[0]) return false; em = emb + 1; }
    if (em_len < 2 * hl + 2 || em[em_len - 1] != 0xbc) return false;
    u32 db_len = em_len - hl - 1;
    const u8 *H = em + db_len;
    u8 top_mask = (u8)(0xff >> (8 * em_len - em_bits));
    if (em[0] & (u8)~top_mask) return false;
    for (u32 done = 0, ctr = 0; done < db_len; ctr++) {          /* MGF1 */
        u8 seed[64 + 4], block[64];
        cpy(seed, H, hl);
        seed[hl] = (u8)(ctr >> 24); seed[hl + 1] = (u8)(ctr >> 16); seed[hl + 2] = (u8)(ctr >> 8); seed[hl + 3] = (u8)ctr;
        do_hash(hash, seed, hl + 4, block);
        for (u32 i = 0; i < hl && done < db_len; i++, done++) db[done] = em[done] ^ block[i];
    }
    db[0] &= top_mask;
    u32 pad = db_len - hl - 1;
    for (u32 i = 0; i < pad; i++) if (db[i]) return false;
    if (db[pad] != 1) return false;
    zero(buf, 8);
    cpy(buf + 8, digest, hl);
    cpy(buf + 8 + hl, db + pad + 1, hl);
    do_hash(hash, buf, 8 + 2 * hl, h2);
    return same(h2, H, hl);
}

/* ── ECDSA on P-256 and P-384 ────────────────────────────────────── */

#define EC_MAX 14
typedef struct { u32 x[EC_MAX], y[EC_MAX], z[EC_MAX]; } ecpt_t;        /* Jacobian, Montgomery form; z = 0 is infinity */
typedef struct { mont_t p, n; u32 b[EC_MAX], gx[EC_MAX], gy[EC_MAX], one[EC_MAX]; int len; u32 bytes; bool ready; } curve_t;

static const u8 P256_P[] = { 0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
                             0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
static const u8 P256_N[] = { 0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                             0xBC,0xE6,0xFA,0xAD,0xA7,0x17,0x9E,0x84,0xF3,0xB9,0xCA,0xC2,0xFC,0x63,0x25,0x51 };
static const u8 P256_B[] = { 0x5A,0xC6,0x35,0xD8,0xAA,0x3A,0x93,0xE7,0xB3,0xEB,0xBD,0x55,0x76,0x98,0x86,0xBC,
                             0x65,0x1D,0x06,0xB0,0xCC,0x53,0xB0,0xF6,0x3B,0xCE,0x3C,0x3E,0x27,0xD2,0x60,0x4B };
static const u8 P256_GX[] = { 0x6B,0x17,0xD1,0xF2,0xE1,0x2C,0x42,0x47,0xF8,0xBC,0xE6,0xE5,0x63,0xA4,0x40,0xF2,
                              0x77,0x03,0x7D,0x81,0x2D,0xEB,0x33,0xA0,0xF4,0xA1,0x39,0x45,0xD8,0x98,0xC2,0x96 };
static const u8 P256_GY[] = { 0x4F,0xE3,0x42,0xE2,0xFE,0x1A,0x7F,0x9B,0x8E,0xE7,0xEB,0x4A,0x7C,0x0F,0x9E,0x16,
                              0x2B,0xCE,0x33,0x57,0x6B,0x31,0x5E,0xCE,0xCB,0xB6,0x40,0x68,0x37,0xBF,0x51,0xF5 };

static const u8 P384_P[] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                             0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFE,
                             0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF };
static const u8 P384_N[] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                             0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xC7,0x63,0x4D,0x81,0xF4,0x37,0x2D,0xDF,
                             0x58,0x1A,0x0D,0xB2,0x48,0xB0,0xA7,0x7A,0xEC,0xEC,0x19,0x6A,0xCC,0xC5,0x29,0x73 };
static const u8 P384_B[] = { 0xB3,0x31,0x2F,0xA7,0xE2,0x3E,0xE7,0xE4,0x98,0x8E,0x05,0x6B,0xE3,0xF8,0x2D,0x19,
                             0x18,0x1D,0x9C,0x6E,0xFE,0x81,0x41,0x12,0x03,0x14,0x08,0x8F,0x50,0x13,0x87,0x5A,
                             0xC6,0x56,0x39,0x8D,0x8A,0x2E,0xD1,0x9D,0x2A,0x85,0xC8,0xED,0xD3,0xEC,0x2A,0xEF };
static const u8 P384_GX[] = { 0xAA,0x87,0xCA,0x22,0xBE,0x8B,0x05,0x37,0x8E,0xB1,0xC7,0x1E,0xF3,0x20,0xAD,0x74,
                              0x6E,0x1D,0x3B,0x62,0x8B,0xA7,0x9B,0x98,0x59,0xF7,0x41,0xE0,0x82,0x54,0x2A,0x38,
                              0x55,0x02,0xF2,0x5D,0xBF,0x55,0x29,0x6C,0x3A,0x54,0x5E,0x38,0x72,0x76,0x0A,0xB7 };
static const u8 P384_GY[] = { 0x36,0x17,0xDE,0x4A,0x96,0x26,0x2C,0x6F,0x5D,0x9E,0x98,0xBF,0x92,0x92,0xDC,0x29,
                              0xF8,0xF4,0x1D,0xBD,0x28,0x9A,0x14,0x7C,0xE9,0xDA,0x31,0x13,0xB5,0xF0,0xB8,0xC0,
                              0x0A,0x60,0xB1,0xCE,0x1D,0x7E,0x81,0x9D,0x7A,0x43,0x1D,0x7C,0x90,0xEA,0x0E,0x5F };

static curve_t s_p256, s_p384;

static void fe_mul(const curve_t *c, u32 *r, const u32 *a, const u32 *b) { mont_mul(&c->p, r, a, b); }
static void fe_add(const curve_t *c, u32 *r, const u32 *a, const u32 *b) {
    u32 carry = bn_add(r, a, b, c->len);
    if (carry || bn_cmp(r, c->p.n, c->len) >= 0) bn_sub(r, r, c->p.n, c->len);
}
static void fe_sub(const curve_t *c, u32 *r, const u32 *a, const u32 *b) {
    if (bn_sub(r, a, b, c->len)) bn_add(r, r, c->p.n, c->len);
}
static void fe_set(const curve_t *c, u32 *r, const u32 *a) { for (int i = 0; i < c->len; i++) r[i] = a[i]; }
/* ordinary number -> Montgomery form */
static void fe_in(const curve_t *c, u32 *r, const u32 *a) { mont_mul(&c->p, r, a, c->p.rr); }

static curve_t *curve_get(int kind) {
    curve_t *c = kind == PKI_KEY_P256 ? &s_p256 : &s_p384;
    if (c->ready) return c;
    bool small = kind == PKI_KEY_P256;
    u32 nb = small ? 32 : 48;
    u32 t[EC_MAX];
    if (!mont_init(&c->p, small ? P256_P : P384_P, nb) || !mont_init(&c->n, small ? P256_N : P384_N, nb)) return NULL;
    c->len = c->p.len; c->bytes = nb;
    bn_from_bytes(t, c->len, small ? P256_B : P384_B, nb);   fe_in(c, c->b, t);
    bn_from_bytes(t, c->len, small ? P256_GX : P384_GX, nb); fe_in(c, c->gx, t);
    bn_from_bytes(t, c->len, small ? P256_GY : P384_GY, nb); fe_in(c, c->gy, t);
    for (int i = 0; i < c->len; i++) t[i] = 0;
    t[0] = 1; fe_in(c, c->one, t);
    c->ready = true;
    return c;
}

/* y^2 == x^3 - 3x + b, all in Montgomery form */
static bool ec_on_curve(const curve_t *c, const u32 *x, const u32 *y) {
    u32 l[EC_MAX], r[EC_MAX], t[EC_MAX];
    fe_mul(c, l, y, y);
    fe_mul(c, r, x, x); fe_mul(c, r, r, x);
    fe_add(c, t, x, x); fe_add(c, t, t, x);
    fe_sub(c, r, r, t);
    fe_add(c, r, r, c->b);
    return bn_cmp(l, r, c->len) == 0;
}

static void ec_dbl(const curve_t *c, ecpt_t *r, const ecpt_t *p) {
    u32 delta[EC_MAX], gamma[EC_MAX], beta[EC_MAX], alpha[EC_MAX], t1[EC_MAX], t2[EC_MAX];
    fe_mul(c, delta, p->z, p->z);
    fe_mul(c, gamma, p->y, p->y);
    fe_mul(c, beta, p->x, gamma);
    fe_sub(c, t1, p->x, delta);
    fe_add(c, t2, p->x, delta);
    fe_mul(c, t1, t1, t2);
    fe_add(c, alpha, t1, t1); fe_add(c, alpha, alpha, t1);       /* 3 (x - delta)(x + delta) */
    fe_add(c, t1, p->y, p->z);                                   /* z3 = (y + z)^2 - gamma - delta */
    fe_mul(c, t1, t1, t1);
    fe_sub(c, t1, t1, gamma);
    fe_sub(c, t1, t1, delta);
    fe_add(c, t2, beta, beta); fe_add(c, t2, t2, t2);            /* 4 beta */
    fe_set(c, r->z, t1);
    fe_mul(c, t1, alpha, alpha);                                 /* x3 = alpha^2 - 8 beta */
    fe_sub(c, t1, t1, t2); fe_sub(c, t1, t1, t2);
    fe_set(c, r->x, t1);
    fe_sub(c, t2, t2, r->x);                                     /* y3 = alpha (4 beta - x3) - 8 gamma^2 */
    fe_mul(c, t2, alpha, t2);
    fe_mul(c, gamma, gamma, gamma);
    fe_add(c, gamma, gamma, gamma); fe_add(c, gamma, gamma, gamma); fe_add(c, gamma, gamma, gamma);
    fe_sub(c, r->y, t2, gamma);
}

static void ec_add(const curve_t *c, ecpt_t *r, const ecpt_t *p, const ecpt_t *q) {
    if (bn_is_zero(p->z, c->len)) { *r = *q; return; }
    if (bn_is_zero(q->z, c->len)) { *r = *p; return; }
    u32 z1z1[EC_MAX], z2z2[EC_MAX], u1[EC_MAX], u2[EC_MAX], s1[EC_MAX], s2[EC_MAX], h[EC_MAX], rr[EC_MAX], hh[EC_MAX], hhh[EC_MAX], v[EC_MAX];
    fe_mul(c, z1z1, p->z, p->z);
    fe_mul(c, z2z2, q->z, q->z);
    fe_mul(c, u1, p->x, z2z2);
    fe_mul(c, u2, q->x, z1z1);
    fe_mul(c, s1, p->y, q->z); fe_mul(c, s1, s1, z2z2);
    fe_mul(c, s2, q->y, p->z); fe_mul(c, s2, s2, z1z1);
    fe_sub(c, h, u2, u1);
    fe_sub(c, rr, s2, s1);
    if (bn_is_zero(h, c->len)) {
        if (bn_is_zero(rr, c->len)) { ecpt_t t = *p; ec_dbl(c, r, &t); }
        else zero(r, sizeof *r);
        return;
    }
    fe_mul(c, hh, h, h);
    fe_mul(c, hhh, hh, h);
    fe_mul(c, v, u1, hh);
    ecpt_t o;
    fe_mul(c, o.x, rr, rr);
    fe_sub(c, o.x, o.x, hhh);
    fe_sub(c, o.x, o.x, v); fe_sub(c, o.x, o.x, v);
    fe_sub(c, v, v, o.x);
    fe_mul(c, v, rr, v);
    fe_mul(c, s1, s1, hhh);
    fe_sub(c, o.y, v, s1);
    fe_mul(c, o.z, p->z, q->z);
    fe_mul(c, o.z, o.z, h);
    *r = o;
}

static bool ecdsa_verify(const pki_key_t *key, const u8 *digest, u32 dlen, const u8 *r_b, u32 r_len, const u8 *s_b, u32 s_len) {
    curve_t *c = curve_get(key->kind);
    if (!c) return false;
    int L = c->len;
    u32 nb = c->bytes;
    if (key->alen != 1 + 2 * nb || key->a[0] != 4) return false;
    u32 r[EC_MAX], s[EC_MAX], e[EC_MAX], w[EC_MAX], u1[EC_MAX], u2[EC_MAX], t[EC_MAX];
    if (!bn_from_bytes(r, L, r_b, r_len) || !bn_from_bytes(s, L, s_b, s_len)) return false;
    if (bn_is_zero(r, L) || bn_is_zero(s, L) || bn_cmp(r, c->n.n, L) >= 0 || bn_cmp(s, c->n.n, L) >= 0) return false;
    ecpt_t Q, G, GQ, R;
    if (!bn_from_bytes(t, L, key->a + 1, nb) || bn_cmp(t, c->p.n, L) >= 0) return false;
    fe_in(c, Q.x, t);
    if (!bn_from_bytes(t, L, key->a + 1 + nb, nb) || bn_cmp(t, c->p.n, L) >= 0) return false;
    fe_in(c, Q.y, t);
    fe_set(c, Q.z, c->one);
    if (!ec_on_curve(c, Q.x, Q.y)) return false;
    fe_set(c, G.x, c->gx); fe_set(c, G.y, c->gy); fe_set(c, G.z, c->one);

    if (dlen > nb) dlen = nb;                                    /* the leftmost bits of the digest */
    bn_from_bytes(e, L, digest, dlen);
    if (bn_cmp(e, c->n.n, L) >= 0) bn_sub(e, e, c->n.n, L);
    u8 nm2[48];                                                  /* w = s^(n-2) = 1/s mod n */
    for (int i = 0; i < L; i++) t[i] = 0;
    t[0] = 2;
    bn_sub(t, c->n.n, t, L);
    bn_to_bytes(t, L, nm2, nb);
    mont_exp(&c->n, w, s, nm2, nb);
    mont_mul(&c->n, t, e, c->n.rr); mont_mul(&c->n, u1, t, w);
    mont_mul(&c->n, t, r, c->n.rr); mont_mul(&c->n, u2, t, w);

    ec_add(c, &GQ, &G, &Q);
    zero(&R, sizeof R);
    for (int i = L * 32 - 1; i >= 0; i--) {
        ecpt_t d = R;
        ec_dbl(c, &R, &d);
        u32 b1 = (u1[i / 32] >> (i % 32)) & 1, b2 = (u2[i / 32] >> (i % 32)) & 1;
        if (b1 || b2) { d = R; ec_add(c, &R, &d, b1 && b2 ? &GQ : b1 ? &G : &Q); }
    }
    if (bn_is_zero(R.z, L)) return false;
    u8 pm2[48];                                                  /* x = X / Z^2 */
    u32 zi[EC_MAX], one[EC_MAX], zn[EC_MAX];
    for (int i = 0; i < L; i++) { t[i] = 0; one[i] = 0; }
    t[0] = 2; one[0] = 1;
    bn_sub(t, c->p.n, t, L);
    bn_to_bytes(t, L, pm2, nb);
    mont_mul(&c->p, zn, R.z, one);                               /* z out of Montgomery form */
    mont_exp(&c->p, zi, zn, pm2, nb);                            /* 1/z, ordinary */
    fe_in(c, zi, zi);
    fe_mul(c, zi, zi, zi);                                       /* 1/z^2, Montgomery */
    fe_mul(c, t, R.x, zi);
    mont_mul(&c->p, t, t, one);                                  /* x, ordinary */
    if (bn_cmp(t, c->n.n, L) >= 0) bn_sub(t, t, c->n.n, L);
    return bn_cmp(t, r, L) == 0;
}

/* ── DER ─────────────────────────────────────────────────────────── */

typedef struct { const u8 *p, *end; } der_t;

/* Next element: its tag, its contents and where the whole element started. */
static bool der_next(der_t *d, u8 *tag, const u8 **val, u32 *len, const u8 **whole) {
    const u8 *p = d->p;
    if (d->end - p < 2) return false;
    if (whole) *whole = p;
    *tag = *p++;
    u32 l = *p++;
    if (l & 0x80) {
        u32 nb = l & 0x7f;
        if (nb < 1 || nb > 3 || (u32)(d->end - p) < nb) return false;
        l = 0;
        while (nb--) l = (l << 8) | *p++;
    }
    if ((u32)(d->end - p) < l) return false;
    *val = p; *len = l;
    d->p = p + l;
    return true;
}

static bool oid_is(const u8 *v, u32 l, const u8 *oid, u32 ol) { return l == ol && same(v, oid, l); }

static const u8 OID_RSA[]      = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01 };
static const u8 OID_RSA_256[]  = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0B };
static const u8 OID_RSA_384[]  = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0C };
static const u8 OID_RSA_512[]  = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0D };
static const u8 OID_EC[]       = { 0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01 };
static const u8 OID_P256[]     = { 0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07 };
static const u8 OID_P384[]     = { 0x2B,0x81,0x04,0x00,0x22 };
static const u8 OID_EC_256[]   = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x02 };
static const u8 OID_EC_384[]   = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x03 };
static const u8 OID_EC_512[]   = { 0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x04 };
static const u8 OID_SAN[]      = { 0x55,0x1D,0x11 };
static const u8 OID_BC[]       = { 0x55,0x1D,0x13 };

#define SIG_RSA 1
#define SIG_EC  2

typedef struct {
    const u8 *tbs;     u32 tbs_len;          /* the signed part, header included */
    const u8 *issuer;  u32 issuer_len;
    const u8 *subject; u32 subject_len;
    u64 not_before, not_after;
    pki_key_t key;
    int sig_kind, sig_hash;
    const u8 *sig;     u32 sig_len;
    const u8 *san;     u32 san_len;          /* contents of the GeneralNames sequence */
    bool is_ca;
} cert_t;

static u32 two(const u8 *p) { return (u32)(p[0] - '0') * 10 + (u32)(p[1] - '0'); }

/* UTCTime / GeneralizedTime -> seconds since 1970. */
static bool der_time(u8 tag, const u8 *v, u32 l, u64 *out) {
    u32 year;
    if (tag == 0x17 && l >= 13) { year = two(v); year += year < 50 ? 2000 : 1900; v += 2; }
    else if (tag == 0x18 && l >= 15) { year = two(v) * 100 + two(v + 2); v += 4; }
    else return false;
    for (int i = 0; i < 10; i++) if (v[i] < '0' || v[i] > '9') return false;
    u32 mon = two(v), day = two(v + 2), hh = two(v + 4), mm = two(v + 6), ss = two(v + 8);
    if (mon < 1 || mon > 12 || day < 1 || day > 31 || year < 1970) return false;
    /* days from 1970-01-01 (civil calendar) */
    u32 y = year - (mon <= 2);
    u32 era = y / 400, yoe = y - era * 400;
    u32 doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    u64 days = (u64)era * 146097 + doe - 719468;
    *out = days * 86400 + hh * 3600 + mm * 60 + ss;
    return true;
}

static bool cert_parse(const u8 *der, u32 len, cert_t *c) {
    der_t top = { der, der + len }, cert, tbs, d;
    u8 tag; const u8 *v, *whole; u32 l;
    zero(c, sizeof *c);
    if (!der_next(&top, &tag, &v, &l, NULL) || tag != 0x30) return false;
    cert.p = v; cert.end = v + l;
    if (!der_next(&cert, &tag, &v, &l, &whole) || tag != 0x30) return false;
    c->tbs = whole; c->tbs_len = (u32)(v + l - whole);
    tbs.p = v; tbs.end = v + l;

    /* signatureAlgorithm, signatureValue */
    if (!der_next(&cert, &tag, &v, &l, NULL) || tag != 0x30) return false;
    d.p = v; d.end = v + l;
    if (!der_next(&d, &tag, &v, &l, NULL) || tag != 0x06) return false;
    if (oid_is(v, l, OID_RSA_256, 9))      { c->sig_kind = SIG_RSA; c->sig_hash = 256; }
    else if (oid_is(v, l, OID_RSA_384, 9)) { c->sig_kind = SIG_RSA; c->sig_hash = 384; }
    else if (oid_is(v, l, OID_RSA_512, 9)) { c->sig_kind = SIG_RSA; c->sig_hash = 512; }
    else if (oid_is(v, l, OID_EC_256, 8))  { c->sig_kind = SIG_EC;  c->sig_hash = 256; }
    else if (oid_is(v, l, OID_EC_384, 8))  { c->sig_kind = SIG_EC;  c->sig_hash = 384; }
    else if (oid_is(v, l, OID_EC_512, 8))  { c->sig_kind = SIG_EC;  c->sig_hash = 512; }
    if (!der_next(&cert, &tag, &v, &l, NULL) || tag != 0x03 || l < 2 || v[0] != 0) return false;
    c->sig = v + 1; c->sig_len = l - 1;

    /* tbsCertificate */
    if (!der_next(&tbs, &tag, &v, &l, NULL)) return false;
    if (tag == 0xA0 && !der_next(&tbs, &tag, &v, &l, NULL)) return false;       /* [0] version, then serial */
    if (tag != 0x02) return false;
    if (!der_next(&tbs, &tag, &v, &l, NULL) || tag != 0x30) return false;        /* signature algorithm again */
    if (!der_next(&tbs, &tag, &v, &l, &whole) || tag != 0x30) return false;
    c->issuer = whole; c->issuer_len = (u32)(v + l - whole);
    if (!der_next(&tbs, &tag, &v, &l, NULL) || tag != 0x30) return false;        /* validity */
    d.p = v; d.end = v + l;
    if (!der_next(&d, &tag, &v, &l, NULL) || !der_time(tag, v, l, &c->not_before)) return false;
    if (!der_next(&d, &tag, &v, &l, NULL) || !der_time(tag, v, l, &c->not_after)) return false;
    if (!der_next(&tbs, &tag, &v, &l, &whole) || tag != 0x30) return false;
    c->subject = whole; c->subject_len = (u32)(v + l - whole);

    /* subjectPublicKeyInfo */
    if (!der_next(&tbs, &tag, &v, &l, NULL) || tag != 0x30) return false;
    {
        der_t spki = { v, v + l }, alg;
        const u8 *kv; u32 kl;
        if (!der_next(&spki, &tag, &v, &l, NULL) || tag != 0x30) return false;
        alg.p = v; alg.end = v + l;
        if (!der_next(&alg, &tag, &v, &l, NULL) || tag != 0x06) return false;
        bool rsa = oid_is(v, l, OID_RSA, 9), ec = oid_is(v, l, OID_EC, 7);
        if (ec) {
            if (!der_next(&alg, &tag, &v, &l, NULL) || tag != 0x06) return false;
            if (oid_is(v, l, OID_P256, 8)) c->key.kind = PKI_KEY_P256;
            else if (oid_is(v, l, OID_P384, 5)) c->key.kind = PKI_KEY_P384;
        }
        if (!der_next(&spki, &tag, &kv, &kl, NULL) || tag != 0x03 || kl < 2 || kv[0] != 0) return false;
        kv++; kl--;
        if (rsa) {
            der_t k = { kv, kv + kl };
            if (!der_next(&k, &tag, &v, &l, NULL) || tag != 0x30) return false;
            k.p = v; k.end = v + l;
            if (!der_next(&k, &tag, &v, &l, NULL) || tag != 0x02) return false;
            while (l && !*v) { v++; l--; }
            if (!l || l > sizeof c->key.a) return false;
            cpy(c->key.a, v, l); c->key.alen = l;
            if (!der_next(&k, &tag, &v, &l, NULL) || tag != 0x02) return false;
            while (l && !*v) { v++; l--; }
            if (!l || l > sizeof c->key.e) return false;
            cpy(c->key.e, v, l); c->key.elen = l;
            c->key.kind = PKI_KEY_RSA;
        } else if (c->key.kind) {
            if (kl > sizeof c->key.a) return false;
            cpy(c->key.a, kv, kl); c->key.alen = kl;
        }                                                        /* any other key: kind stays 0, nothing verifies with it */
    }

    /* extensions: the names it is for, and whether it may sign other certificates */
    while (der_next(&tbs, &tag, &v, &l, NULL)) {
        if (tag != 0xA3) continue;
        der_t exts = { v, v + l }, ext;
        if (!der_next(&exts, &tag, &v, &l, NULL) || tag != 0x30) return false;
        exts.p = v; exts.end = v + l;
        while (der_next(&exts, &tag, &v, &l, NULL)) {
            if (tag != 0x30) return false;
            const u8 *ov, *xv; u32 ol, xl;
            ext.p = v; ext.end = v + l;
            if (!der_next(&ext, &tag, &ov, &ol, NULL) || tag != 0x06) return false;
            if (!der_next(&ext, &tag, &xv, &xl, NULL)) return false;
            if (tag == 0x01 && !der_next(&ext, &tag, &xv, &xl, NULL)) return false;   /* critical flag */
            if (tag != 0x04) return false;
            der_t in = { xv, xv + xl };
            if (oid_is(ov, ol, OID_SAN, 3)) {
                if (!der_next(&in, &tag, &v, &l, NULL) || tag != 0x30) return false;
                c->san = v; c->san_len = l;
            } else if (oid_is(ov, ol, OID_BC, 3)) {
                if (!der_next(&in, &tag, &v, &l, NULL) || tag != 0x30) return false;
                in.p = v; in.end = v + l;
                if (der_next(&in, &tag, &v, &l, NULL) && tag == 0x01 && l == 1 && v[0]) c->is_ca = true;
            }
        }
    }
    return true;
}

bool pki_cert_key(const u8 *der, u32 len, pki_key_t *key) {
    cert_t c;
    if (!cert_parse(der, len, &c) || !c.key.kind) return false;
    *key = c.key;
    return true;
}

/* An ECDSA signature is SEQUENCE { INTEGER r, INTEGER s }. */
static bool ecdsa_verify_der(const pki_key_t *key, const u8 *digest, u32 dlen, const u8 *sig, u32 sig_len) {
    der_t d = { sig, sig + sig_len };
    u8 tag; const u8 *v, *r, *s; u32 l, rl, sl;
    if (!der_next(&d, &tag, &v, &l, NULL) || tag != 0x30) return false;
    d.p = v; d.end = v + l;
    if (!der_next(&d, &tag, &r, &rl, NULL) || tag != 0x02) return false;
    if (!der_next(&d, &tag, &s, &sl, NULL) || tag != 0x02) return false;
    return ecdsa_verify(key, digest, dlen, r, rl, s, sl);
}

/* Is c signed by the holder of key? */
static bool cert_signed_by(const cert_t *c, const pki_key_t *key) {
    u8 digest[64];
    if (!c->sig_kind) return false;
    u32 dl = do_hash(c->sig_hash, c->tbs, c->tbs_len, digest);
    if (c->sig_kind == SIG_RSA) return key->kind == PKI_KEY_RSA && rsa_pkcs1_verify(key, c->sig_hash, digest, dl, c->sig, c->sig_len);
    return (key->kind == PKI_KEY_P256 || key->kind == PKI_KEY_P384) && ecdsa_verify_der(key, digest, dl, c->sig, c->sig_len);
}

static char lc(char ch) { return (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }

/* One dNSName against the host: exact, or "*.example.com" for exactly one label. */
static bool name_matches(const u8 *pat, u32 pl, const char *host) {
    u32 hl = 0;
    while (host[hl]) hl++;
    if (pl > 2 && pat[0] == '*' && pat[1] == '.') {
        u32 dot = 0;
        while (dot < hl && host[dot] != '.') dot++;
        if (dot == 0 || dot >= hl) return false;
        pat++; pl--;                                             /* ".example.com" */
        if (hl - dot != pl) return false;
        for (u32 i = 0; i < pl; i++) if (lc((char)pat[i]) != lc(host[dot + i])) return false;
        /* a wildcard never covers a whole registry ("*.com") */
        u32 dots = 0;
        for (u32 i = 0; i < pl; i++) if (pat[i] == '.') dots++;
        return dots >= 2;
    }
    if (pl != hl) return false;
    for (u32 i = 0; i < pl; i++) if (lc((char)pat[i]) != lc(host[i])) return false;
    return true;
}

static bool cert_names_host(const cert_t *c, const char *host) {
    der_t d = { c->san, c->san + c->san_len };
    u8 tag; const u8 *v; u32 l;
    if (!c->san) return false;
    /* a dotted IPv4 address is matched against iPAddress entries */
    u8 ip[4]; int part = 0; u32 acc = 0; bool is_ip = true, digit = false;
    for (const char *h = host; ; h++) {
        if (*h >= '0' && *h <= '9') { acc = acc * 10 + (u32)(*h - '0'); digit = true; if (acc > 255) { is_ip = false; break; } }
        else if ((*h == '.' || !*h) && digit && part < 4) { ip[part++] = (u8)acc; acc = 0; digit = false; if (!*h) break; }
        else { is_ip = false; break; }
    }
    if (part != 4) is_ip = false;
    while (der_next(&d, &tag, &v, &l, NULL)) {
        if (is_ip) { if (tag == 0x87 && l == 4 && same(v, ip, 4)) return true; }
        else if (tag == 0x82 && name_matches(v, l, host)) return true;
    }
    return false;
}

static bool in_dates(const cert_t *c, u64 now) {
    if (!now) return true;
    /* a day of slack: the machine clock may be local time, not UTC */
    return now + 86400 >= c->not_before && now <= c->not_after + 86400;
}

int pki_verify_chain(const u8 *const *der, const u32 *len, int n, const char *host, u64 now,
                     pki_key_t *key, const char **why) {
    static cert_t leaf, cur, cand;       /* three of these are 2 KB: off the stack; callers hold the network lock */
    const char *dummy;
    if (!why) why = &dummy;
    if (n < 1 || !cert_parse(der[0], len[0], &leaf)) { *why = "the certificate could not be read"; return -1; }
    if (!leaf.key.kind) { *why = "the certificate uses a key type CareOS does not know"; return -1; }
    if (key) *key = leaf.key;
    if (!cert_names_host(&leaf, host)) { *why = "the certificate is for a different site"; return -1; }
    if (now && now > leaf.not_after + 86400) { *why = "the certificate has expired"; return -1; }
    if (now && now + 86400 < leaf.not_before) { *why = "the certificate is not valid yet"; return -1; }

    u32 used = 1;                        /* bit i: der[i] is already in the path */
    cur = leaf;
    for (int depth = 0; depth < 8; depth++) {
        /* signed by one of our roots? */
        for (u32 off = 0; off + 2 <= pki_roots_len; ) {
            u32 rl = ((u32)pki_roots[off] << 8) | pki_roots[off + 1];
            const u8 *rd = pki_roots + off + 2;
            off += 2 + rl;
            if (off > pki_roots_len) break;
            if (!cert_parse(rd, rl, &cand)) continue;
            if (cand.subject_len != cur.issuer_len || !same(cand.subject, cur.issuer, cur.issuer_len)) continue;
            if (!in_dates(&cand, now)) continue;
            if (cert_signed_by(&cur, &cand.key)) return 0;
        }
        /* otherwise by one of the certificates the server sent along */
        int next = -1;
        for (int i = 1; i < n && i < 32; i++) {
            if (used & (1u << i)) continue;
            if (!cert_parse(der[i], len[i], &cand)) continue;
            if (cand.subject_len != cur.issuer_len || !same(cand.subject, cur.issuer, cur.issuer_len)) continue;
            if (!cand.is_ca || !in_dates(&cand, now)) continue;
            if (!cert_signed_by(&cur, &cand.key)) continue;
            next = i;
            break;
        }
        if (next < 0) break;
        used |= 1u << next;
        cur = cand;
    }
    *why = "the certificate was not issued by an authority CareOS trusts";
    return -1;
}

bool pki_verify_tls13(const pki_key_t *key, u16 alg, const u8 *msg, u32 msg_len, const u8 *sig, u32 sig_len) {
    u8 digest[64];
    switch (alg) {
    case 0x0403: if (key->kind != PKI_KEY_P256) return false; sha256(msg, msg_len, digest); return ecdsa_verify_der(key, digest, 32, sig, sig_len);
    case 0x0503: if (key->kind != PKI_KEY_P384) return false; sha384(msg, msg_len, digest); return ecdsa_verify_der(key, digest, 48, sig, sig_len);
    case 0x0804: if (key->kind != PKI_KEY_RSA) return false; sha256(msg, msg_len, digest); return rsa_pss_verify(key, 256, digest, 32, sig, sig_len);
    case 0x0805: if (key->kind != PKI_KEY_RSA) return false; sha384(msg, msg_len, digest); return rsa_pss_verify(key, 384, digest, 48, sig, sig_len);
    case 0x0806: if (key->kind != PKI_KEY_RSA) return false; sha512(msg, msg_len, digest); return rsa_pss_verify(key, 512, digest, 64, sig, sig_len);
    default: return false;
    }
}
