/* kernel/trust_codec.c -- see trust_codec.h. Pure. */
#include "trust_codec.h"

#define UPD_MAGIC 0x44505543u   /* "CUPD" */
#define PNC_MAGIC 0x434E5043u   /* "CPNC" */
#define REC_VER   1u

u32 trust_fnv(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

void trust_strcpy(char *dst, u32 cap, const char *src) {
    u32 i = 0;
    if (!cap) return;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    while (i < cap) dst[i++] = '\0';          /* zero the tail: records are hashed whole */
}

static bool str_eq(const char *a, const char *b, u32 cap) {
    for (u32 i = 0; i < cap; i++) {
        if (a[i] != b[i]) return false;
        if (!a[i]) return true;
    }
    return true;
}

/* Header shared by both records: magic, version, payload length, checksum. */
typedef struct { u32 magic, ver, len, sum; } rec_hdr_t;

static bool rec_wrap(u32 magic, const void *payload, u32 len, u8 out[TRUST_SECTOR]) {
    if (len + sizeof(rec_hdr_t) > TRUST_SECTOR) return false;
    kmemset(out, 0, TRUST_SECTOR);
    rec_hdr_t h = { magic, REC_VER, len, trust_fnv((const u8 *)payload, len) };
    kmemcpy(out, &h, sizeof h);
    kmemcpy(out + sizeof h, payload, len);
    return true;
}
static bool rec_unwrap(u32 magic, const u8 in[TRUST_SECTOR], void *payload, u32 len) {
    rec_hdr_t h;
    kmemcpy(&h, in, sizeof h);
    if (h.magic != magic || h.ver != REC_VER || h.len != len) return false;
    if (len + sizeof h > TRUST_SECTOR) return false;
    if (trust_fnv(in + sizeof h, len) != h.sum) return false;
    kmemcpy(payload, in + sizeof h, len);
    return true;
}

/* ---- update history ---- */
void upd_init(upd_hist_t *h) { kmemset(h, 0, sizeof *h); }

bool upd_record_boot(upd_hist_t *h, const char *version, const char *build, tstamp_t now) {
    if (h->count > UPD_MAX) h->count = 0;
    if (h->count) {
        upd_entry_t *last = &h->e[h->count - 1];
        if (str_eq(last->version, version, sizeof last->version) && str_eq(last->build, build, sizeof last->build)) {
            if (last->boots < 0xFFFF) last->boots++;
            last->last = now;
            return false;
        }
    }
    if (h->count == UPD_MAX) {                   /* keep the newest UPD_MAX */
        for (u32 i = 1; i < UPD_MAX; i++) h->e[i - 1] = h->e[i];
        h->count--;
    }
    upd_entry_t *e = &h->e[h->count++];
    kmemset(e, 0, sizeof *e);
    trust_strcpy(e->version, sizeof e->version, version);
    trust_strcpy(e->build, sizeof e->build, build);
    e->first = e->last = now;
    e->boots = 1;
    return true;
}

bool upd_encode(const upd_hist_t *h, u8 out[TRUST_SECTOR]) {
    return rec_wrap(UPD_MAGIC, h, (u32)sizeof *h, out);
}
bool upd_decode(const u8 in[TRUST_SECTOR], upd_hist_t *h) {
    if (!rec_unwrap(UPD_MAGIC, in, h, (u32)sizeof *h) || h->count > UPD_MAX) { upd_init(h); return false; }
    for (u32 i = 0; i < h->count; i++) {         /* never trust a string's terminator */
        h->e[i].version[sizeof h->e[i].version - 1] = '\0';
        h->e[i].build[sizeof h->e[i].build - 1] = '\0';
    }
    return true;
}

/* ---- panic note ---- */
bool panic_encode(const panic_note_t *p, u8 out[TRUST_SECTOR]) {
    return rec_wrap(PNC_MAGIC, p, (u32)sizeof *p, out);
}
bool panic_decode(const u8 in[TRUST_SECTOR], panic_note_t *p) {
    if (!rec_unwrap(PNC_MAGIC, in, p, (u32)sizeof *p)) { kmemset(p, 0, sizeof *p); return false; }
    p->task[sizeof p->task - 1] = '\0';
    p->msg[sizeof p->msg - 1] = '\0';
    p->version[sizeof p->version - 1] = '\0';
    return true;
}
