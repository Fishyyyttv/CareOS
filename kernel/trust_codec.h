/* kernel/trust_codec.h -- two small records kept in raw sectors of the
 * settings region, so they work before (and without) any file system:
 *
 *   sector 2: the update history -- every CareOS build this disk has started,
 *             with when it first started and how many times.
 *   sector 3: the panic note -- what the last kernel panic said, written by
 *             crash_panic() just before the machine halts and shown once
 *             after the next sign-in.
 *
 * Both carry a magic and an FNV-1a checksum; a record that does not check out
 * is treated as absent. Pure: host-tested by tests/host/test_trust_codec.c. */
#ifndef CAREOS_TRUST_CODEC_H
#define CAREOS_TRUST_CODEC_H
#include "pure.h"

#define TRUST_SECTOR 512u

typedef struct { u16 year; u8 month, day, hour, minute; } tstamp_t;

/* ---- update history ---- */
#define UPD_MAX 8
typedef struct {
    char     version[16];      /* "0.10.0" */
    char     build[24];        /* "Dec  5 2026 17:31:02" */
    tstamp_t first;            /* first start of this build on this disk */
    tstamp_t last;             /* most recent start */
    u16      boots;
} upd_entry_t;
typedef struct {
    u32         count;         /* newest last */
    upd_entry_t e[UPD_MAX];
} upd_hist_t;

void upd_init(upd_hist_t *h);
/* Note one start of (version, build) at `now`. Returns true when this build
 * is new to the disk (an update or a different ISO). */
bool upd_record_boot(upd_hist_t *h, const char *version, const char *build, tstamp_t now);
bool upd_encode(const upd_hist_t *h, u8 out[TRUST_SECTOR]);
bool upd_decode(const u8 in[TRUST_SECTOR], upd_hist_t *h);   /* false: no valid record (h = empty) */

/* ---- panic note ---- */
typedef struct {
    u32      code;
    u32      vector;           /* exception vector, or 0xFF for a software panic */
    u64      rip, cr2;
    tstamp_t when;
    u8       shown;            /* set after the user has seen it once */
    char     task[32];
    char     msg[96];
    char     version[16];
} panic_note_t;

bool panic_encode(const panic_note_t *p, u8 out[TRUST_SECTOR]);
bool panic_decode(const u8 in[TRUST_SECTOR], panic_note_t *p);

u32  trust_fnv(const u8 *p, u32 n);
void trust_strcpy(char *dst, u32 cap, const char *src);   /* always terminated */

#endif
