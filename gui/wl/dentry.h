/* CareOS gui/wl/dentry.h -- a Linux program's .desktop file: what it is called,
 * how it is started, its icon. Pure, host-tested. */
#ifndef CAREOS_DENTRY_H
#define CAREOS_DENTRY_H
#ifdef HOST_TEST
#include <stdint.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t i32;
#else
#include "kernel.h"
#endif
typedef struct {
    char id[64], name[64], comment[96], icon[128], exec[256], wmclass[64];
    bool shown;                               /* belongs in Home */
    bool multi;                               /* it can open a further window of itself */
} dentry_t;
bool dentry_parse(const char *id, const char *text, u32 len, dentry_t *out);   /* false: not a program */
/* The command without its %f, %u and such; words may be in double quotes. */
bool dentry_exec(const char *exec, const char *name, char *out, u32 cap);
bool dentry_is(const dentry_t *d, const char *app_id);                         /* a window with this app_id is its */
#endif
