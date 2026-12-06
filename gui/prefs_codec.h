/* gui/prefs_codec.h -- the per-user preference file ~/.prefs (pure; host-tested
 * by tests/host/test_prefs_codec.c).
 *
 *   careos-prefs 1
 *   accent=2
 *   theme=0
 *   contrast=1
 *   text=115
 *   pointer=0
 *   transparency=0
 *   sum=1a2b3c4d
 *
 * The last line is an FNV-1a hash of every byte before it. A file that is
 * missing, has the wrong first line, or does not match its sum is not used at
 * all (defaults instead): a torn or half-edited file must never turn into a
 * half-applied mix of values. Unknown keys are skipped (a newer CareOS may
 * add some); out-of-range values are clamped. */
#ifndef CAREOS_PREFS_CODEC_H
#define CAREOS_PREFS_CODEC_H
#include "pure.h"

typedef struct {
    u32 accent;          /* accent index (0..accent_count-1, last = Auto) */
    u32 theme_mode;      /* 0 Dusk, 1 Daylight, 2 automatic */
    u32 contrast;        /* high contrast: 0 / 1 */
    u32 text_pct;        /* 100, 115 or 130 */
    u32 big_pointer;     /* 0 / 1 */
    u32 reduce_transparency; /* 0 / 1 */
} uprefs_t;

typedef enum {
    UP_OK = 0,           /* parsed and checked */
    UP_EMPTY,            /* no file / empty: defaults, nothing to log */
    UP_BAD_HEADER,       /* not a prefs file (or a future major version) */
    UP_BAD_SUM,          /* torn or edited: defaults */
} uprefs_status_t;

#define UPREFS_MAX 512u          /* serialized size is well under this */

void uprefs_defaults(uprefs_t *p);
void uprefs_clamp(uprefs_t *p, u32 accent_count);
u32  uprefs_serialize(const uprefs_t *p, char *out, u32 cap);   /* bytes written, 0 if cap is too small */
uprefs_status_t uprefs_parse(const char *buf, u32 len, u32 accent_count, uprefs_t *out);
const char *uprefs_status_name(uprefs_status_t s);
u32  uprefs_hash(const char *p, u32 len);

#endif
