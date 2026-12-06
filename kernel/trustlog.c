/* kernel/trustlog.c -- the update history and the panic note (records in
 * kernel/trust_codec.h), kept in raw sectors 2 and 3 of the settings region.
 *
 * trustlog_boot() runs once at boot, right after settings_init(): it notes
 * this start of this build in the history and picks up a panic note left by
 * the previous boot. trustlog_panic_write() is called by crash_panic() with
 * interrupts off; it only formats a sector and writes it by ATA PIO polling
 * (settings storage is only used on ATA disks), so it does not depend on the
 * scheduler, the heap or a file system. */
#include "kernel.h"
#include "version.h"
#include "trust_codec.h"
#include "trustlog.h"

int settings_raw_read(u32 sector, void *buf512);           /* kernel/settings.c */
int settings_raw_write(u32 sector, const void *buf512);
void clock_read_local(rtc_time_t *out);                     /* gui/widgets.c */

#define SEC_HISTORY 2u
#define SEC_PANIC   3u

/* The build stamp. Makefile rebuilds this file on every link, so it names the
 * kernel image, not the day the file was last edited. */
static const char BUILD_STAMP[] = __DATE__ " " __TIME__;

static upd_hist_t   s_hist;
static bool         s_hist_ok;            /* storage present and the record usable */
static bool         s_new_build;
static panic_note_t s_panic;
static bool         s_panic_pending;
static bool         s_storage;            /* raw sectors readable at boot */
static u8           s_sec[TRUST_SECTOR];

static tstamp_t now_stamp(void) {
    rtc_time_t t; clock_read_local(&t);
    tstamp_t s = { t.year, t.month, t.day, t.hour, t.minute };
    return s;
}

const char *trustlog_build(void) { return BUILD_STAMP; }

void trustlog_boot(void) {
    upd_init(&s_hist);
    if (settings_raw_read(SEC_HISTORY, s_sec) != 0) {
        serial_write("[trust] no settings storage: update history and panic notes are off\n");
        return;
    }
    s_storage = true;
    if (!upd_decode(s_sec, &s_hist)) {
        /* Zeros (first boot with this feature) or a damaged record: start over. */
        bool blank = true;
        for (u32 i = 0; i < 16; i++) if (s_sec[i]) blank = false;
        if (!blank) serial_write("[trust] update history damaged; starting a new one\n");
    }
    s_new_build = upd_record_boot(&s_hist, CAREOS_VERSION, BUILD_STAMP, now_stamp());
    if (upd_encode(&s_hist, s_sec) && settings_raw_write(SEC_HISTORY, s_sec) == 0) s_hist_ok = true;
    {
        char b[96];
        ksprintf(b, "[trust] CareOS %s build %s%s\n", CAREOS_VERSION, BUILD_STAMP,
                 s_new_build ? " (first start of this build on this disk)" : "");
        serial_write(b);
    }

    if (settings_raw_read(SEC_PANIC, s_sec) == 0 && panic_decode(s_sec, &s_panic) && !s_panic.shown) {
        s_panic_pending = true;
        char b[160];
        ksprintf(b, "[trust] the previous boot ended in a kernel panic: %s (task %s)\n", s_panic.msg, s_panic.task);
        serial_write(b);
    }
}

const upd_hist_t *trustlog_history(void) { return s_hist_ok || s_hist.count ? &s_hist : 0; }
bool trustlog_new_build(void) { return s_new_build; }

bool trustlog_panic_pending(panic_note_t *out) {
    if (!s_panic_pending) return false;
    if (out) *out = s_panic;
    return true;
}

void trustlog_panic_ack(void) {
    if (!s_panic_pending) return;
    s_panic_pending = false;
    s_panic.shown = 1;
    if (panic_encode(&s_panic, s_sec)) settings_raw_write(SEC_PANIC, s_sec);
}

/* Called from crash_panic() (interrupts off). Best effort, never recursive. */
void trustlog_panic_write(u32 code, const char *msg, u32 vector, u64 rip, u64 cr2, const char *task) {
    static int once;
    if (once++ || !s_storage) return;
    panic_note_t p;
    kmemset(&p, 0, sizeof p);
    p.code = code; p.vector = vector; p.rip = rip; p.cr2 = cr2;
    p.when = now_stamp();
    trust_strcpy(p.task, sizeof p.task, task ? task : "");
    trust_strcpy(p.msg, sizeof p.msg, msg ? msg : "(no message)");
    trust_strcpy(p.version, sizeof p.version, CAREOS_VERSION);
    static u8 sec[TRUST_SECTOR];
    if (panic_encode(&p, sec)) settings_raw_write(SEC_PANIC, sec);
}

#ifdef CAREOS_QA_AUTOLOGIN
/* QA only: pretend the last boot panicked, to see the notice. */
void trustlog_qa_fake_panic(void) {
    kmemset(&s_panic, 0, sizeof s_panic);
    s_panic.code = 0x10E; s_panic.vector = 14; s_panic.rip = 0xffffffff80104242ull;
    s_panic.when = now_stamp();
    trust_strcpy(s_panic.task, sizeof s_panic.task, "gui");
    trust_strcpy(s_panic.msg, sizeof s_panic.msg, "Page Fault (QA test note)");
    trust_strcpy(s_panic.version, sizeof s_panic.version, CAREOS_VERSION);
    s_panic_pending = true;
}
#endif
