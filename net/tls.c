/* net/tls.c -- TLS 1.3 client (RFC 8446) and HTTP/1.1 over kept connections
 * Cipher suite: TLS_AES_128_GCM_SHA256
 * Key exchange: x25519
 * Certificates: checked against the roots in net/pki_roots.c (net/pki.c)
 */
#include "kernel.h"
#include "pki.h"

/* ── crypto forward declarations ─────────────────────────────────── */
void sha256(const u8 *data, u32 len, u8 *out);
void hmac_sha256(const u8 *key, u32 klen, const u8 *msg, u32 mlen, u8 *out);
void hkdf_extract(const u8 *salt, u32 slen, const u8 *ikm, u32 ikm_len, u8 *prk);
void hkdf_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *out, u32 olen);
void x25519(u8 *out, const u8 *scalar, const u8 *point);
void aes128_init(void *ctx, const u8 *key);
void aes128_gcm_encrypt(const void *ctx, const u8 *iv,
                        const u8 *aad, u32 aad_len,
                        const u8 *plain, u32 plen, u8 *cipher, u8 *tag);
int  aes128_gcm_decrypt(const void *ctx, const u8 *iv,
                        const u8 *aad, u32 aad_len,
                        const u8 *cipher, u32 clen, u8 *plain, const u8 *tag);

/* ── constants ───────────────────────────────────────────────────── */
#define TLS_RECORD_MAX    16384
#define TLS_BUF_SZ        (TLS_RECORD_MAX + 256)

/* Record content types */
#define TLS_CHANGE_CIPHER 20
#define TLS_ALERT         21
#define TLS_HANDSHAKE     22
#define TLS_APPDATA       23

/* Handshake types */
#define HS_CLIENT_HELLO    1
#define HS_SERVER_HELLO    2
#define HS_ENCRYPTED_EXT   8
#define HS_CERTIFICATE    11
#define HS_CERT_VERIFY    15
#define HS_FINISHED       20

/* Extensions */
#define EXT_SERVER_NAME       0x0000
#define EXT_SUPPORTED_GROUPS  0x000a
#define EXT_SIG_ALGS          0x000d
#define EXT_KEY_SHARE         0x0033
#define EXT_SUPPORTED_VER     0x002b
#define EXT_PSK_MODES         0x002d

/* ── TLS session state ───────────────────────────────────────────── */
typedef struct {
    int      fd;
    u8       client_random[32];
    u8       server_random[32];
    u8       my_priv[32];
    u8       my_pub[32];
    u8       handshake_secret[32];
    u8       master_secret[32];
    u8       client_hs_secret[32];
    u8       server_hs_secret[32];
    u8       client_ap_secret[32];
    u8       server_ap_secret[32];
    u8       client_hs_key[16];
    u8       client_hs_iv[12];
    u8       server_hs_key[16];
    u8       server_hs_iv[12];
    u8       client_ap_key[16];
    u8       client_ap_iv[12];
    u8       server_ap_key[16];
    u8       server_ap_iv[12];
    u8       hs_hash[32];       /* running hash of handshake messages */
    /* running SHA-256 state via transcript buffer */
    u8      *hs_transcript;
    u32      hs_transcript_len;
    u32      hs_transcript_cap;
    u64      send_seq;
    u64      recv_seq;
    bool     handshake_done;
} tls_ctx_t;

/* ── RNG ─────────────────────────────────────────────────────────────
 * A SHA-256 pool stirred on every call with the cycle counter (sampled around
 * loops of data-dependent length), the millisecond timer, the clock and, where
 * the processor has it, RDRAND. The old generator was a counter seeded from
 * the timer, which made the handshake's secret key guessable. */
static u64 tls_tsc(void) { u32 lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static void tls_rand(u8 *buf, u32 n) {
    static u8 pool[32];
    static u32 calls;
    static int has_rdrand = -1;
    if (has_rdrand < 0) {
        u32 a, b, c, d;
        __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        has_rdrand = (c >> 30) & 1;
    }
    struct { u8 pool[32]; u64 tsc[16]; u64 hw[4]; u32 ms, calls; rtc_time_t rtc; } in;
    kmemset(&in, 0, sizeof in);
    kmemcpy(in.pool, pool, 32);
    volatile u32 spin = 0;
    for (int i = 0; i < 16; i++) {
        in.tsc[i] = tls_tsc();
        for (u32 k = (u32)(in.tsc[i] & 63) + 8; k; k--) spin += k;
    }
    if (has_rdrand)
        for (int i = 0; i < 4; i++) {
            u64 v = 0; u8 ok = 0;
            __asm__ volatile ("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
            if (ok) in.hw[i] = v;
        }
    in.ms = timer_ms(); in.calls = ++calls;
    rtc_read(&in.rtc);
    sha256((const u8 *)&in, sizeof in, pool);
    u8 seed[36], block[32];
    kmemcpy(seed, pool, 32);
    for (u32 off = 0, ctr = 1; off < n; off += 32, ctr++) {
        seed[32] = (u8)ctr; seed[33] = (u8)(ctr >> 8); seed[34] = 'o'; seed[35] = 'u';
        sha256(seed, 36, block);
        kmemcpy(buf + off, block, n - off < 32 ? n - off : 32);
    }
    seed[32] = 0; seed[33] = 0; seed[34] = 'n'; seed[35] = 'x';     /* move on: output never reveals the pool */
    sha256(seed, 36, pool);
    kmemset(&in, 0, sizeof in);
}

/* Unpredictable bytes for the rest of the system (crypto.getRandomValues). */
void net_random(u8 *buf, u32 n) { tls_rand(buf, n); }

/* ── TCP send/recv wrappers ──────────────────────────────────────── */
static int tls_tcp_send(int fd, const u8 *buf, u32 len) {
    return sock_send(fd, buf, len);
}

static int tls_tcp_recv(int fd, u8 *buf, u32 maxlen) {
    return sock_recv(fd, buf, maxlen);
}

static int tls_tcp_read_exact(int fd, u8 *buf, u32 want) {
    u32 got = 0;
    while (got < want) {
        int n = tls_tcp_recv(fd, buf + got, want - got);
        if (n <= 0) return -1;
        got += (u32)n;
    }
    return (int)got;
}

/* ── Write helpers ───────────────────────────────────────────────── */
static void w1(u8 *p, int *off, u8 v)  { p[(*off)++]=v; }
static void w2(u8 *p, int *off, u16 v) { p[(*off)++]=(u8)(v>>8); p[(*off)++]=(u8)v; }
static void w3(u8 *p, int *off, u32 v) { p[(*off)++]=(u8)(v>>16); p[(*off)++]=(u8)(v>>8); p[(*off)++]=(u8)v; }
static void wb(u8 *p, int *off, const u8 *src, u32 n) { kmemcpy(p+*off,src,n); *off+=(int)n; }
static u16 r2(const u8 *p) { return ((u16)p[0]<<8)|p[1]; }
static u32 r3(const u8 *p) { return ((u32)p[0]<<16)|((u32)p[1]<<8)|p[2]; }

/* ── Transcript hash ─────────────────────────────────────────────── */
static void transcript_add(tls_ctx_t *c, const u8 *data, u32 len) {
    if (c->hs_transcript_len + len > c->hs_transcript_cap) {
        u32 newcap = c->hs_transcript_cap + len + 4096;
        u8 *nb = (u8*)kmalloc(newcap);
        if (!nb) return;
        kmemcpy(nb, c->hs_transcript, c->hs_transcript_len);
        kfree(c->hs_transcript);
        c->hs_transcript = nb;
        c->hs_transcript_cap = newcap;
    }
    kmemcpy(c->hs_transcript + c->hs_transcript_len, data, len);
    c->hs_transcript_len += len;
}

static void transcript_hash(tls_ctx_t *c, u8 *out) {
    sha256(c->hs_transcript, c->hs_transcript_len, out);
}

/* ── TLS record send ─────────────────────────────────────────────── */
static int record_send_raw(tls_ctx_t *c, u8 type, const u8 *data, u32 len) {
    /* Send the header + body as ONE TCP segment. Splitting the 5-byte record
     * header into its own tiny segment makes the ClientHello arrive fragmented,
     * which some servers / CDN edges silently drop (they ACK it but never send
     * a ServerHello). Coalescing matches what real clients do. */
    u8 *rec = (u8*)kmalloc(5 + len);
    if (!rec) return -1;
    rec[0]=type; rec[1]=0x03; rec[2]=0x03;
    rec[3]=(u8)(len>>8); rec[4]=(u8)len;
    kmemcpy(rec + 5, data, len);
    int r = tls_tcp_send(c->fd, rec, 5 + len);
    kfree(rec);
    return r < 0 ? -1 : 0;
}

/* Send encrypted record (after handshake keys are available) */
static int record_send_enc(tls_ctx_t *c, u8 inner_type,
                           const u8 *data, u32 dlen,
                           const u8 *key, const u8 *base_iv, u64 *seq) {
    /* plaintext = data || inner_type */
    u8 *plain = (u8*)kmalloc(dlen + 1);
    if (!plain) return -1;
    kmemcpy(plain, data, dlen);
    plain[dlen] = inner_type;
    u32 plen = dlen + 1;

    /* ciphertext length = plen + 16 (GCM tag) */
    u32 clen = plen + 16;

    /* build IV: base_iv XOR seq */
    u8 iv[12]; kmemcpy(iv, base_iv, 12);
    for (int i=0;i<8;i++) iv[11-i] ^= (u8)((*seq)>>(i*8));

    /* AAD = TLSCiphertext header: type=23, version=0x0303, length */
    u8 aad[5];
    aad[0]=TLS_APPDATA; aad[1]=0x03; aad[2]=0x03;
    aad[3]=(u8)(clen>>8); aad[4]=(u8)clen;

    u8 *cipher = (u8*)kmalloc(clen);
    if (!cipher) { kfree(plain); return -1; }

    /* AES context */
    u8 actx[256]; /* aes128_ctx_t is ~176 bytes */
    aes128_init(actx, key);
    aes128_gcm_encrypt(actx, iv, aad, 5, plain, plen,
                       cipher, cipher + plen);

    /* send record header + ciphertext as one segment (see record_send_raw) */
    u8 *rec = (u8*)kmalloc(5 + clen);
    if (rec) {
        rec[0]=TLS_APPDATA; rec[1]=0x03; rec[2]=0x03;
        rec[3]=(u8)(clen>>8); rec[4]=(u8)clen;
        kmemcpy(rec + 5, cipher, clen);
        tls_tcp_send(c->fd, rec, 5 + clen);
        kfree(rec);
    }

    (*seq)++;
    kfree(plain); kfree(cipher);
    return 0;
}

/* ── TLS record receive ──────────────────────────────────────────── */
static int record_recv(tls_ctx_t *c, u8 *type_out,
                       u8 *buf, u32 maxlen) {
    u8 hdr[5];
    int n = tls_tcp_read_exact(c->fd, hdr, 5);
    if (n < 5) return -1;
    *type_out = hdr[0];
    u32 rlen = r2(hdr+3);
    if (rlen > maxlen) return -1;
    n = tls_tcp_read_exact(c->fd, buf, rlen);
    if ((u32)n < rlen) return -1;
    return (int)rlen;
}

/* Receive and decrypt a record */
static int record_recv_dec(tls_ctx_t *c, u8 *inner_type_out,
                            u8 *plain, u32 maxlen,
                            const u8 *key, const u8 *base_iv, u64 *seq) {
    u8 type; u8 *cipher;
    u8 hdr[5];
    int n = tls_tcp_read_exact(c->fd, hdr, 5);
    if (n < 5) return -1;
    type = hdr[0];
    u32 rlen = r2(hdr+3);
    if (rlen == 0 || rlen > TLS_BUF_SZ) return -1;

    cipher = (u8*)kmalloc(rlen);
    if (!cipher) return -1;
    n = tls_tcp_read_exact(c->fd, cipher, rlen);
    if ((u32)n < rlen) { kfree(cipher); return -1; }

    /* Skip ChangeCipherSpec FIRST -- it is a plaintext 1-byte record (rlen=1),
     * so the encrypted-record length check below would otherwise reject it and
     * kill the handshake. It does not advance the record sequence number. */
    if (type == TLS_CHANGE_CIPHER) {
        kfree(cipher);
        return record_recv_dec(c, inner_type_out, plain, maxlen, key, base_iv, seq);
    }
    if (type != TLS_APPDATA) { kfree(cipher); return -1; }  /* alert etc. */
    if (rlen < 17) { kfree(cipher); return -1; }            /* need 1 byte + 16-byte tag */

    u8 iv[12]; kmemcpy(iv, base_iv, 12);
    for (int i=0;i<8;i++) iv[11-i]^=(u8)((*seq)>>(i*8));

    u8 aad[5]; kmemcpy(aad, hdr, 5);

    u32 plen = rlen - 16;
    if (plen > maxlen+1) { kfree(cipher); return -1; }

    u8 actx[256];
    aes128_init(actx, key);
    int ok = aes128_gcm_decrypt(actx, iv, aad, 5,
                                 cipher, plen, plain, cipher+plen);
    kfree(cipher);
    if (ok != 0) return -2;  /* auth failure */

    (*seq)++;
    /* Strip TLS 1.3 zero padding; the inner content type is the last non-zero
     * byte, and the content is everything before it. */
    while (plen > 0 && plain[plen-1] == 0) plen--;
    if (plen == 0) { *inner_type_out = 0; return 0; }
    *inner_type_out = plain[plen-1];
    return (int)(plen - 1);
}

/* ── Key derivation helpers (TLS 1.3 RFC 8446 §7.1) ─────────────── */
static void hkdf_expand_label_tls13(const u8 *secret, const char *label,
                                    const u8 *ctx, u8 ctx_len,
                                    u8 *out, u16 out_len) {
    /* HKDF-Expand-Label(secret, label, context, 32) */
    /* HkdfLabel = length(2) || label_len(1) || "tls13 " + label || ctx_len(1) || ctx */
    char full[64];
    u32 llen = kstrlen(label);
    u32 prefix_len = 6; /* "tls13 " */
    u32 full_len = prefix_len + llen;
    kmemcpy(full, "tls13 ", 6);
    kmemcpy(full+6, label, llen);

    u8 info[256]; int off=0;
    info[off++]=(u8)(out_len >> 8);
    info[off++]=(u8)out_len;
    info[off++]=(u8)full_len;
    kmemcpy(info+off, full, full_len); off+=(int)full_len;
    info[off++] = ctx_len;
    if (ctx && ctx_len) { kmemcpy(info+off, ctx, ctx_len); off += ctx_len; }
    hkdf_expand(secret, info, (u32)off, out, out_len);
}

static void derive_secret(const u8 *secret, const char *label,
                          const u8 *ctx_hash, u8 *out) {
    hkdf_expand_label_tls13(secret, label, ctx_hash, 32, out, 32);
}

static void derive_key_iv_from_secret(const u8 *secret, u8 *key16, u8 *iv12) {
    hkdf_expand_label_tls13(secret, "key", NULL, 0, key16, 16);
    hkdf_expand_label_tls13(secret, "iv",  NULL, 0, iv12,  12);
}

/* ── Send ClientHello ────────────────────────────────────────────── */
static int send_client_hello(tls_ctx_t *c, const char *hostname) {
    u8 *buf = (u8*)kmalloc(1024);
    if (!buf) return -1;
    int off=0;

    /* Generate ephemeral key pair */
    tls_rand(c->my_priv, 32);
    c->my_priv[0] &= 248; c->my_priv[31] &= 127; c->my_priv[31] |= 64;
    static const u8 basepoint[32] = {9};
    x25519(c->my_pub, c->my_priv, basepoint);

    /* client_random */
    tls_rand(c->client_random, 32);

    /* --- build ClientHello body --- */
    /* legacy version */
    w2(buf,&off, 0x0303);
    /* random */
    wb(buf,&off, c->client_random, 32);
    /* session id: 32 random bytes */
    w1(buf,&off, 32);
    u8 sess[32]; tls_rand(sess,32);
    wb(buf,&off, sess, 32);
    /* cipher suites: TLS_AES_128_GCM_SHA256 (0x1301) only */
    w2(buf,&off, 2);  /* length */
    w2(buf,&off, 0x1301);
    /* compression methods: none */
    w1(buf,&off, 1); w1(buf,&off, 0);

    /* extensions */
    int ext_len_pos = off; off+=2;
    int ext_start = off;

    /* SNI */
    u32 hostlen = kstrlen(hostname);
    w2(buf,&off, EXT_SERVER_NAME);
    w2(buf,&off, (u16)(hostlen+5));
    w2(buf,&off, (u16)(hostlen+3));
    w1(buf,&off, 0);
    w2(buf,&off, (u16)hostlen);
    wb(buf,&off, (const u8*)hostname, hostlen);

    /* supported_groups: x25519 (0x001d) */
    w2(buf,&off, EXT_SUPPORTED_GROUPS);
    w2(buf,&off, 4); w2(buf,&off, 2); w2(buf,&off, 0x001d);

    /* sig_algs: what net/pki.c can check */
    w2(buf,&off, EXT_SIG_ALGS);
    w2(buf,&off, 18); w2(buf,&off, 16);
    w2(buf,&off, 0x0403); /* ecdsa_secp256r1_sha256 */
    w2(buf,&off, 0x0503); /* ecdsa_secp384r1_sha384 */
    w2(buf,&off, 0x0804); /* rsa_pss_rsae_sha256 */
    w2(buf,&off, 0x0805); /* rsa_pss_rsae_sha384 */
    w2(buf,&off, 0x0806); /* rsa_pss_rsae_sha512 */
    w2(buf,&off, 0x0401); /* rsa_pkcs1_sha256 (certificates only) */
    w2(buf,&off, 0x0501); /* rsa_pkcs1_sha384 */
    w2(buf,&off, 0x0601); /* rsa_pkcs1_sha512 */

    /* supported_versions: TLS 1.3 (0x0304) */
    w2(buf,&off, EXT_SUPPORTED_VER);
    w2(buf,&off, 3); w1(buf,&off, 2); w2(buf,&off, 0x0304);

    /* psk_key_exchange_modes: psk_dhe_ke (1) */
    w2(buf,&off, EXT_PSK_MODES);
    w2(buf,&off, 2); w1(buf,&off, 1); w1(buf,&off, 1);

    /* key_share: x25519 */
    w2(buf,&off, EXT_KEY_SHARE);
    w2(buf,&off, 38); /* ext data len */
    w2(buf,&off, 36); /* client key share list len */
    w2(buf,&off, 0x001d); /* x25519 group */
    w2(buf,&off, 32);
    wb(buf,&off, c->my_pub, 32);

    /* fill extensions length */
    u16 ext_len = (u16)(off - ext_start);
    buf[ext_len_pos]   = (u8)(ext_len>>8);
    buf[ext_len_pos+1] = (u8)ext_len;

    /* wrap in handshake header */
    u8 *hs = (u8*)kmalloc(off+4);
    if (!hs) { kfree(buf); return -1; }
    hs[0]=HS_CLIENT_HELLO;
    { int _o=1; w3(hs,&_o,(u32)off); }
    kmemcpy(hs+4, buf, off);
    u32 hs_len = (u32)off+4;
    kfree(buf);

    transcript_add(c, hs, hs_len);
    int r = record_send_raw(c, TLS_HANDSHAKE, hs, hs_len);
    kfree(hs);
    return r;
}

/* ── Process ServerHello ─────────────────────────────────────────── */
static int process_server_hello(tls_ctx_t *c, const u8 *hs, u32 len) {
    if (len < 6) return -1;
    /* hs[0]=type, hs[1..3]=length, hs[4..5]=version */
    const u8 *p = hs + 6; /* skip type+len+version */
    kmemcpy(c->server_random, p, 32); p+=32;
    u8 sess_len=*p++; p+=sess_len;
    /* u16 cipher = */ r2(p); p+=2;
    p++; /* compression */

    /* parse extensions looking for key_share */
    u16 ext_total = r2(p); p+=2;
    const u8 *ext_end = p + ext_total;
    u8 server_pub[32]={0};
    bool got_key=false;
    while(p+4 <= ext_end){
        u16 etype=r2(p); u16 elen=r2(p+2); p+=4;
        if(etype==EXT_KEY_SHARE && elen>=36){
            /* u16 group = */ r2(p);
            /* u16 klen  = */ r2(p+2);
            kmemcpy(server_pub, p+4, 32);
            got_key=true;
        }
        p+=elen;
    }
    if(!got_key) return -1;

    /* ECDH */
    u8 shared[32];
    x25519(shared, c->my_priv, server_pub);

    /* TLS 1.3 key schedule */
    u8 zeros[32]={0};
    u8 early_secret[32];
    hkdf_extract(NULL,0, zeros,32, early_secret);

    u8 derived_secret[32];
    u8 empty_hash[32]; sha256((const u8*)"",0,empty_hash);
    derive_secret(early_secret, "derived", empty_hash, derived_secret);

    hkdf_extract(derived_secret,32, shared,32, c->handshake_secret);

    /* transcript hash up to and including ServerHello */
    transcript_add(c, hs, len);
    u8 th[32]; transcript_hash(c, th);

    derive_secret(c->handshake_secret,"c hs traffic",th, c->client_hs_secret);
    derive_secret(c->handshake_secret,"s hs traffic",th, c->server_hs_secret);

    derive_key_iv_from_secret(c->client_hs_secret, c->client_hs_key, c->client_hs_iv);
    derive_key_iv_from_secret(c->server_hs_secret, c->server_hs_key, c->server_hs_iv);
    /* The above is incorrect raw hkdf_expand — use derive_key_iv instead */
    (void)zeros;
    c->send_seq=0; c->recv_seq=0;
    return 0;
}

/* ── Derive application keys ─────────────────────────────────────── */
static void derive_app_keys(tls_ctx_t *c) {
    u8 zeros[32]={0};
    u8 empty_hash[32]; sha256((const u8*)"",0,empty_hash);
    u8 derived[32];
    derive_secret(c->handshake_secret,"derived",empty_hash,derived);

    u8 master[32];
    hkdf_extract(derived,32,zeros,32,master);
    kmemcpy(c->master_secret,master,32);

    u8 th[32]; transcript_hash(c,th);
    derive_secret(master,"c ap traffic",th,c->client_ap_secret);
    derive_secret(master,"s ap traffic",th,c->server_ap_secret);
    derive_key_iv_from_secret(c->client_ap_secret, c->client_ap_key, c->client_ap_iv);
    derive_key_iv_from_secret(c->server_ap_secret, c->server_ap_key, c->server_ap_iv);
    c->send_seq=0; c->recv_seq=0;
}

/* ── Who the server is ───────────────────────────────────────────── */

/* Human-readable reason for the most recent HTTPS failure. The browser
 * displays this so network problems can be diagnosed without a serial console. */
char g_net_diag[96] = "";
/* The host whose certificate was refused by the most recent HTTPS attempt, or
 * "". The browser shows its warning page from this. */
char g_tls_cert_host[160] = "";

/* Hosts the user chose to open although the certificate did not check out.
 * Kept until sign-out (tls_forget_allowed). */
#define TLS_ALLOW_MAX 8
static char s_allow[TLS_ALLOW_MAX][160];
static u32  s_nallow;

void tls_allow_host(const char *host) {
    for (u32 i = 0; i < s_nallow; i++) if (!kstrcmp(s_allow[i], host)) return;
    u32 at = s_nallow < TLS_ALLOW_MAX ? s_nallow++ : 0;
    kstrncpy(s_allow[at], host, sizeof s_allow[at] - 1);
    s_allow[at][sizeof s_allow[at] - 1] = '\0';
}
void tls_forget_allowed(void) { s_nallow = 0; }
bool tls_host_allowed(const char *host) {
    for (u32 i = 0; i < s_nallow; i++) if (!kstrcmp(s_allow[i], host)) return true;
    return false;
}

/* Seconds since 1970 for a calendar date and time. */
u64 net_unix_from_civil(u32 year, u32 mon, u32 day, u32 hh, u32 mm, u32 ss) {
    if (mon < 1 || mon > 12 || year < 1970) return 0;
    u32 y = year - (mon <= 2);
    u32 era = y / 400, yoe = y - era * 400;
    u32 doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    u64 days = (u64)era * 146097 + doe - 719468;
    return days * 86400 + (u64)hh * 3600 + (u64)mm * 60 + ss;
}

/* Seconds since 1970 from the machine clock, or 0 when the clock is plainly
 * not set (certificate dates and cookie lifetimes are then not checked). */
u64 net_unix_time(void) {
    rtc_time_t t; rtc_read(&t);
    if (t.year < 2025) return 0;
    return net_unix_from_civil(t.year, t.month, t.day, t.hour, t.minute, t.second);
}
static u64 now_unix(void) { return net_unix_time(); }

/* The Certificate message: check the chain it carries and keep the server's key. */
static bool check_certificate(const u8 *m, u32 ml, const char *hostname, pki_key_t *key, bool *have_key) {
    const u8 *der[16]; u32 dl[16]; int n = 0;
    const u8 *p = m + 4, *end = m + ml;
    const char *why = "the certificate could not be read";
    if (end - p >= 1 && (u32)(end - p) >= 1u + p[0] + 3) {
        p += 1 + p[0];                                   /* request context */
        u32 list = r3(p); p += 3;
        if (list <= (u32)(end - p)) end = p + list;
        while (end - p >= 3 && n < 16) {
            u32 cl = r3(p); p += 3;
            if (cl > (u32)(end - p)) break;
            der[n] = p; dl[n] = cl; n++;
            p += cl;
            if (end - p < 2) break;
            u32 el = r2(p); p += 2;
            if (el > (u32)(end - p)) break;
            p += el;
        }
    }
    *have_key = n > 0 && pki_cert_key(der[0], dl[0], key);
    if (n > 0 && pki_verify_chain(der, dl, n, hostname, now_unix(), NULL, &why) == 0) return true;
    kstrcpy(g_net_diag, "Certificate: ");
    kstrncpy(g_net_diag + 13, why, sizeof g_net_diag - 14);
    g_net_diag[sizeof g_net_diag - 1] = '\0';
    serial_write("[TLS] "); serial_write(g_net_diag); serial_write("\n");
    return false;
}

/* ── Process EncryptedExtensions, Certificate, CertificateVerify, Finished ──
 * Handshake messages are put back together across records, the certificate
 * chain is checked against the roots, the CertificateVerify signature proves
 * the server holds the certificate's key, and the Finished MAC proves nobody
 * changed the handshake. Any of them failing ends the connection, unless the
 * user has chosen to open this host anyway (then only the certificate checks
 * are waived; the Finished MAC never is). */
#define HS_BUF_MAX 65536u
static int process_server_hs_messages(tls_ctx_t *c, const char *hostname) {
    u8 *plain = (u8*)kmalloc(TLS_BUF_SZ);
    u8 *hs = (u8*)kmalloc(HS_BUF_MAX);
    pki_key_t *key = (pki_key_t*)kmalloc(sizeof(pki_key_t));
    int rc = -1;
    u32 have = 0;
    bool waived = tls_host_allowed(hostname);
    bool have_key = false, cert_seen = false, cert_ok = false, cv_ok = false, finished = false;
    if (!plain || !hs || !key) goto out;

    for (int records = 0; !finished && records < 64; records++) {
        u8 inner_type;
        int n = record_recv_dec(c, &inner_type, plain, TLS_BUF_SZ-1,
                                 c->server_hs_key, c->server_hs_iv, &c->recv_seq);
        if (n < 0 || inner_type == TLS_ALERT) goto out;
        if (inner_type != TLS_HANDSHAKE) continue;
        if (have + (u32)n > HS_BUF_MAX) goto out;
        kmemcpy(hs + have, plain, (u32)n); have += (u32)n;

        u32 off = 0;
        while (have - off >= 4 && !finished) {
            const u8 *m = hs + off;
            u32 ml = r3(m + 1) + 4;
            if (ml > HS_BUF_MAX) goto out;
            if (ml > have - off) break;                  /* the rest is in the next record */
            if (m[0] == HS_CERTIFICATE) {
                cert_seen = true;
                cert_ok = check_certificate(m, ml, hostname, key, &have_key);
                if (!cert_ok && !waived) { kstrncpy(g_tls_cert_host, hostname, sizeof g_tls_cert_host - 1); goto out; }
            } else if (m[0] == HS_CERT_VERIFY) {
                /* signed: 64 spaces, the context string, a zero, the transcript hash so far */
                u8 content[64 + 33 + 1 + 32];
                kmemset(content, 0x20, 64);
                kmemcpy(content + 64, "TLS 1.3, server CertificateVerify", 33);
                content[97] = 0;
                transcript_hash(c, content + 98);
                if (ml >= 8 && have_key) {
                    u16 alg = r2(m + 4); u32 sl = r2(m + 6);
                    if (sl <= ml - 8) cv_ok = pki_verify_tls13(key, alg, content, sizeof content, m + 8, sl);
                }
                if (!cv_ok && !(waived && !cert_ok)) {
                    kstrcpy(g_net_diag, "Certificate: the server could not prove it owns it");
                    kstrncpy(g_tls_cert_host, hostname, sizeof g_tls_cert_host - 1);
                    goto out;
                }
            } else if (m[0] == HS_FINISHED) {
                u8 th[32], fk[32], want[32];
                transcript_hash(c, th);
                hkdf_expand_label_tls13(c->server_hs_secret, "finished", NULL, 0, fk, 32);
                hmac_sha256(fk, 32, th, 32, want);
                u8 diff = (u8)(ml != 36);
                for (u32 i = 0; i < 32 && ml == 36; i++) diff |= (u8)(want[i] ^ m[4 + i]);
                if (diff) { kstrcpy(g_net_diag, "TLS: the handshake was tampered with"); goto out; }
                if (!waived && (!cert_seen || !cert_ok || !cv_ok)) {
                    kstrcpy(g_net_diag, "Certificate: the server did not show one");
                    kstrncpy(g_tls_cert_host, hostname, sizeof g_tls_cert_host - 1);
                    goto out;
                }
                finished = true;
            }
            transcript_add(c, m, ml);
            off += ml;
        }
        if (off) { for (u32 i = 0; i < have - off; i++) hs[i] = hs[off + i]; have -= off; }
    }
    if (finished) { derive_app_keys(c); rc = 0; }
out:
    if (plain) kfree(plain);
    if (hs) kfree(hs);
    if (key) kfree(key);
    return rc;
}

/* ── Send client Finished ────────────────────────────────────────── */
static int send_client_finished(tls_ctx_t *c) {
    u8 th[32]; transcript_hash(c,th);
    u8 finished_key[32];
    hkdf_expand_label_tls13(c->client_hs_secret, "finished", NULL, 0, finished_key, 32);
    u8 verify[32];
    hmac_sha256(finished_key,32,th,32,verify);

    u8 hs[36];
    hs[0]=HS_FINISHED;
    hs[1]=0; hs[2]=0; hs[3]=32;
    kmemcpy(hs+4,verify,32);

    /* The application keys were derived from the transcript up to the server's
     * Finished; ours is not part of it, so nothing more is added. */
    return record_send_enc(c, TLS_HANDSHAKE, hs,36,
                           c->client_hs_key, c->client_hs_iv, &c->send_seq);
}

static void tls_free(tls_ctx_t *c) {
    if (!c) return;
    if (c->hs_transcript) kfree(c->hs_transcript);
    kmemset(c, 0, sizeof *c);                            /* the keys do not stay in freed memory */
    kfree(c);
}

/* ── Full TLS handshake ──────────────────────────────────────────── */
static tls_ctx_t *tls_connect(int fd, const char *hostname) {
    tls_ctx_t *c = (tls_ctx_t*)kmalloc(sizeof(tls_ctx_t));
    if(!c) return NULL;
    kmemset(c,0,sizeof(*c));
    c->fd=fd;
    c->hs_transcript_cap=8192;
    c->hs_transcript=(u8*)kmalloc(c->hs_transcript_cap);
    if(!c->hs_transcript){ kfree(c); return NULL; }
    g_tls_cert_host[0] = '\0';

    /* 1. Send ClientHello */
    if(send_client_hello(c,hostname)<0){ kstrcpy(g_net_diag,"TLS: ClientHello send failed"); serial_write("[TLS] ClientHello send failed\n"); goto fail; }

    /* 2. Receive ServerHello */
    {
        u8 type; u8 *buf=(u8*)kmalloc(TLS_BUF_SZ);
        if(!buf) goto fail;
        int n=record_recv(c,&type,buf,TLS_BUF_SZ);
        if(n<0||type!=TLS_HANDSHAKE){ kstrcpy(g_net_diag,"TLS: no ServerHello (no reply from server)"); serial_write("[TLS] ServerHello recv failed\n"); kfree(buf); goto fail; }
        if(process_server_hello(c,buf,(u32)n)<0){ kstrcpy(g_net_diag,"TLS: ServerHello parse failed"); serial_write("[TLS] ServerHello parse failed\n"); kfree(buf); goto fail; }
        kfree(buf);
    }

    /* 3. Process EncryptedExtensions + Certificate + CertificateVerify + Finished */
    kstrcpy(g_net_diag,"TLS: server handshake decrypt/parse failed");
    if(process_server_hs_messages(c,hostname)<0){ serial_write("[TLS] server handshake failed: "); serial_write(g_net_diag); serial_write("\n"); goto fail; }

    /* 4. Send client Finished */
    if(send_client_finished(c)<0){ kstrcpy(g_net_diag,"TLS: client Finished failed"); serial_write("[TLS] client Finished failed\n"); goto fail; }

    c->send_seq=0;
    c->handshake_done=true;
    return c;

fail:
    tls_free(c);
    return NULL;
}

/* ── HTTP over kept connections ──────────────────────────────────────
 * One request and its response, over TLS or plain TCP. Connections stay open
 * after a response whose end is known (Content-Length or chunked) and the next
 * request to the same host goes out on one of them: a page with forty files
 * on one host is one TCP and TLS handshake, not forty. An idle connection the
 * server has meanwhile closed is noticed and the request is sent again on a
 * fresh one. Everything here runs under the network lock. */
typedef struct { bool used, tls; char host[160]; u16 port; int fd; tls_ctx_t *t; u32 since; } kconn_t;
#define KC_MAX     6
#define KC_IDLE_MS 20000u
static kconn_t s_kc[KC_MAX];

static void kc_close(kconn_t *k) {
    if (k->t) tls_free(k->t);
    if (k->fd >= 0) sock_close(k->fd);
    kmemset(k, 0, sizeof *k);
    k->fd = -1;
}

/* An idle connection to this host that still looks alive, taken out of the pool. */
static bool kc_take(const char *host, u16 port, bool tls, kconn_t *out) {
    for (int i = 0; i < KC_MAX; i++) {
        kconn_t *k = &s_kc[i];
        if (!k->used) continue;
        if (timer_ms() - k->since > KC_IDLE_MS || !sock_alive(k->fd)) { kc_close(k); continue; }
        if (k->tls != tls || k->port != port || kstrcmp(k->host, host)) continue;
        *out = *k;
        kmemset(k, 0, sizeof *k);
        return true;
    }
    return false;
}

static void kc_keep(const kconn_t *c) {
    int slot = -1, oldest = 0;
    for (int i = 0; i < KC_MAX; i++) {
        if (!s_kc[i].used) { slot = i; break; }
        if (timer_ms() - s_kc[i].since > timer_ms() - s_kc[oldest].since) oldest = i;
    }
    if (slot < 0) { kc_close(&s_kc[oldest]); slot = oldest; }
    s_kc[slot] = *c;
    s_kc[slot].used = true;
    s_kc[slot].since = timer_ms();
}

/* Close every idle connection (sign-out, or the network went away). */
void http_close_idle(void) {
    net_lock();
    for (int i = 0; i < KC_MAX; i++) if (s_kc[i].used) kc_close(&s_kc[i]);
    net_unlock();
}

static bool kc_open(kconn_t *k, const char *host, u16 port, bool tls) {
    u32 ip = 0;
    kmemset(k, 0, sizeof *k);
    k->fd = -1;
    kstrcpy(g_net_diag, "DNS resolve failed");
    if (dns_resolve(host, &ip) != 0) { net_set_error("DNS lookup failed", host); return false; }
    kstrcpy(g_net_diag, tls ? "TCP connect to :443 failed" : "TCP connect failed");
    int fd = sock_create(SOCK_TCP);
    if (fd < 0) {                                        /* every socket in use: give up the idle ones */
        for (int i = 0; i < KC_MAX; i++) if (s_kc[i].used) kc_close(&s_kc[i]);
        fd = sock_create(SOCK_TCP);
    }
    if (fd < 0) { net_set_error("No sockets available", host); return false; }
    if (sock_connect(fd, ip, port) != 0) { sock_close(fd); net_set_error("TCP connect failed", host); return false; }
    k->fd = fd;
    if (tls) {
        k->t = tls_connect(fd, host);
        if (!k->t) { sock_close(fd); k->fd = -1; return false; }
    }
    kstrcpy(g_net_diag, "OK");
    k->tls = tls; k->port = port;
    kstrncpy(k->host, host, sizeof k->host - 1);
    return true;
}

static bool kc_send(kconn_t *k, const u8 *data, u32 len) {
    if (!k->t) return sock_send(k->fd, data, len) >= 0;
    for (u32 o = 0; o < len; o += 8192) {
        if (!sock_alive(k->fd)) return false;
        if (record_send_enc(k->t, TLS_APPDATA, data + o, len - o > 8192 ? 8192 : len - o,
                            k->t->client_ap_key, k->t->client_ap_iv, &k->t->send_seq) < 0) return false;
    }
    return true;
}

/* Some response bytes into buf (room for TLS_BUF_SZ), or <= 0 when the
 * connection has ended. */
static int kc_recv(kconn_t *k, u8 *buf) {
    /* A slow server gets twelve seconds to start answering, not two. */
    if (sock_wait(k->fd, 12000) <= 0) return -1;
    if (!k->t) return sock_recv(k->fd, buf, 8192);
    for (int guard = 0; guard < 64; guard++) {
        u8 inner;
        int n = record_recv_dec(k->t, &inner, buf, TLS_BUF_SZ - 1,
                                k->t->server_ap_key, k->t->server_ap_iv, &k->t->recv_seq);
        if (n < 0 || inner == TLS_ALERT) return -1;
        if (inner == TLS_APPDATA && n > 0) return n;
        if (inner == TLS_HANDSHAKE && n > 0 && buf[0] == 24) return -1;   /* KeyUpdate: not supported, end here */
        /* session tickets and empty records: read on */
    }
    return -1;
}

static char lc_ch(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Value of a header in the first hdr_len bytes; "" when absent. */
static void hdr_value(const char *resp, u32 hdr_len, const char *name, char *out, u32 cap) {
    u32 nl = (u32)kstrlen(name);
    out[0] = '\0';
    for (u32 i = 0; i < hdr_len; ) {
        u32 ls = i;
        while (i < hdr_len && resp[i] != '\n') i++;
        u32 le = i++;
        if (le > ls && resp[le - 1] == '\r') le--;
        if (le - ls <= nl || resp[ls + nl] != ':') continue;
        u32 k = 0;
        while (k < nl && lc_ch(resp[ls + k]) == name[k]) k++;
        if (k < nl) continue;
        u32 v = ls + nl + 1, o = 0;
        while (v < le && (resp[v] == ' ' || resp[v] == '\t')) v++;
        while (v < le && o + 1 < cap) out[o++] = lc_ch(resp[v++]);
        out[o] = '\0';
        return;
    }
}

/* Read one response into resp: headers and body as the server framed them
 * (chunked bodies stay chunked; callers already undo that). *keep says the
 * response ended cleanly and the connection can carry another request. */
static int http_read(kconn_t *k, bool head, char *resp, u32 maxlen, bool *keep) {
    u32 total = 0, hdr_end = 0, clen = 0, cpos = 0;
    int mode = 0;                                        /* 1 length, 2 chunked, 3 until the server closes */
    bool done = false, will_close = false;
    *keep = false;
    u8 *tmp = (u8*)kmalloc(TLS_BUF_SZ);
    if (!tmp) return 0;
    while (!done && total < maxlen - 1) {
        int n = kc_recv(k, tmp);
        if (n <= 0) break;
        u32 copy = (u32)n;
        if (total + copy > maxlen - 1) copy = maxlen - 1 - total;
        kmemcpy(resp + total, tmp, copy);
        total += copy;
        resp[total] = '\0';
        if (copy < (u32)n) break;                        /* does not fit: cut short, never reused */
        while (!hdr_end) {
            u32 e = 0;
            for (u32 i = 3; i < total; i++)
                if (resp[i] == '\n' && resp[i - 1] == '\r' && resp[i - 2] == '\n' && resp[i - 3] == '\r') { e = i + 1; break; }
            if (!e) break;
            int code = 0;
            if (total > 12 && resp[8] == ' ') code = (resp[9] - '0') * 100 + (resp[10] - '0') * 10 + (resp[11] - '0');
            if (code >= 100 && code < 200) {             /* an interim answer: drop it, the real one follows */
                for (u32 i = 0; i < total - e; i++) resp[i] = resp[e + i];
                total -= e; resp[total] = '\0';
                continue;
            }
            hdr_end = e;
            char v[64];
            hdr_value(resp, hdr_end, "connection", v, sizeof v);
            will_close = !kstrncmp(v, "close", 5) || kstrncmp(resp, "HTTP/1.1", 8) != 0;
            hdr_value(resp, hdr_end, "transfer-encoding", v, sizeof v);
            bool chunked = false;
            for (const char *s = v; *s; s++) if (!kstrncmp(s, "chunked", 7)) chunked = true;
            if (head || code == 204 || code == 304) { mode = 1; clen = 0; }
            else if (chunked) { mode = 2; cpos = hdr_end; }
            else {
                hdr_value(resp, hdr_end, "content-length", v, sizeof v);
                if (v[0] >= '0' && v[0] <= '9') {
                    mode = 1; clen = 0;
                    for (const char *s = v; *s >= '0' && *s <= '9'; s++) clen = clen * 10 + (u32)(*s - '0');
                } else mode = 3;
            }
        }
        if (!hdr_end) continue;
        if (mode == 1) done = total - hdr_end >= clen;
        else if (mode == 2) {
            while (cpos < total && !done) {
                u32 nl = cpos;
                while (nl < total && resp[nl] != '\n') nl++;
                if (nl >= total) break;                  /* the size line is not all here yet */
                u32 size = 0; bool any = false;
                for (u32 i = cpos; i < nl; i++) {
                    char ch = lc_ch(resp[i]);
                    if (ch >= '0' && ch <= '9') size = size * 16 + (u32)(ch - '0');
                    else if (ch >= 'a' && ch <= 'f') size = size * 16 + (u32)(ch - 'a' + 10);
                    else break;
                    any = true;
                }
                if (!any) { mode = 3; break; }           /* not chunk framing after all: read to the close */
                if (size) { cpos = nl + 1 + size + 2; continue; }
                u32 p = nl + 1;                          /* last chunk: trailers, then an empty line */
                for (;;) {
                    u32 e = p;
                    while (e < total && resp[e] != '\n') e++;
                    if (e >= total) break;
                    if (e == p || (e == p + 1 && resp[p] == '\r')) { done = true; break; }
                    p = e + 1;
                }
                break;
            }
        }
    }
    kfree(tmp);
    *keep = done && !will_close && mode != 3;
    return (int)total;
}

/* Does a "Name: value\r\n" header block have a header called name (lowercase)? */
static bool hdr_has(const char *h, const char *name) {
    if (!h) return false;
    u32 nl = (u32)kstrlen(name);
    for (const char *p = h; *p; ) {
        u32 i = 0;
        while (i < nl && p[i] && (p[i] | 0x20) == name[i]) i++;
        if (i == nl && p[i] == ':') return true;
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return false;
}

int http_exchange(const char *host, u16 port, bool tls, const char *method, const char *path, const char *headers,
                  const u8 *body, u32 body_len, char *resp, u32 maxlen) {
    u32 hl = headers ? (u32)kstrlen(headers) : 0;
    u32 cap = (u32)kstrlen(method) + (u32)kstrlen(path) + (u32)kstrlen(host) + hl + 480;
    char *req = (char*)kmalloc(cap);
    if (!req || maxlen < 16) { if (req) kfree(req); return -1; }
    bool std_port = port == (tls ? 443 : 80);
    ksprintf(req, "%s %s HTTP/1.1\r\nHost: %s", method, path, host);
    if (!std_port) ksprintf(req + kstrlen(req), ":%u", (u32)port);
    kstrcat(req, "\r\nUser-Agent: " CAREOS_HTTP_UA "\r\n");
    /* A page's own requests (fetch/XHR) bring their own Accept; a navigation asks for a
       document, as a browser does (some servers, ChatGPT among them, choose the page by it). */
    if (!hdr_has(headers, "accept"))
        kstrcat(req, "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/webp,*/*;q=0.8\r\n");   /* no image/avif: not decoded here */
    if (!hdr_has(headers, "accept-language")) kstrcat(req, "Accept-Language: en-US,en;q=0.9\r\n");
    kstrcat(req, "Connection: keep-alive\r\n");
    if (hl) kstrcat(req, headers);
    bool sends_body = body && body_len;
    if (sends_body) ksprintf(req + kstrlen(req), "Content-Length: %u\r\n", body_len);
    else if (!kstrcmp(method, "POST") || !kstrcmp(method, "PUT")) kstrcat(req, "Content-Length: 0\r\n");
    kstrcat(req, "\r\n");
    u32 rl = (u32)kstrlen(req);
    bool head = !kstrcmp(method, "HEAD");

    int total = -1;
    net_lock();
    net_error_clear();
    for (int attempt = 0; attempt < 2; attempt++) {
        kconn_t k;
        bool reused = kc_take(host, port, tls, &k);
        if (!reused && !kc_open(&k, host, port, tls)) { total = -1; break; }
        bool keep = false;
        total = 0;
        if (kc_send(&k, (const u8*)req, rl) && (!sends_body || kc_send(&k, body, body_len)))
            total = http_read(&k, head, resp, maxlen, &keep);
        if (keep) kc_keep(&k); else kc_close(&k);
        if (total > 0 || !reused) break;                 /* a stale kept connection: once more on a new one */
    }
    if (total == 0) net_set_error("No response", host);
    net_unlock();
    kfree(req);
    if (total >= 0) resp[total] = '\0';
#ifdef CAREOS_QA_WEB
    {   char m[400], first[40], p[100]; int k = 0;
        for (; total > 0 && k < total && k < 39 && resp[k] >= ' '; k++) first[k] = resp[k];
        first[k] = 0;
        kstrncpy(p, path, sizeof p - 1); p[sizeof p - 1] = 0;
        char h[100]; kstrncpy(h, host, sizeof h - 1); h[sizeof h - 1] = 0;
        ksprintf(m, "[qa-net] %s %s%s -> %d \"%s\" req=%u\n", method, h, p, total, first, rl);
        serial_write(m); }
#endif
    return total > 0 ? total : -1;
}

/* ── Public API ──────────────────────────────────────────────────── */

/* HTTPS request. method is "GET", "POST", ...; headers is extra "Name: value\r\n"
 * lines or NULL; body may be NULL. Returns the bytes of the raw response
 * (headers and body) or -1. Takes the network lock itself. */
int https_request(const char *hostname, const char *method, const char *path, const char *headers,
                  const u8 *body, u32 body_len, char *resp_buf, u32 maxlen) {
    return http_exchange(hostname, 443, true, method, path, headers, body, body_len, resp_buf, maxlen);
}

/* HTTPS GET — returns the response length or -1 on failure */
int https_get(const char *hostname, const char *path,
              char *resp_buf, u32 maxlen) {
    return https_request(hostname, "GET", path, NULL, NULL, 0, resp_buf, maxlen);
}
