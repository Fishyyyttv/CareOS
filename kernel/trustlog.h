/* kernel/trustlog.h -- update history and panic note (see trustlog.c). */
#ifndef CAREOS_TRUSTLOG_H
#define CAREOS_TRUSTLOG_H
#include "trust_codec.h"

void              trustlog_boot(void);                 /* once, after settings_init() */
const char       *trustlog_build(void);                /* this kernel's build stamp */
const upd_hist_t *trustlog_history(void);              /* NULL without settings storage */
bool              trustlog_new_build(void);            /* this build started here for the first time */
bool              trustlog_panic_pending(panic_note_t *out);   /* last boot panicked, not yet shown */
void              trustlog_panic_ack(void);            /* shown: never again */
void              trustlog_panic_write(u32 code, const char *msg, u32 vector, u64 rip, u64 cr2, const char *task);

#endif
