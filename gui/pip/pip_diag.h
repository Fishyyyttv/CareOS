/* gui/pip/pip_diag.h -- Pip's crash-report diagnosis (pure, host-tested).
 *
 * Crash reports live in /var/crash/<name>-<time>.txt (the convention; <time> is
 * any sortable stamp, e.g. 20261108T1432). The body is "key: value" lines;
 * recognised keys (case-insensitive, all optional):
 *   process / app / name, signal / reason / fault / exception, rip / ip,
 *   address / cr2 / fault address, time, message, and any line starting with
 *   "#" or "bt:" / "at " as a backtrace frame.
 * pip_diag_report() turns one report into a plain-language explanation. It
 * only reads text it is given; it never touches the system. */
#ifndef CAREOS_PIP_DIAG_H
#define CAREOS_PIP_DIAG_H
#include "pure.h"

typedef enum {
    PD_UNKNOWN = 0, PD_NULL_DEREF, PD_BAD_POINTER, PD_STACK_OVERFLOW, PD_OOM, PD_DIV_ZERO,
    PD_BAD_OPCODE, PD_PROTECTION, PD_ABORT, PD_HANG
} pip_diag_kind_t;

typedef struct {
    char proc[32];
    char reason[64];
    char rip[24];
    char addr[24];
    char frame[64];            /* first backtrace frame */
    u32  nframes;
    pip_diag_kind_t kind;
} pip_crash_t;

void        pip_diag_parse(const char *text, pip_crash_t *out);
/* Plain-language explanation + suggestion. */
u32         pip_diag_explain(const pip_crash_t *c, char *out, u32 cap);

/* Crash file names: "browser-20261108T1432.txt". Returns false if not a report name.
 * `proc` receives "browser" and `stamp` "20261108T1432". */
bool        pip_diag_name_split(const char *file, char *proc, u32 pcap, char *stamp, u32 scap);
/* Does a process name match the user's wording ("browser" matches "careos-browser")? */
bool        pip_diag_proc_matches(const char *proc, const char *want);
/* Of two stamps, is `a` newer than `b`? (lexicographic) */
bool        pip_diag_newer(const char *a, const char *b);

#endif
