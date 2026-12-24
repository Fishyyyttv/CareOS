/* gui/disksetup.c -- the system disk gets ready to hold /home (kernel/vfs.c, kernel/fs/mkfs.c).
 *
 * A disk nobody formatted keeps 48 KB of files at its end. Settings > Storage offers to set it
 * up; it is done a piece a frame, so the desktop goes on. Nobody's files move before all is
 * there, and the small store stays as it was. */
#include "gui.h"
#include "ui.h"
#include "../apps/settings_index.h"
#include "disksetup.h"

static bool s_busy, s_failed;

bool disk_setup_busy(u32 *pct) { if (pct) *pct = vfs_setup_percent(); return s_busy; }
bool disk_setup_failed(void) { return s_failed; }

static void finished(int r) {
    s_busy = false; s_failed = r < 0;
    if (r < 0) notify_push("Your disk was not set up", "Nothing on it was changed. Your files are where they were.", g_theme->error);
    else notify_push("Your disk is ready", "Your files are on it now, and there is room for many more.", g_theme->success);
}
void disk_setup_start(void) {
    if (s_busy) return;
    int r = vfs_setup_begin();
    if (r > 0) { s_busy = true; s_failed = false; } else finished(-1);
}
static void show_storage(u32 which) { (void)which; app_settings_show(SET_STORAGE); }

/* Once a frame, between two of them; true: something to draw. */
bool disk_setup_tick(void) {
    vfs_idle();
    if (s_busy) {
        u32 t0 = timer_ms(); int r;
        do r = vfs_setup_step(); while (r > 0 && timer_ms() - t0 < 6);
        if (r <= 0) finished(r);
        return true;
    }
    static bool s_told;                                      /* once a start: when something did not fit */
    if (!s_told && user_session_active() && vfs_home_lost()) {
        s_told = true;
        if (vfs_setup_possible(NULL)) notify_push_ex(APP_SETTINGS, "Not all your files are saved", "Your disk keeps only 48 KB until it is set up. What does not fit is gone after a restart.", "Show me", NULL, show_storage);
        else notify_push("Not all your files are saved", "There is no more room for them. They are gone after a restart.", g_theme->warning);
        return true;
    }
    return false;
}
