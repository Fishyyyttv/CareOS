/* apps/fpath.h -- path and text helpers for Files (pure; tests/host/test_fpath.c). */
#ifndef CAREOS_FPATH_H
#define CAREOS_FPATH_H
#include "pure.h"

#define FP_MAX 256

/* One breadcrumb: the label shown and the absolute path it jumps to. */
typedef struct { char label[64]; char path[FP_MAX]; } fp_crumb_t;

/* Crumbs for an absolute path. Inside `home` the first crumb is "Home"
 * (path = home), otherwise "CareOS disk" (path "/"). Returns the count
 * (at most max); a path deeper than max keeps the LAST max-1 crumbs after
 * the first. */
u32  fp_crumbs(const char *path, const char *home, fp_crumb_t *out, u32 max);

/* A path typed into the bar, made absolute and tidy: "~" and "~/x" are the
 * home folder, a relative path is taken from cur, "." and ".." and repeated
 * or trailing slashes are folded. ".." at the root stays at the root.
 * False when the result does not fit. */
bool fp_resolve(const char *cur, const char *home, const char *typed, char *out, u32 max);

/* "0 bytes", "1 byte", "900 bytes", "1.5 KB", "12 KB", "3.4 MB", "1.2 GB". */
void fp_size(u64 bytes, char *out);

/* Case-insensitive search for needle in buf[0..len); offset or -1. */
i32  fp_find_ci(const char *buf, u32 len, const char *needle);
/* Case-insensitive "contains" for NUL-terminated names. */
bool fp_name_has(const char *name, const char *needle);

/* Unix seconds (UTC) to "2026-12-05 14:03". 0 gives "". */
void fp_date(u32 unix_s, char *out);

/* 0755 -> "rwxr-xr-x" (9 chars + NUL). */
void fp_perms(u32 mode, char *out);

/* The line around offset `at` in buf (for a search hit), at most max-1
 * characters, tabs as spaces, trimmed. */
void fp_snippet(const char *buf, u32 len, i32 at, char *out, u32 max);

/* Civil date and time (UTC) to Unix seconds; 0 before 1970. */
u32  fp_unix(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s);

#endif
