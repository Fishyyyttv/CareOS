/* net/pki.h -- certificate checking for the TLS client (net/pki.c). */
#ifndef CAREOS_PKI_H
#define CAREOS_PKI_H

#define PKI_KEY_RSA  1
#define PKI_KEY_P256 2
#define PKI_KEY_P384 3

/* A public key copied out of a certificate, so the certificate can be freed. */
typedef struct {
    int kind;
    u8  a[520];  u32 alen;     /* RSA modulus, or the uncompressed EC point (04 || X || Y) */
    u8  e[8];    u32 elen;     /* RSA public exponent */
} pki_key_t;

/* Check a server's certificate chain: der[0] is the server's own certificate,
 * the rest are the ones it sent along, in any order. The chain has to end at a
 * root CareOS ships (net/pki_roots.c), every certificate has to be inside its
 * dates (now is seconds since 1970 UTC; 0 skips the date check when the clock
 * is not set), and der[0] has to name host. Returns 0 and fills key with the
 * server's public key, or -1 with *why set to a short reason. */
int pki_verify_chain(const u8 *const *der, const u32 *len, int n, const char *host, u64 now,
                     pki_key_t *key, const char **why);

/* Check a TLS 1.3 signature (the CertificateVerify message) made with key.
 * alg is the TLS SignatureScheme. Returns true when it is good. */
bool pki_verify_tls13(const pki_key_t *key, u16 alg, const u8 *msg, u32 msg_len, const u8 *sig, u32 sig_len);

/* The key of one certificate (tests). */
bool pki_cert_key(const u8 *der, u32 len, pki_key_t *key);

void sha384(const u8 *data, u32 len, u8 *out);   /* 48 bytes */
void sha512(const u8 *data, u32 len, u8 *out);   /* 64 bytes */

/* The roots: [u16 big-endian length][DER certificate] repeated. */
extern const u8  pki_roots[];
extern const u32 pki_roots_len;

#endif
