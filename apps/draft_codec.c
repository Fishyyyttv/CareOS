/* apps/draft_codec.c -- see draft_codec.h. Pure. */
#include "draft_codec.h"

#define DR_MAGIC "careos-draft 1\n"

static u32 fnv(const char *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= (u8)p[i]; h *= 16777619u; }
    return h;
}
static u32 slen(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static u32 udigits(u32 v) { u32 n = 1; while (v >= 10) { v /= 10; n++; } return n; }
static u32 put_u(char *o, u32 v) {
    char t[12]; u32 k = 0, n = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) o[n++] = t[--k];
    return n;
}

u32 draft_size(const draft_doc_t *docs, u32 n) {
    u32 sz = (u32)sizeof(DR_MAGIC) - 1;
    for (u32 i = 0; i < n; i++)
        sz += 4 + udigits(docs[i].len) + 1 + slen(docs[i].path) + 1 + docs[i].len;
    return sz + 4 + 8 + 1;
}

u32 draft_encode(const draft_doc_t *docs, u32 n, char *out, u32 cap) {
    if (n > DRAFT_DOCS_MAX) return 0;
    u32 need = draft_size(docs, n);
    if (need + 1 > cap) return 0;
    u32 o = 0;
    for (const char *m = DR_MAGIC; *m; m++) out[o++] = *m;
    for (u32 i = 0; i < n; i++) {
        u32 pl = slen(docs[i].path);
        if (pl >= DRAFT_PATH_MAX) return 0;
        for (u32 k = 0; k < pl; k++) if (docs[i].path[k] == '\n') return 0;
        out[o++] = 'd'; out[o++] = 'o'; out[o++] = 'c'; out[o++] = ' ';
        o += put_u(out + o, docs[i].len);
        out[o++] = ' ';
        for (u32 k = 0; k < pl; k++) out[o++] = docs[i].path[k];
        out[o++] = '\n';
        for (u32 k = 0; k < docs[i].len; k++) out[o++] = docs[i].text[k];
    }
    u32 h = fnv(out, o);
    out[o++] = 's'; out[o++] = 'u'; out[o++] = 'm'; out[o++] = '=';
    for (int i = 7; i >= 0; i--) out[o++] = "0123456789abcdef"[(h >> (i * 4)) & 15];
    out[o++] = '\n';
    out[o] = '\0';
    return o;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int draft_decode(const char *buf, u32 len, draft_doc_t *docs, u32 max, char paths[][DRAFT_PATH_MAX]) {
    u32 ml = (u32)sizeof(DR_MAGIC) - 1;
    if (!buf || len < ml + 13) return -1;
    for (u32 i = 0; i < ml; i++) if (buf[i] != DR_MAGIC[i]) return -1;
    /* The sum is the last 13 bytes: "sum=" + 8 hex + "\n". */
    u32 sa = len - 13;
    if (buf[sa] != 's' || buf[sa + 1] != 'u' || buf[sa + 2] != 'm' || buf[sa + 3] != '=' || buf[len - 1] != '\n') return -1;
    u32 h = 0;
    for (u32 i = 0; i < 8; i++) { int v = hexv(buf[sa + 4 + i]); if (v < 0) return -1; h = (h << 4) | (u32)v; }
    if (fnv(buf, sa) != h) return -1;

    u32 p = ml, n = 0;
    while (p < sa) {
        if (n >= max || n >= DRAFT_DOCS_MAX) return -1;
        if (sa - p < 6 || buf[p] != 'd' || buf[p + 1] != 'o' || buf[p + 2] != 'c' || buf[p + 3] != ' ') return -1;
        p += 4;
        u32 dl = 0, nd = 0;
        while (p < sa && buf[p] >= '0' && buf[p] <= '9') {
            dl = dl * 10 + (u32)(buf[p] - '0'); p++;
            if (++nd > 9) return -1;
        }
        if (!nd || p >= sa || buf[p] != ' ') return -1;
        p++;
        u32 pl = 0;
        while (p < sa && buf[p] != '\n') {
            if (pl + 1 >= DRAFT_PATH_MAX) return -1;
            paths[n][pl++] = buf[p++];
        }
        if (p >= sa) return -1;
        paths[n][pl] = '\0';
        p++;                                    /* newline */
        if (dl > sa - p) return -1;
        docs[n].path = paths[n];
        docs[n].text = buf + p;
        docs[n].len = dl;
        p += dl;
        n++;
    }
    return (int)n;
}
