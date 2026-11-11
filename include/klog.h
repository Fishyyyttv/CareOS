/* include/klog.h -- centralized kernel log + crash reports.
 *
 * Ring buffer of leveled, tagged records (syslog numbering). Everything the
 * kernel prints with serial_write() is also ingested (level inferred), so the
 * boot log is complete without touching every call site.
 *
 * Persistence: /var/log/kernel.log (this boot), /var/log/kernel.log.1 (previous
 * boot, rotated at startup), /var/log/boot.log (snapshot when boot finished).
 * Crash reports: /var/crash/<name>-<YYYYMMDD-HHMMSS>.txt  (STABLE FORMAT; Pip
 * and other tools may rely on it).  Files are written to ext2 (survive reboot)
 * and mirrored into the in-memory VFS so the Files app can see them. */
#ifndef CAREOS_KLOG_H
#define CAREOS_KLOG_H
#include "kernel.h"

#define KLOG_EMERG   0
#define KLOG_ALERT   1
#define KLOG_CRIT    2
#define KLOG_ERR     3
#define KLOG_WARNING 4
#define KLOG_NOTICE  5
#define KLOG_INFO    6
#define KLOG_DEBUG   7

#define KLOG_CRASH_DIR "/var/crash"
#define KLOG_LOG_DIR   "/var/log"

typedef struct {
    int         max_level;  /* show records with level <= max_level (-1 = all) */
    const char *tag;        /* exact tag match, or NULL                        */
    const char *grep;       /* case-sensitive substring of the message, or NULL*/
    u32         last_n;     /* only the newest N matches (0 = all)             */
} klog_filter_t;

void klog_init(void);
void klog(int level, const char *tag, const char *fmt, ...);
#define klog_err(tag, ...)  klog(KLOG_ERR,     tag, __VA_ARGS__)
#define klog_warn(tag, ...) klog(KLOG_WARNING, tag, __VA_ARGS__)
#define klog_info(tag, ...) klog(KLOG_INFO,    tag, __VA_ARGS__)
#define klog_dbg(tag, ...)  klog(KLOG_DEBUG,   tag, __VA_ARGS__)

/* Format matching records as text lines "[sssss.mmm] level tag     message".
 * If it doesn't fit, the OLDEST lines are dropped. Returns bytes written. */
u32  klog_read(char *buf, u32 max, const klog_filter_t *f);
u32  klog_count(void);
void klog_clear(void);
const char *klog_level_name(int level);
int  klog_level_from_name(const char *s);   /* -1 if unknown */
void klog_serial_hook(char c);              /* called by serial_putchar */

/* Persistence / crash reports. Only call these from task context (not IRQ). */
void klog_boot_online(void);   /* after ext2/vfs are up: rotate + load previous */
void klog_boot_done(void);     /* boot finished: write boot.log + kernel.log   */
int  klog_flush(void);         /* write kernel.log now; 0 = ok                 */
void klog_poll(void);          /* cheap; drains crash queue, periodic flush     */
u32  klog_prev_read(char *buf, u32 max);    /* previous boot's log text        */

/* Crash reports. log_crash_report() writes /var/crash/<name>-<time>.txt
 * synchronously (task context) and returns 0; path (if non-NULL) receives it. */
int  log_crash_report(const char *name, const char *reason,
                      const registers_t *r, char *path_out, u32 path_max);
void klog_fault_regs(const registers_t *r);              /* any CPU exception  */
void klog_user_crash(const registers_t *r);              /* ring-3 fault (IRQ-safe, queues) */
void klog_panic_report(u32 code, const char *msg);       /* kernel panic, best effort */

/* Syscall backends */
i32  klog_sys_log(u32 level, const char *user_msg);
i32  klog_sys_read(char *user_buf, u32 cap, u32 max_level);


/* Terminal front-end shared by dmesg and logview. argv[0] selects the
 * command. Returns a static, NUL-terminated buffer (valid until next call). */
const char *klog_command(int argc, char **argv);
#endif
