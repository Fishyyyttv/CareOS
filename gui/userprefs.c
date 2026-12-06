/* gui/userprefs.c -- the signed-in user's ~/.prefs (format: gui/prefs_codec.h).
 *
 * Accent, theme mode, transparency and the accessibility settings used to be
 * either machine-wide (one raw settings blob for every account) or not kept
 * at all. They now follow the person: read at sign-in, written atomically
 * (temp file + journaled swap, kernel/vfs_atomic.c) whenever Settings changes
 * one. A file that is damaged is moved aside to ~/.prefs.damaged, logged, and
 * defaults are used, so a torn write can never apply half a set of values.
 *
 * What lives elsewhere, already per user: theme, wallpaper, font, pointer
 * speed, clock format (the account record, kernel/users.c); Night light and
 * shortcuts (~/.shell); keyboard layout (~/.carehub); Reduce motion (~/.flows). */
#include "kernel.h"
#include "gui.h"
#include "klog.h"
#include "prefs_codec.h"
#include "a11y.h"
#include "userprefs.h"

static uprefs_t s_up;
static bool     s_have;            /* s_up reflects this user's file */

static void capture(uprefs_t *p) {
    const careos_settings_t *c = settings_get();
    uprefs_defaults(p);
    p->accent = c->accent;
    p->theme_mode = c->theme_mode;
    p->reduce_transparency = c->reduce_transparency;
    p->contrast = theme_high_contrast() ? 1u : 0u;
    p->text_pct = a11y_text_scale();
    p->big_pointer = a11y_big_pointer() ? 1u : 0u;
    uprefs_clamp(p, theme_accent_count());
}

static void write_file(const uprefs_t *p) {
    char buf[UPREFS_MAX];
    u32 n = uprefs_serialize(p, buf, sizeof buf);
    if (!n) return;
    if (home_file_write_atomic(".prefs", buf, n) != (int)n)
        klog(KLOG_WARNING, "prefs", "could not save ~/.prefs");
}

void userprefs_apply(const uprefs_t *p) {
    const careos_settings_t *c = settings_get();
    if (c->accent != p->accent) settings_set_accent(p->accent);
    if (c->theme_mode != p->theme_mode) {
        settings_set_theme_mode(p->theme_mode);
        bool dark = p->theme_mode == 0;
        if (p->theme_mode == 2) { rtc_time_t t; clock_read_local(&t); dark = settings_auto_theme_dark(t.hour); }
        theme_switch(dark);
    }
    if ((c->reduce_transparency != 0) != (p->reduce_transparency != 0)) {
        settings_set_glass(c->glass_alpha_pct, p->reduce_transparency != 0);
        theme_set_glass(c->glass_alpha_pct, p->reduce_transparency != 0);
    }
    theme_set_high_contrast(p->contrast != 0);
    a11y_set_text_scale(p->text_pct);
    a11y_set_big_pointer(p->big_pointer != 0);
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

void userprefs_login(void) {
    s_have = false;
    fs_node_t *f = carehub_home_file(".prefs", false);
    uprefs_t p;
    uprefs_status_t st = f ? uprefs_parse(vfs_file_str(f), f->size, theme_accent_count(), &p)
                           : uprefs_parse(NULL, 0, 0, &p);
    if (st == UP_OK) {
        s_up = p; s_have = true;
        userprefs_apply(&p);
        klog(KLOG_INFO, "prefs", "~/.prefs loaded");
        return;
    }
    if (st != UP_EMPTY && f) {
        klog(KLOG_WARNING, "prefs", "~/.prefs is %s; using defaults (kept as ~/.prefs.damaged)", uprefs_status_name(st));
        fs_node_t *old = carehub_home_file(".prefs.damaged", false);
        if (old) vfs_delete(old);
        vfs_rename(f, ".prefs.damaged");
        uprefs_defaults(&p);
        userprefs_apply(&p);
        s_up = p; s_have = true;
        write_file(&p);
        return;
    }
    /* First sign-in with this feature: start from what the machine has now
     * (accent, theme, transparency), accessibility off. */
    capture(&p);
    p.contrast = 0; p.text_pct = 100; p.big_pointer = 0;
    userprefs_apply(&p);
    s_up = p; s_have = true;
    write_file(&p);
}

/* Accent and theme can also change outside Settings (Theme Studio, the
 * onboarding, recovery): the GUI loop calls this so ~/.prefs never lags
 * behind and the next sign-in does not undo such a change. */
void userprefs_tick(void) {
    static u32 last;
    u32 now = timer_ms();
    if (!s_have || now - last < 1000) return;
    last = now;
    userprefs_save();
}

void userprefs_save(void) {
    if (!s_have) return;               /* before sign-in: nobody's file to write */
    uprefs_t p; capture(&p);
    if (s_have && !kmemcmp(&p, &s_up, sizeof p)) return;
    s_up = p; s_have = true;
    write_file(&p);
}
