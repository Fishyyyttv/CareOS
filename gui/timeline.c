/* gui/timeline.c -- the live Activity Timeline: one global log, persisted in
 * ~/.timeline, fed by the window manager (app opens) and the file apps. All
 * policy (opt-in, pause, exclusions, retention, path stripping) lives in
 * kernel/timeline_core.c; this file only supplies the clock and the disk. */
#include "kernel.h"
#include "gui.h"
#include "../kernel/timeline_core.h"
#include "timeline.h"

static tl_t g_tl;
static bool g_dirty;
static u32  g_last_save_ms, g_last_prune_ms;

tl_t *timeline_get(void) { return &g_tl; }
void  timeline_mark_dirty(void) { g_dirty = true; }

u32 timeline_now(void) {
    rtc_time_t t; clock_read_local(&t);
    return tl_epoch(t.year, t.month, t.day, t.hour, t.minute, t.second);
}

void timeline_load(void) {
    tl_init(&g_tl);
    fs_node_t *f = carehub_home_file(".timeline", false);
    if (f && f->size) tl_parse(&g_tl, vfs_file_str(f), f->size);
    tl_prune(&g_tl, timeline_now());
    g_dirty = false; g_last_save_ms = timer_ms();
}

void timeline_save(void) {
    g_dirty = false; g_last_save_ms = timer_ms();
    fs_node_t *f = carehub_home_file(".timeline", true);
    if (!f) return;
    static char buf[TL_MAX * 120 + 1024];
    u32 n = tl_serialize(&g_tl, buf, sizeof buf);
    vfs_write(f, buf, n);
}

void timeline_note(u32 kind, const char *app, const char *text) {
    if (!tl_active(&g_tl, kind)) return;
    if (tl_record(&g_tl, timeline_now(), kind, app, text)) g_dirty = true;
}

void timeline_tick(void) {
    u32 ms = timer_ms();
    if (ms - g_last_prune_ms > 60000u) { g_last_prune_ms = ms; if (tl_prune(&g_tl, timeline_now())) g_dirty = true; }
    if (g_dirty && ms - g_last_save_ms > 15000u) timeline_save();
}
