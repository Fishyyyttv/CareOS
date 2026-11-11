/* apps/pkgrepo.c -- remote package repository model (pure). */
#include "pkgrepo.h"
#include "store_model.h"

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void setmsg(char *err, u32 max, const char *a, const char *b) {
    if (!err || !max) return;
    u32 i = 0;
    for (; a && a[i] && i + 1 < max; i++) err[i] = a[i];
    for (u32 j = 0; b && b[j] && i + 1 < max; j++, i++) err[i] = b[j];
    err[i] = '\0';
}
static void copyn(char *dst, u32 cap, const char *s, u32 n) {
    while (n && (*s == ' ' || *s == '\t')) { s++; n--; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\r' || s[n - 1] == '\t')) n--;
    if (n >= cap) n = cap - 1;
    for (u32 i = 0; i < n; i++) dst[i] = s[i];
    dst[n] = '\0';
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool repo_hex_decode(const char *hex, u8 *out, u32 n) {
    for (u32 i = 0; i < n; i++) {
        int a = hexval(hex[2 * i]); if (a < 0) return false;
        int b = hexval(hex[2 * i + 1]); if (b < 0) return false;
        out[i] = (u8)(a * 16 + b);
    }
    char e = hex[2 * n];
    return e == '\0' || e == '\r' || e == '\n' || e == ' ';
}
void repo_hex_encode(const u8 *in, u32 n, char *out) {
    static const char H[] = "0123456789abcdef";
    for (u32 i = 0; i < n; i++) { out[2 * i] = H[in[i] >> 4]; out[2 * i + 1] = H[in[i] & 15]; }
    out[2 * n] = '\0';
}

/* Constant-time compare (the HMAC check should not leak where it differs). */
static bool ct_eq(const u8 *a, const u8 *b, u32 n) {
    u8 d = 0;
    for (u32 i = 0; i < n; i++) d |= (u8)(a[i] ^ b[i]);
    return d == 0;
}

void repo_hmac_sha256(pkgrepo_hash_fn hash, const u8 *key, u32 klen, const u8 *msg, u32 mlen, u8 *out) {
    u8 k[64], inner[32];
    for (u32 i = 0; i < 64; i++) k[i] = 0;
    if (klen > 64) hash(key, klen, k); else for (u32 i = 0; i < klen; i++) k[i] = key[i];
    /* hash(pad||msg) needs a contiguous buffer; indexes are small. */
    static u8 buf[64 + 65536];
    if (mlen > 65536) { for (u32 i = 0; i < 32; i++) out[i] = 0; return; }
    for (u32 i = 0; i < 64; i++) buf[i] = (u8)(k[i] ^ 0x36);
    for (u32 i = 0; i < mlen; i++) buf[64 + i] = msg[i];
    hash(buf, 64 + mlen, inner);
    for (u32 i = 0; i < 64; i++) buf[i] = (u8)(k[i] ^ 0x5c);
    for (u32 i = 0; i < 32; i++) buf[64 + i] = inner[i];
    hash(buf, 96, out);
}

bool repo_index_parse(const char *t, u32 len, repo_index_t *ix, const u8 *key, u32 klen,
                      pkgrepo_hash_fn hash, char *err, u32 errmax) {
    if (!t || !ix) return false;
    for (u32 i = 0; i < sizeof *ix; i++) ((char *)ix)[i] = 0;
    if (len < 10 || !(t[0]=='C'&&t[1]=='A'&&t[2]=='R'&&t[3]=='E'&&t[4]=='R'&&t[5]=='E'&&t[6]=='P'&&t[7]=='O'&&t[8]==' '&&t[9]=='1')) {
        setmsg(err, errmax, "not a CareOS repository index", 0); return false;
    }
    /* An HMAC trailer is a line "HMAC <64 hex>"; it covers every byte before it. */
    u32 body_len = len;
    u8 want[32]; bool have = false;
    for (u32 i = 0; i + 5 <= len; i++) {
        if ((i == 0 || t[i - 1] == '\n') && t[i]=='H' && t[i+1]=='M' && t[i+2]=='A' && t[i+3]=='C' && t[i+4]==' ') {
            if (repo_hex_decode(t + i + 5, want, 32)) { have = true; body_len = i; }
            break;
        }
    }
    ix->has_hmac = have;
    if (key && klen && hash) {
        if (!have) { setmsg(err, errmax, "index is not signed but a repo key is configured", 0); return false; }
        u8 got[32];
        repo_hmac_sha256(hash, key, klen, (const u8 *)t, body_len, got);
        if (!ct_eq(got, want, 32)) { setmsg(err, errmax, "index signature mismatch", 0); return false; }
        ix->signed_ok = true;
    }
    repo_pkg_t *cur = 0;
    u32 i = 0;
    while (i < body_len) {
        u32 ls = i;
        while (i < body_len && t[i] != '\n') i++;
        const char *line = t + ls; u32 n = i - ls;
        if (i < body_len) i++;
        while (n && line[n - 1] == '\r') n--;
        if (!n) continue;
        if (n == 3 && line[0]=='P' && line[1]=='K' && line[2]=='G') {
            if (ix->count < PKGREPO_MAX) cur = &ix->pkg[ix->count++]; else cur = 0;
            continue;
        }
        if (n >= 4 && line[0]=='-' && line[1]=='-' && line[2]=='-') { cur = 0; if (line[3]=='E') break; continue; }
        u32 eq = 0;
        while (eq < n && line[eq] != '=') eq++;
        if (eq == n) continue;
        char k[16]; copyn(k, sizeof k, line, eq);
        const char *v = line + eq + 1; u32 vn = n - eq - 1;
        if (!cur) {
            if (seq(k, "title")) copyn(ix->title, sizeof ix->title, v, vn);
            else if (seq(k, "updated")) copyn(ix->updated, sizeof ix->updated, v, vn);
            continue;
        }
        if (seq(k, "name")) copyn(cur->name, sizeof cur->name, v, vn);
        else if (seq(k, "version")) copyn(cur->version, sizeof cur->version, v, vn);
        else if (seq(k, "description")) copyn(cur->description, sizeof cur->description, v, vn);
        else if (seq(k, "category")) copyn(cur->category, sizeof cur->category, v, vn);
        else if (seq(k, "file")) copyn(cur->file, sizeof cur->file, v, vn);
        else if (seq(k, "deps")) copyn(cur->deps, sizeof cur->deps, v, vn);
        else if (seq(k, "size")) { u32 x = 0; for (u32 j = 0; j < vn && v[j] >= '0' && v[j] <= '9'; j++) x = x * 10 + (u32)(v[j] - '0'); cur->size = x; }
        else if (seq(k, "sha256")) {
            char h[72]; copyn(h, sizeof h, v, vn);
            if (slen(h) != 64 || !repo_hex_decode(h, cur->sha256, 32)) { setmsg(err, errmax, "bad sha256 for ", cur->name); return false; }
        }
    }
    for (u32 p = 0; p < ix->count; p++) {
        repo_pkg_t *e = &ix->pkg[p];
        bool zero = true; for (u32 j = 0; j < 32; j++) if (e->sha256[j]) zero = false;
        if (!e->name[0] || !e->file[0] || zero) { setmsg(err, errmax, "incomplete index entry ", e->name); return false; }
        /* Refuse path tricks: files must stay inside the repo. */
        bool bad = e->file[0] == '/';
        for (u32 j = 0; e->file[j]; j++)
            if ((e->file[j] == '.' && e->file[j + 1] == '.') || e->file[j] == '\\' || e->file[j] == ' ' || e->file[j] == '?' || e->file[j] == '#') bad = true;
        if (bad) { setmsg(err, errmax, "unsafe file path for ", e->name); return false; }
        if (!e->version[0]) { e->version[0] = '0'; e->version[1] = '\0'; }
    }
    return true;
}

const repo_pkg_t *repo_find(const repo_index_t *ix, const char *name) {
    for (u32 i = 0; i < ix->count; i++) if (seq(ix->pkg[i].name, name)) return &ix->pkg[i];
    return 0;
}

bool repo_verify_package(const repo_pkg_t *p, const u8 *data, u32 len, pkgrepo_hash_fn hash) {
    if (!p || !data || !hash) return false;
    if (p->size && p->size != len) return false;
    u8 d[32];
    hash(data, len, d);
    return ct_eq(d, p->sha256, 32);
}

void repo_dep_split(const char *dep, u32 n, char *name, u32 nmax, char *minver, u32 vmax) {
    u32 i = 0;
    while (i < n && dep[i] != '>' && dep[i] != '=' && dep[i] != '<') i++;
    copyn(name, nmax, dep, i);
    minver[0] = '\0';
    while (i < n && (dep[i] == '>' || dep[i] == '=' || dep[i] == '<')) i++;
    if (i < n) copyn(minver, vmax, dep + i, n - i);
}

/* Iterate "a,b>=1" entries. */
static bool next_dep(const char **p, const char **s, u32 *n) {
    while (**p == ',' || **p == ' ') (*p)++;
    if (!**p) return false;
    *s = *p;
    while (**p && **p != ',') (*p)++;
    *n = (u32)(*p - *s);
    return true;
}

typedef struct {
    const repo_index_t *ix; repo_installed_fn inst; void *ctx;
    u32 *order; u32 max; u32 cnt; u8 state[PKGREPO_MAX]; /* 0 new, 1 visiting, 2 done */
    char *err; u32 errmax;
} rs_t;

static int visit(rs_t *r, const repo_pkg_t *p, const char *minver, bool is_target) {
    u32 idx = (u32)(p - r->ix->pkg);
    char iv[16];
    bool have = r->inst(p->name, iv, r->ctx);
    if (!is_target) {
        if (have && (!minver[0] || care_version_cmp(iv, minver) >= 0)) return 0;     /* satisfied */
        if (minver[0] && care_version_cmp(p->version, minver) < 0) {
            setmsg(r->err, r->errmax, "no version satisfies dependency ", p->name); return -1;
        }
    }
    if (r->state[idx] == 2) return 0;
    if (r->state[idx] == 1) { setmsg(r->err, r->errmax, "dependency cycle at ", p->name); return -1; }
    r->state[idx] = 1;
    const char *d = p->deps, *s; u32 n;
    while (next_dep(&d, &s, &n)) {
        char dn[32], dv[16];
        repo_dep_split(s, n, dn, sizeof dn, dv, sizeof dv);
        if (!dn[0]) continue;
        const repo_pkg_t *dp = repo_find(r->ix, dn);
        if (!dp) {
            char di[16];
            if (r->inst(dn, di, r->ctx) && (!dv[0] || care_version_cmp(di, dv) >= 0)) continue;   /* a local/builtin dep */
            setmsg(r->err, r->errmax, "missing dependency: ", dn); return -1;
        }
        if (visit(r, dp, dv, false) < 0) return -1;
    }
    r->state[idx] = 2;
    if (r->cnt >= r->max) { setmsg(r->err, r->errmax, "too many packages to install", 0); return -1; }
    r->order[r->cnt++] = idx;
    return 0;
}

int repo_resolve(const repo_index_t *ix, const char *name, repo_installed_fn inst, void *ctx,
                 u32 *order, u32 max, char *err, u32 errmax) {
    const repo_pkg_t *p = repo_find(ix, name);
    if (!p) { setmsg(err, errmax, "no such package in repository: ", name); return -1; }
    rs_t r; r.ix = ix; r.inst = inst; r.ctx = ctx; r.order = order; r.max = max; r.cnt = 0;
    r.err = err; r.errmax = errmax;
    for (u32 i = 0; i < PKGREPO_MAX; i++) r.state[i] = 0;
    if (visit(&r, p, "", true) < 0) return -1;
    return (int)r.cnt;
}

u32 repo_upgrades(const repo_index_t *ix, repo_installed_fn inst, void *ctx, u32 *out, u32 max) {
    u32 c = 0;
    for (u32 i = 0; i < ix->count && c < max; i++) {
        char iv[16];
        if (inst(ix->pkg[i].name, iv, ctx) && care_version_cmp(ix->pkg[i].version, iv) > 0) out[c++] = i;
    }
    return c;
}

u32 repo_dependents(const repo_index_t *ix, const char *name, u32 *out, u32 max) {
    u32 c = 0;
    for (u32 i = 0; i < ix->count && c < max; i++) {
        const char *d = ix->pkg[i].deps, *s; u32 n;
        while (next_dep(&d, &s, &n)) {
            char dn[32], dv[16];
            repo_dep_split(s, n, dn, sizeof dn, dv, sizeof dv);
            if (seq(dn, name)) { out[c++] = i; break; }
        }
    }
    return c;
}
