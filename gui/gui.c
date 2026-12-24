/* =============================================================================
 * CareOS gui/gui.c -- main GUI entry point with splash, login, and desktop
 * ============================================================================= */
#include "theme.h"
#include "par.h"
#include "livewall.h"
#include "rest_path.h"
#include "scale.h"
#include "vtext.h"
#include "motion.h"
#include "theme_defaults.h"
#include "canvas.h"
#include "pip/pip.h"
#include "../apps/media_play.h"
#ifdef CAREOS_QA_WEB
#include "../apps/qa_web_cfg.h"
#endif

i32 g_pointer_x, g_pointer_y;      /* where the pointer is, for hover effects in apps */
#include "pip/pip.h"
#include "careflow/careflow_runner.h"
#include "clipboard.h"
#include "ctxmenu.h"
#include "deskdrag.h"
#include "dnd.h"
#include "fassoc.h"
#include "shellext.h"
#include "mixer.h"
#include "kernel.h"
#include "../kernel/recovery.h"
#include "gui.h"
#include "../apps/clock_tools.h"
#include "audio_mixer.h"
#include "ui.h"
#include "session/session.h"
#include "image.h"
#include "resource_cache.h"
#include "icon.h"
#include "perf.h"
#include "klog.h"
#include "keychord.h"
#include "desktops.h"
#include "shellprefs.h"
#include "damage.h"
#include "latecursor.h"
#include "inspect.h"
#include "nightlight.h"
#include "alttab.h"
#include "snap_assist.h"
#include "appguard.h"       /* trust: crash dialog, panic note, QA fault keys */
#include "userprefs.h"
#include "a11y.h"
#include "widgethost.h"
#include "careshell.h"
#include "curtain.h"
#include "wallpics.h"
#include "looks_apply.h"
#include "wl/wl_careos.h"
#include "webopen.h"


/* Set by the launcher's footer session buttons (Lock / Log Out / Switch);
   consumed once per frame at the top of gui_run()'s main loop. */
volatile session_action_t g_session_action = SESSION_ACT_NONE;

static i32 ui_clampi(i32 v, i32 lo, i32 hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void gui_init(u32 *fb, u32 w, u32 h, u32 pitch) {
    serial_write("  [gui_init] gfx_init\n");
    gfx_init(fb, w, h, pitch);

    /* Load default theme based on settings */
    {
        const careos_settings_t *cfg = settings_get();
        theme_switch(cfg ? (cfg->theme == 0) : true);
    }

    /* Before mouse/wm so the first painted frame already has its artwork.
     * Publishes /system/icons and /system/wallpapers and starts the cache. */
    serial_write("  [gui_init] resources_init\n");
    resources_init();

    serial_write("  [gui_init] mouse_init\n");
    mouse_init();
    serial_write("  [gui_init] wm_init\n");
    wm_init();
    serial_write("  [gui_init] done\n");
}

#define LIVE_FROST_MS 4000u

static void draw_elite_wallpaper(void) {
    i32 sw = (i32)SCREEN_W;
    i32 sh = (i32)SCREEN_H;

    /* The selected background: the procedural Care one, or a photo slot.
     * wallpaper_draw() cover-fits photos, so they need no particular aspect
     * ratio and survive a resolution change without reloading. */
    if (wallpaper_draw(0, 0, sw, sh)) return;
    /* No artwork for the chosen slot: fall back to the Care background. */
    wallpaper_care_draw(0, 0, sw, sh);
}

void gui_wallpaper_draw(void) { draw_elite_wallpaper(); }

/* =============================================================================
 * Shell state shared with the Shelf and the Panel (gui/taskbar.c)
 * ============================================================================= */
static int  s_brightness = 100;      /* 10% to 100%, software dimming (persisted) */

void gui_set_brightness_live(u32 pct) {
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    s_brightness = (int)pct;
}
u32  gui_brightness(void) { return (u32)s_brightness; }
void gui_brightness_set(u32 pct) { gui_set_brightness_live(pct); }

/* The Shelf and its popovers (gui/taskbar.c). */
bool shelf_handle_mouse(mouse_t *m);
void shelf_popovers_draw(void);
void shelf_close_popovers(void);
bool shelf_popover_open(void);
bool shelf_key(char c);

/* Read one key, collapsing the driver's "ESC [ X" navigation sequences into a
 * single KEY_NAV_* code. The driver pushes all three bytes from one IRQ, so if
 * '[' is not already queued behind the ESC it was a genuine Escape press. */
char gui_read_key(void) {
    keyboard_with_key();
    char c = keyboard_getchar();
    if (c != 0x1B || keyboard_peekchar() != '[') return c;
    keyboard_getchar();                               /* '[' */
    char f = keyboard_haschar() ? keyboard_getchar() : 0;
    switch (f) {
    case 'A': return (char)KEY_NAV_UP;
    case 'B': return (char)KEY_NAV_DOWN;
    case 'C': return (char)KEY_NAV_RIGHT;
    case 'D': return (char)KEY_NAV_LEFT;
    case 'H': return (char)KEY_NAV_HOME;
    case 'F': return (char)KEY_NAV_END;
    case '5': if (keyboard_peekchar() == '~') keyboard_getchar(); return (char)KEY_NAV_PGUP;
    case '6': if (keyboard_peekchar() == '~') keyboard_getchar(); return (char)KEY_NAV_PGDN;
    default:  return 0;                               /* unknown: drop */
    }
}

/* Honoured by the desktop loop: lock the session on the next iteration. */
volatile bool g_lock_request = false;
static void shell_draw_all(mouse_t *mouse);
void gui_desktop_fade_in(mouse_t *m);
static void desktop_fade_in(mouse_t *mouse) { gui_desktop_fade_in(mouse); }
void gui_desktop_fade_in(mouse_t *mouse) {
    gfx_present_settle();
    for (int step = 10; step >= 0; step--) {
        gui_wallpaper_draw();
        desktop_draw();
        wm_draw_all();
        shell_draw_all(mouse);
        gfx_rect_blend(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, COL_BLACK, (u8)(step * 22));
        mouse_draw_cursor(mouse->x, mouse->y);
        gfx_flip();
        timer_wait(14);
    }
}

/* -- The rest screen (away from the keyboard) ------------------------------------
 * After five idle minutes: the theme's accent as slow mist, dimmed, with the time
 * and the date large and quiet. The clock drifts over minutes so nothing burns
 * in; with Reduce motion the mist stands still and the clock steps once a minute.
 * It fades in from the desktop through dark, and any key, click or real mouse
 * movement ends it, as before. About 25 pictures a second, each costed once in
 * the serial log. */
static void run_rest_screen(mouse_t *mouse) {
    gfx_present_settle();                  /* it paints the screen buffer at once */
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    bool still = motion_reduced();
    i32 qw = (sw + 3) / 4, qh = (sh + 3) / 4;                    /* the mist is worked out at a quarter size, as on the desktop */
    u32 *was = (u32 *)kmalloc((size_t)sw * sh * 4u), *bg = (u32 *)kmalloc((size_t)sw * sh * 4u), *q = (u32 *)kmalloc((size_t)qw * qh * 4u);
    if (was) gfx_screen_copy(was);
    u32 accent = g_theme->ac, start = timer_ms(), frames = 0, sum_us = 0, worst_us = 0;
    bool have_bg = false;
    const vstyle_t BIG = { VF_DISPLAY_BIG, sh / 6, -20 }, SMALL = { VF_UI, sh / 38 > 14 ? sh / 38 : 14, 0 };
    bool vt = vtext_ready(VF_DISPLAY_BIG) && vtext_ready(VF_UI);
    static const char *const DAY[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *const MON[12] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                         "September", "October", "November", "December" };

    mouse_update(mouse);
    keyboard_flush();
    i32 last_lx = mouse->x, last_ly = mouse->y;

    while (1) {
        if (keyboard_haschar()) { keyboard_flush(); break; }
        mouse_update(mouse);
        if (mouse->left_clicked || mouse->right_clicked || kabs(mouse->x - last_lx) > 10 || kabs(mouse->y - last_ly) > 10) break;
        u32 t0 = timer_ms(), el = t0 - start;
        u64 c0 = perf_now_us();
        u32 f = rest_fade(el, still);

        if (f < 128 && was) {                                     /* the desktop sinks into the dark */
            gfx_blit_argb(0, 0, was, sw, sh, 0, 0, sw, sh);
            gfx_rect_blend(0, 0, sw, sh, CD_VEIL, (u8)(f * 2));
        } else {
#ifdef CAREOS_QA_REST
            u64 q0 = perf_now_us();
#endif
            if (bg && q && (!have_bg || !still)) {
                have_bg = livewall_draw(q, qw, qh, LIVE_MIST, true, accent, still ? LIVE_T0 : LIVE_T0 + el / 2);
                /* dimmed here, sixteen times fewer pixels than on the screen: calmer, and the clock reads */
                const u32 vr = CD_VEIL >> 16 & 255, vg = CD_VEIL >> 8 & 255, vb = CD_VEIL & 255, A = 96;
                for (i32 i = 0; have_bg && i < qw * qh; i++) {
                    u32 c = q[i];
                    q[i] = (((c >> 16 & 255) * (255 - A) + vr * A) / 255) << 16 | (((c >> 8 & 255) * (255 - A) + vg * A) / 255) << 8 |
                           (((c & 255) * (255 - A) + vb * A) / 255);
                }
                if (have_bg) have_bg = scale_bilinear(bg, (u32)sw, (blit_box_t){ 0, 0, sw, sh }, q, qw, qh, (u32)qw, -24576, -24576, 16384, 16384);
            }
#ifdef CAREOS_QA_REST
            u64 q1 = perf_now_us();
#endif
            if (have_bg) gfx_blit_argb(0, 0, bg, sw, sh, 0, 0, sw, sh);
            else gfx_rect(0, 0, sw, sh, CD_DUSK_BG);
#ifdef CAREOS_QA_REST
            u64 q2 = perf_now_us();
#endif
#ifdef CAREOS_QA_REST
            u64 q3 = perf_now_us();
            static u32 qa[4], qn;
            qa[0] += (u32)(q1 - q0); qa[1] += (u32)(q2 - q1); qa[2] += (u32)(q3 - q2);
            if (++qn == 64) { char b[96]; ksprintf(b, "[rest] mist %u blit %u veil %u us\n", qa[0] / 64, qa[1] / 64, qa[2] / 64); serial_write(b); }
#endif

            rtc_time_t t; clock_read_local(&t);
            const careos_settings_t *cfg = settings_get();
            char hm[8], date[48];
            u32 hr = t.hour;
            if (!cfg->clock_24h) { hr %= 12; if (!hr) hr = 12; }
            ksprintf(hm, cfg->clock_24h ? "%02u:%02u" : "%u:%02u", hr, (u32)t.minute);
            i32 wd = clock_day_of_week(t.year, t.month, t.day);
            ksprintf(date, "%s, %u %s", DAY[wd >= 0 && wd < 7 ? wd : 0], (u32)t.day, MON[t.month >= 1 && t.month <= 12 ? t.month - 1 : 0]);
            i32 bw, bh, x, y, dh;
            if (vt) {
                const char *ap = cfg->clock_24h ? "" : t.hour < 12 ? "AM" : "PM";
                i32 gap = ap[0] ? SMALL.px / 2 : 0, wa = ap[0] ? vtext_width(SMALL, ap) + gap : 0;
                i32 w1 = vtext_width(BIG, hm) + wa, w2 = vtext_width(SMALL, date);
                bw = w1 > w2 ? w1 : w2; dh = vtext_line_h(SMALL); bh = vtext_line_h(BIG) + dh;
                rest_place(el, sw, sh, bw, bh, still, &x, &y);
                i32 base = y + vtext_cap_h(BIG) + (vtext_line_h(BIG) - vtext_cap_h(BIG)) / 2, tx = x + (bw - w1) / 2;
                vtext_base(BIG, tx, base, hm, CD_DUSK_INK);
                if (ap[0]) vtext_base(SMALL, tx + w1 - wa + gap, base, ap, CD_DUSK_INK2);
                vtext_at(SMALL, x + (bw - w2) / 2, y + bh - dh, date, CD_DUSK_INK2);
            } else {
                bw = gfx_str_role_width(date, FONT_ROLE_UI, 1, FONT_W_BOLD); bh = 60;
                rest_place(el, sw, sh, bw, bh, still, &x, &y);
                gfx_str_role(x, y, hm, CD_DUSK_INK, FONT_ROLE_UI, 1, FONT_W_BOLD);
                gfx_str_role(x, y + 30, date, CD_DUSK_INK2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            }
            if (f < 255) gfx_rect_blend(0, 0, sw, sh, CD_VEIL, (u8)((255 - f) * 2 > 255 ? 255 : (255 - f) * 2));
        }
#ifdef CAREOS_QA_REST
        u64 qf = perf_now_us();
#endif
        gfx_flip();
#ifdef CAREOS_QA_REST
        { static u32 fs, fn; fs += (u32)(perf_now_us() - qf); if (++fn == 64) { char b[48]; ksprintf(b, "[rest] flip %u us\n", fs / 64); serial_write(b); } }
#endif

        u32 us = (u32)(perf_now_us() - c0);
        if (f == 255) { sum_us += us; if (us > worst_us) worst_us = us; if (++frames == 64) {
            char b[96]; ksprintf(b, "[rest] %u us a picture, worst %u us\n", sum_us / 64, worst_us); serial_write(b);
        } }
        u32 spent = timer_ms() - t0;
        timer_wait(spent < 40 ? 40 - spent : 1);                  /* about 25 a second; still: the same */
    }
    if (was) kfree(was);
    if (bg) kfree(bg);
    if (q) kfree(q);
}

/* -- Desktop scene -----------------------------------------------------------
 * One desktop's content: wallpaper, sidebar and widgets (cached) with its
 * windows on top. The dock, top bar and overlays are drawn by the caller, so a
 * desktop switch can slide just the scene while the chrome stays put. */
/* The desktop backdrop (wallpaper + frosted sidebar + widget panels) is
 * expensive to composite -- a per-frame blur and soft shadow. It only
 * changes when the chrome does: the clock/meters tick (~2 Hz here), the
 * pointer hovers the sidebar or widgets, or the theme changes. Cache the
 * composited backdrop and blit it (one memcpy) on every other frame;
 * windows/taskbar/cursor still draw on top at full rate. This is what makes
 * dragging and typing smooth instead of paying ~700 Mcyc of blur each frame.
 * Rebuild only when the layer would look different: at once for hover, hero
 * visibility, theme or a widget drag; at most once a second for the clock and
 * meters. A timer-driven rebuild every 500 ms used to put a slow frame into
 * every half second. */
static bool s_hover_on_shelf = false;     /* the pointer was over the Shelf last pass */
static u32 s_bd_last_ms = 0, s_bd_instant = 0xFFFFFFFFu, s_bd_slow = 0xFFFFFFFFu;

/* Would the backdrop be rebuilt this frame? A rebuild has to be a whole frame:
 * the cache is captured from it (v0.10 partial frames ask before composing). */
static bool backdrop_rebuild_due(u32 now) {
    u32 instant = desktop_layer_key() ^ (g_theme->is_dark ? 0x80000000u : 0u) ^ (glass_on() ? 0x40000000u : 0u);
    return widgets_dragging() || instant != s_bd_instant ||
           (widgets_layer_key() != s_bd_slow && now - s_bd_last_ms >= 1000);
}

/* The backdrop alone (kept cached). Overview covers the windows with its
 * thumbnails, so while it is up only this layer is needed underneath.
 * shows: the parts to paint when the cached picture is used, or NULL for all. */
static struct { bool due, gave_up; u32 pace, last_ms, frost_ms, sum_us, n, drawn, draw_us, worst_us, style; } s_live = { .pace = 32 };

static void render_backdrop(mouse_t *mouse, u32 now, const blit_region_t *shows) {
    u32 instant = desktop_layer_key() ^ (g_theme->is_dark ? 0x80000000u : 0u) ^ (glass_on() ? 0x40000000u : 0u);
    u32 slow = widgets_layer_key();
    /* A partial pass never rebuilds (the frame decision upgrades to a whole
     * frame when a rebuild is due), and leaves the keys for that frame. */
    bool rebuild = !gfx_frame_partial() && (s_live.due || backdrop_rebuild_due(now));
    if (!gfx_frame_partial()) s_bd_instant = instant;
    if (rebuild) s_bd_slow = slow;

    if (rebuild || !(shows ? gfx_desktop_cache_blit_region(shows) : gfx_desktop_cache_blit())) {
        if (!gfx_frame_partial() && wallpaper_is_live() && wallpaper_live_draw()) {
            /* Glass keeps its blurred copy for a few seconds: every window is put together
             * anew for another one, and through the tint the difference cannot be seen. */
            if (!gfx_wallpaper_cache_valid() || (glass_on() && now - s_live.frost_ms >= LIVE_FROST_MS)) { gfx_wallpaper_cache_capture(); s_live.frost_ms = now; }
        } else if (!gfx_wallpaper_cache_blit()) {
            draw_elite_wallpaper();
            gfx_wallpaper_cache_capture();
        }
        s_live.due = false;
        desktop_draw();
        widgets_draw(mouse);
        widgethost_bake();
        gfx_desktop_cache_capture();
        s_bd_last_ms = now;
    }
}

static bool scene_slide_active(void);
static bool fade_on(void);
/* Is enough of it in sight? A filled window leaves only its round corners and what
 * shines through the bars, and that is not worth a whole frame thirty times a second. */
static bool live_seen(void) {
    rect_t f = shell_free(); i32 k = CDL_R_WINDOW + 2;
    return wm_backdrop_seen(rect_make(f.x + k, f.y + k, f.w - 2 * k, f.h - 2 * k));
}
/* A background that moves (gui/livewall.h): asks for a whole frame when its next
 * picture is due. It rests whenever nobody would see it, and while something else
 * needs the frame: a window being dragged, the camera, a fade, a Flow change. */
static bool live_tick(u32 now) {
    if (!wallpaper_is_live()) { s_live.gave_up = false; s_live.pace = 32; s_live.drawn = 0; return false; }
    if (s_live.style != wallpaper_style()) { s_live.style = wallpaper_style(); s_live.gave_up = false; s_live.pace = 32; s_live.n = s_live.sum_us = s_live.drawn = 0; }
    u32 gone = now - s_live.last_ms;
    if (gone + 4 < s_live.pace) return false;                      /* the beat comes every 16 ms, not exactly */
    bool rest = s_live.gave_up || motion_reduced() || canvas_moving() || wm_busy() || fade_on() || scene_slide_active() || overview_visible() ||
                launcher_open || launcher_animating() || wm_direct_active() || !live_seen();
    s_live.last_ms = now;
    if (rest) return false;
    wallpaper_live_step(gone > 2 * s_live.pace ? s_live.pace : gone);
    s_live.due = true;
    gui_damage(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    return true;
}
/* After the flip of a frame with a new picture in it: how the machine copes. */
static void live_note(u32 us) {
    s_live.sum_us += us; s_live.drawn++;
    if (us > s_live.worst_us) s_live.worst_us = us;
    if (++s_live.n < 16) return;
    u32 mean = s_live.sum_us / s_live.n, pace = livewall_pace(mean, s_live.pace);
    if (pace != s_live.pace || s_live.drawn == 64) {
        char b[128];
        ksprintf(b, "[wall] moving: %u us a frame, worst %u us, every %u ms%s\n", mean, s_live.worst_us, pace, pace ? "" : ": too slow, it rests");
        serial_write(b);
    }
    if (pace) s_live.pace = pace; else s_live.gave_up = true;
    s_live.n = s_live.sum_us = s_live.worst_us = 0;
}
bool gui_wall_gave_up(void) { return s_live.gave_up; }

static void render_scene(mouse_t *mouse, u32 now) {
    wm_plan_frame();
    render_backdrop(mouse, now, wm_plan_backdrop());
    wm_draw_all();
}

/* -- Theme fade ------------------------------------------------------------------
 * A new theme, wallpaper or token: the finished picture on the screen is kept,
 * everything is drawn once in its new colours, and the old picture melts away
 * over it. Only the first frame pays for redrawing; what follows is the usual
 * frame and one mix. Windows stay live underneath. */
#define FADE_MS 300u
static struct { u32 *old; u32 w, h, t, last_ms, frames, sum_us, worst_us, first_us; bool drawn; } s_fade;
static bool s_desktop_up;                         /* the desktop loop is what draws */

static bool scene_slide_active(void);
static bool fade_on(void) { return s_fade.old != NULL; }
static void fade_end(void) { if (s_fade.old) kfree(s_fade.old); s_fade.old = NULL; }

void gui_fade_begin(void) {
    if (!s_desktop_up || !canvas_on() || motion_reduced() || wm_direct_active()) return;
    if (s_fade.old && !s_fade.drawn) return;      /* one change, told twice */
    if (s_fade.old && (s_fade.w != SCREEN_W || s_fade.h != SCREEN_H)) fade_end();
    if (!s_fade.old) s_fade.old = (u32 *)kmalloc((size_t)SCREEN_W * SCREEN_H * 4u);
    if (!s_fade.old) return;                      /* no memory: it changes at once */
    gfx_screen_copy(s_fade.old);
    latecursor_lift(s_fade.old);
    s_fade.w = SCREEN_W; s_fade.h = SCREEN_H;
    s_fade.t = s_fade.frames = s_fade.sum_us = s_fade.worst_us = s_fade.first_us = 0; s_fade.drawn = false;
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

static void fade_draw(void) {
    if (!s_fade.old) return;
    if (s_fade.w != SCREEN_W || s_fade.h != SCREEN_H || scene_slide_active()) { fade_end(); return; }
    u32 now = timer_ms();
    s_fade.t += s_fade.drawn ? motion_step_dt(now - s_fade.last_ms) : GUI_FRAME_MIN_MS;    /* the slow first frame is not motion time */
    s_fade.last_ms = now; s_fade.drawn = true;
    i32 p = motion_ease(s_fade.t, FADE_MS);
    if (p >= SPRING_ONE) return;                  /* fade_note() ends it, with the frame's time */
    gfx_fade_from(s_fade.old, (u8)((i64)p * 255 / SPRING_ONE));
}
/* After the flip: what the frame took. */
static void fade_note(u64 us) {
    if (!s_fade.old || !s_fade.drawn) return;
    if (!s_fade.frames++) s_fade.first_us = (u32)us;
    else { s_fade.sum_us += (u32)us; if (us > s_fade.worst_us) s_fade.worst_us = (u32)us; }
    if (motion_ease(s_fade.t, FADE_MS) < SPRING_ONE) return;
    char b[160];
    ksprintf(b, "[theme] fade: %u frames, first %u us, then mean %u us, worst %u us; palette %u us\n", s_fade.frames, s_fade.first_us,
             s_fade.frames > 1 ? s_fade.sum_us / (s_fade.frames - 1) : 0, s_fade.worst_us, theme_palette_us());
    serial_write(b);
    fade_end();
}

/* -- The Flow switch --------------------------------------------------------------
 * Three bands sweep over the old Flow and leave the new one (gui/curtain.h), from
 * the side the new one lies on. Both are pictures, taken before the first frame. */
static struct { bool active; u32 *from, *to; bool back; u32 band[3], t, last_ms, frames, sum_us, worst_us; } s_slide;

static void slide_end(void) {
    if (s_slide.from) kfree(s_slide.from);
    if (s_slide.to) kfree(s_slide.to);
    s_slide.from = s_slide.to = NULL;
    s_slide.active = false;
}

static u32 *scene_snapshot(mouse_t *mouse, u32 now) {
    size_t n = (size_t)SCREEN_W * SCREEN_H;
    u32 *px = (u32 *)kmalloc(n * 4);
    if (!px) return NULL;
    render_scene(mouse, now);
    gfx_snapshot_rect(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, px);
    return px;
}

static void scene_slide_begin(mouse_t *mouse, u32 now) {
    u32 from, to = g_current_desktop;
    if (!wm_desktop_switch_pending(&from)) return;
    if (s_slide.active) slide_end();
    if (motion_reduced()) {                         /* no curtain: just the new Flow */
        gfx_wallpaper_cache_invalidate();
        gfx_desktop_cache_invalidate();
        return;
    }
    bool ov = overview_visible();                   /* a card there was clicked: it sweeps over Overview too */
    /* The old Flow leaves in its own colour; the switch has already put on the new one. */
    u32 ac = theme_get_accent(), ac_was = wm_flow_follow() ? wm_flow_accent(from) : ac;
    bool dye = !ov && ac_was != ac;
    if (dye) { theme_set_accent(ac_was); gfx_wallpaper_cache_invalidate(); gfx_desktop_cache_invalidate(); }
    g_current_desktop = from;
    canvas_flow_enter(from);                        /* the camera is already there */
    u32 *a = ov ? (u32 *)kmalloc((size_t)SCREEN_W * SCREEN_H * 4u) : scene_snapshot(mouse, now);
    if (ov && a) { gfx_screen_copy(a); latecursor_lift(a); }
    canvas_flow_enter(to);
    g_current_desktop = to;
    if (dye) theme_set_accent(ac);
    gfx_wallpaper_cache_invalidate();               /* the new desktop has its own tint */
    gfx_desktop_cache_invalidate();
    if (ov) overview_drop();
    u32 *b = scene_snapshot(mouse, now);            /* leaves the new scene drawn and cached */
    if (!a || !b) { if (a) kfree(a); if (b) kfree(b); return; }   /* no memory: switch without sliding */
    s_slide.from = a; s_slide.to = b;
    s_slide.back = to < from;
    s_slide.band[0] = theme_accent_color(wm_flow_accent(to), g_theme->is_dark);      /* the Flow it goes to */
    s_slide.band[1] = theme_neutral(CD_CURTAIN_MID);
    s_slide.band[2] = theme_neutral(CD_CURTAIN_DARK);
    s_slide.t = s_slide.frames = s_slide.sum_us = s_slide.worst_us = 0;
    s_slide.last_ms = timer_ms();                   /* after the snapshots: they are not motion time */
    s_slide.active = true;
    (void)now;
}

static bool scene_slide_active(void) { return s_slide.active; }

static void scene_slide_draw(void) {
    u32 now = timer_ms();
    u64 t0 = perf_now_us();
    s_slide.t += motion_step_dt(now - s_slide.last_ms);
    s_slide.last_ms = now;
    i32 w = (i32)SCREEN_W, h = (i32)SCREEN_H;
    curtain_t c;
    curtain_at(&c, s_slide.t, w, h);
    for (i32 y = 0; y < h; y++)
        curtain_paint(&c, y, 0, w, s_slide.back, s_slide.from + (size_t)(u32)y * SCREEN_W, s_slide.to + (size_t)(u32)y * SCREEN_W,
                      s_slide.band, gfx_tpx(0, y));
    gfx_dirty(0, 0, w, h);
    u32 us = (u32)(perf_now_us() - t0);
    s_slide.frames++; s_slide.sum_us += us;
    if (us > s_slide.worst_us) s_slide.worst_us = us;
    if (s_slide.t < CURTAIN_MS) return;
    char b[120];
    ksprintf(b, "[flow] curtain: %u frames, mean %u us, worst %u us\n", s_slide.frames, s_slide.sum_us / s_slide.frames, s_slide.worst_us);
    serial_write(b);
    slide_end();
}

/* The Care key. Super, or for a virtual machine whose host keeps Super, Ctrl+Space
 * held down (Settings, Keyboard). The second one is for the canvas, where Care is
 * held for zooming and panning; a tap of either still opens Home. */
static bool s_care_armed, s_care_used;
static bool care_alt(void) { return canvas_on() && wm_pref_care_key() == 1 && keyboard_ctrl_held() && keyboard_key_held(0x39); }
static bool care_held(void) { return keyboard_super_held() || care_alt(); }
static void care_use(void) { keyboard_super_use(); s_care_used = true; }

/* Post-login desktop setup, shared between the initial boot-to-desktop path
   and re-entry after Lock / Log Out / Switch User. Only opens a fresh
   Terminal if one isn't already open (Lock returns to an existing session). */
static void enter_desktop(mouse_t *mouse) {
    webopen_session_end();            /* what the user before still wished for */
    rc_care_run_startup();
    store_restore();                  /* this user's installed packages come back */
    carehub_cfg_load();               /* keyboard layout */
    timeline_load();                  /* Activity Timeline (off unless the user turned it on) */
    theme_custom_restore();           /* an applied custom theme package */
    wm_desktops_load();               /* and their Flows: names, accents, Focus */
    shellprefs_load();                /* this user's shortcut letters and Shelf pins */
    theme_look_login();               /* and the tokens they changed */
    { extern void calendar_load(void); calendar_load(); }   /* their events and alarms (~/.calendar) */
    { extern void browser_cookies_load(void); browser_cookies_load(); }   /* and their browser cookies */
    {
        u32 back = wm_session_restore();   /* the windows each Flow held last time */
        if (back) { char b[48]; ksprintf(b, "  [session] restored %u windows\n", back); serial_write(b); }
    }
#ifdef CAREOS_QA_SCRIPTAPP
    { extern void app_script_qa_autostart(void); app_script_qa_autostart(); }
#endif
    {
        const careos_settings_t *cfg = settings_get();
        s_brightness = (int)cfg->brightness_pct;
        /* Do Not Disturb is per user now: ~/.shell, read by shellprefs_load(). */
        theme_set_glass(cfg->glass_alpha_pct, cfg->reduce_transparency != 0);
    }
    userprefs_login();                /* trust: ~/.prefs (accent, theme, accessibility) */
    appguard_session_started();       /* the last-boot panic note may show now */
    pip_session_start();
#ifdef CAREOS_QA_PIP_SHEET
    {   /* QA: all nine moods on the PetMoods background, then stop. */
        gfx_rect(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, CD_PIP_PAPER);
        for (u32 i = 0; i < PM_COUNT; i++) {
            i32 x = 120 + (i32)(i % 3) * 400, y = 80 + (i32)(i / 3) * 300;
            gfx_rect_rounded(x - 20, y - 30, 320, 250, TK_R(26), CD_WHITE);
            pip_draw(x + 60, y, 160, i, true);
            gfx_str_role(x + 10, y + 185, pip_mood_label(i), CD_PIP_INK, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        }
        gfx_flip();
        serial_write("[pip] sheet ready\n");
        for (;;) __asm__ volatile ("hlt");
    }
#endif
    pip_session_start();
#ifdef CAREOS_QA_PIP_SHEET
    {   /* QA: all nine moods on the PetMoods background, then stop. */
        gfx_rect(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, CD_PIP_PAPER);
        for (u32 i = 0; i < PM_COUNT; i++) {
            i32 x = 120 + (i32)(i % 3) * 400, y = 80 + (i32)(i / 3) * 300;
            gfx_rect_rounded(x - 20, y - 30, 320, 250, TK_R(26), CD_WHITE);
            pip_draw(x + 60, y, 160, i, true);
            gfx_str_role(x + 10, y + 185, pip_mood_label(i), CD_PIP_INK, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        }
        gfx_flip();
        serial_write("[pip] sheet ready\n");
        for (;;) __asm__ volatile ("hlt");
    }
#endif

    i32 sw = (i32)SCREEN_W;
    i32 sh = (i32)SCREEN_H;
    i32 tw = sw * 62 / 100;
    i32 th = sh * 66 / 100;

    (void)tw; (void)th;
#ifdef CAREOS_QA_STORE
    {   /* QA only (make QA_STORE=1|2): 1 = open the store; 2 = also install CareStudio + Snake and open them */
        i32 qw = sw * 46 / 100, qh = sh * 60 / 100;
#if CAREOS_QA_STORE >= 2
        { fs_node_t *qh = vfs_resolve_path("/home");            /* give the QA user a home so installs can be remembered */
          if (qh && !vfs_find(qh, user_current_name())) vfs_mkdir(qh, user_current_name()); }
        carepkg_install("/system/store/carestudio.care");
        carepkg_install("/system/store/snake.care");
#if CAREOS_QA_STORE >= 3
        wm_open(APP_EDITOR, "CareStudio", 20, 50, sw - 40, sh - 140);
#else
        wm_open(APP_EDITOR, "CareStudio", sw - qw - 12, 50, qw, qh);
#endif
#if CAREOS_QA_STORE < 3
        { fs_node_t *f = vfs_resolve_path("/apps/snake/main.cl");
          if (f) app_script_open_src("Snake", "snake", vfs_file_str(f), f->size, app_script_parse_perms("gui,fs.read,fs.write")); }
#endif
#else
        wm_open(APP_PKGMGR, "CareHub", 20, 50, sw - 40, sh - 140);
#endif
        (void)qw; (void)qh;
    }
#endif
    notify_push("CareOS", "Desktop ready.", COL_PRIMARY);
    recovery_post_boot_notice();
    audio_startup_chime(); /* careos_startup from AUDIOS; silent without an audio device */
    desktop_fade_in(mouse);
    /* Home opens once after login: a greeting, your Flows as you left them,
     * what is open, every app. */
    launcher_open = true;
#ifdef CAREOS_QA_LINUX_TERM
    launcher_open = false;            /* QA: the Terminal stays in view for the screenshot */
    { extern void qa_linux_term(void); qa_linux_term(); }
#elif defined CAREOS_QA_WL
    launcher_open = false;
#endif
}

/* Compose one frame, or one partial-frame pass (the frame clip is set), into
 * the back buffer, bottom layer first. */
/* The desktop's own UI, drawn by CareShell. Should it die here it is started again
 * and draws this frame after all; if it may not start yet, its last bars stay up. */
static void shell_draw(void *mouse) {
    launcher_draw(mouse);               /* Home: dims and blurs what is above; also plays its exit */
    taskbar_draw();                     /* the bars stay put and crisp */
    notify_draw();                      /* toasts rise from the status corner */
    shelf_popovers_draw();              /* Flow menu, Panel */
}
static void shell_draw_all(mouse_t *mouse) {
    if (!careshell_call(shell_draw, mouse) && !careshell_call(shell_draw, mouse)) shell_bars_show();
}

/* Input goes there first; what it decided is then done here. */
typedef struct { mouse_t *m; char c; bool hit; } shell_in_t;
static void in_shelf_mouse(void *a)  { shell_in_t *i = a; i->hit = shelf_handle_mouse(i->m); }
static void in_notify_mouse(void *a) { shell_in_t *i = a; i->hit = notify_handle_mouse(i->m); }
static void in_home_mouse(void *a)   { shell_in_t *i = a; launcher_handle_mouse(i->m); i->hit = true; }
static void in_shelf_key(void *a)    { shell_in_t *i = a; i->hit = shelf_key(i->c); }
static void in_home_key(void *a)     { shell_in_t *i = a; launcher_handle_key(i->c); i->hit = true; }
static void in_stale(void *a)        { shell_in_t *i = a; i->hit = shell_bars_stale(); }
static bool shell_in(void (*fn)(void *), mouse_t *m, char c, bool if_down) {
    shell_in_t in = { m, c, false };
    if (!careshell_call(fn, &in)) return if_down;
    careshell_flush();
    return in.hit;
}

static void compose_frame(mouse_t *mouse, u32 now, bool full) {
    scene_slide_begin(mouse, now);                       /* a desktop switch starts its slide here */
    if (scene_slide_active()) scene_slide_draw();
    else if (overview_covers_scene()) render_backdrop(mouse, now, NULL);   /* windows are thumbnails there */
    else render_scene(mouse, now);
    if (!scene_slide_active() && !overview_covers_scene()) { widgethost_draw(false); wl_win_popups_draw(); }
    overview_draw(mouse);               /* above the scene, below Home and the Shelf */
    shell_draw_all(mouse);
    widgethost_draw(true);
    alttab_draw();                      /* Alt+Tab switcher */

    deskdrag_draw();
    clip_popup_draw(mouse);
    ctxmenu_draw(mouse);
    fassoc_ui_draw(mouse);
    dnd_draw(mouse);                    /* the drag ghost rides above the overlays */
    shell_ext_draw(mouse);              /* screenshot overlay, Sound popover, recording badge */

    if (s_brightness < 100) {
        /* 10 % brightness = a 60 % black overlay (spec §12). */
        u8 dim = (u8)((100 - s_brightness) * 153 / 90);
        gfx_rect_blend(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, COL_BLACK, dim);
    }

    if (full) shell_ext_post_frame();   /* screenshots read the finished scene (full frames only) */
    inspect_draw(mouse);                /* Care+Shift+G: grid, boxes, the box under the pointer */
    perf_hud_draw();
    u32 nl = nightlight_active_now() ? nightlight_strength() : 0;
    if (nl) gfx_nightlight_pass(nl);    /* over everything; the pointer is drawn with it */
    fade_draw();
    if (!mouse_is_relative()) latecursor_draw(nl);
}

void gui_run(void) {
    const careos_settings_t *cfg = settings_get();
    bool fast_boot = cfg && cfg->boot_fast;
    mouse_t mouse;

    perf_init();
    serial_write("  [gui_run] splash start\n");
    session_boot(fast_boot);
    serial_write("  [gui_run] splash done\n");

    serial_write("  [gui_run] login gate\n");
    kmemset(&mouse, 0, sizeof(mouse));
    bool created = false;
    if (!session_login(&mouse, false, &created)) {
        serial_write("  [gui_run] login flow returned failure\n");
    }
    session_begin(user_current_uid());
    theme_switch(settings_get()->theme == 0);
#ifndef CAREOS_QA_AUTOLOGIN          /* headless QA cannot click through first-run onboarding */
    session_onboarding(&mouse, created);
#endif

    enter_desktop(&mouse);

    serial_write("  [gui_run] entering main loop\n");

    widgets_init();
    widgethost_start();
    latecursor_start();
    careshell_start();
    s_desktop_up = true;
#ifdef CAREOS_PERF_HUD_AT_BOOT
    perf_hud_set(true);                     /* make PERF_HUD=1: HUD + 1 Hz serial frame log */
#endif

    mouse.x = (i32)SCREEN_W / 2;
    mouse.y = (i32)SCREEN_H / 2;

    u32 last_sysmon = 0, last_netmon = 0, last_notify = 0, last_slow = 0;
    bool needs_redraw = true;      /* compose the whole screen */
    bool partial_req = false;      /* only damage-aware sources changed: compose g_damage's box */
    u32 g_redraw_why = 0;          /* which sources asked for this frame (PERF_HUD serial log) */
    i32 cursor_lx = -1000, cursor_ly = -1000;   /* where the cursor was last drawn */
    damage_reset(&g_damage);
    u32 lx = 0, ly = 0;
    bool lb = false;


    while (1) {
            klog_poll();
            if (appguard_poll()) needs_redraw = true;   /* trust: "<App> quit unexpectedly" */
            {   /* CareShell died or came back: everything it drew is drawn again. */
                static u32 s_deaths; static bool s_up = true;
                bool up = careshell_up();
                if (careshell_deaths() != s_deaths) launcher_crashed();
                if (careshell_deaths() != s_deaths || up != s_up) { s_deaths = careshell_deaths(); s_up = up; needs_redraw = true; }
            }
            userprefs_tick();                            /* trust: keep ~/.prefs current */
            { extern void browser_cookies_tick(void); browser_cookies_tick(); }
            if (wl_win_pump()) { partial_req = true; g_redraw_why |= 1u << 28; }      /* Linux programs' windows */
            { extern bool lx_care_tick(bool); if (lx_care_tick(true)) needs_redraw = true; }     /* and their changes to CareOS's files */
            { extern bool disk_setup_tick(void); if (disk_setup_tick()) needs_redraw = true; }
            wl_downloads_tick();
            wl_portal_tick();
            webopen_tick();
            wl_win_qa();
            if (g_session_action != SESSION_ACT_NONE) {
                session_action_t act = g_session_action;
                g_session_action = SESSION_ACT_NONE;
                launcher_open = false;
                shelf_close_popovers();
                wm_session_save();                   /* before a lock or a log-out closes anything */
                wl_win_pause();
                { extern void admin_forget(void); admin_forget(); }
                { extern void browser_cookies_save(void); browser_cookies_save(); }
                if (act == SESSION_ACT_LOCK) {
                    /* Real lock screen: re-authenticate the current user only.
                       No picker, no signup, windows/session stay exactly as
                       they are, and there is no desktop re-entry (no startup
                       chime replay). */
                    session_login(&mouse, true, NULL);
                    session_begin(user_current_uid());
                    theme_switch(settings_get()->theme == 0);
                    needs_redraw = true;
                } else {
                    /* LOGOUT / Switch User: drop the session entirely and show
                       the full greeter so a different account can sign in. */
                    pip_session_end();   /* save before the next user */
                    pip_session_end();   /* save before the next user */
                    wm_close_all();      /* clean desktop for the next user */
                    wl_win_session_end();
                    { extern void browser_session_end(void); browser_session_end(); }   /* their cookies leave memory */
                    session_end();
                    bool made = false;
                    session_login(&mouse, false, &made);
                    session_begin(user_current_uid());
                    theme_switch(settings_get()->theme == 0);
#ifndef CAREOS_QA_AUTOLOGIN          /* headless QA cannot click through first-run onboarding */
                    session_onboarding(&mouse, made);
#endif
                    enter_desktop(&mouse);
                }
                g_last_activity_tick = timer_ms();
                needs_redraw = true;
                continue;
            }

            bool activity = false;
            bool mouse_changed = false;    /* pointer moved, a button or the wheel changed */
            bool hover_motion = false;     /* only the pointer moved: the router decides how much to redraw */

            bool keyed = false;
            keyboard_keys_done();
            while (keyboard_haschar()) {
                activity = keyed = true; g_redraw_why |= 1u << 16;
                char c = gui_read_key();
                char kl = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
                
                /* Global Activity Trigger */
                g_last_activity_tick = timer_ms();

                /* The Care key opens Home: Super on real hardware (tapped,
                 * polled below), and Ctrl+Space inside a virtual machine, where
                 * the host usually keeps Super for itself. */
                if (canvas_on() && wm_pref_care_key() == 1 && keyboard_ctrl_held() && c == ' ') {
                    if (!s_care_armed) { s_care_armed = true; s_care_used = false; }   /* Home opens when it is let go */
                    continue;
                }
                if ((keyboard_ctrl_held() || keyboard_super_held()) && c == ' ') {
                    if (canvas_on() && !launcher_open) shelf_toggle_command();          /* it closes the others itself */
                    else { launcher_open = !launcher_open; shelf_close_popovers(); }
                    activity = true;
                    continue;
                }
                /* Alt+Tab switcher and Snap Assist take keys while they are open (daily/flows). */
                if (alttab_active() && !(keyboard_alt_held() && c == '\t')) { alttab_key(c); activity = true; continue; }
                if (snap_assist_key(c)) { activity = true; continue; }
                if (careshell_qa_key(c)) { activity = true; continue; }                 /* QA builds only */
                if (shell_in(in_shelf_key, NULL, c, false)) { activity = true; continue; }   /* Esc closes the Flow menu / Panel */

                /* Global Hotkeys */
                /* Pixel inspector: Care+Shift+G, or Ctrl+Alt+I where the host keeps
                 * Super. Ctrl+I arrives as Tab, so this sits before Alt+Tab. */
                if ((keyboard_alt_held() && keyboard_ctrl_held() && key_chord_letter(c) == 'i') ||
                    (keyboard_super_held() && keyboard_shift_held() && (c == 'g' || c == 'G'))) {
                    inspect_toggle();
                    activity = true;
                    continue;
                }
                if (keyboard_alt_held() && c == '\t') { alttab_tab(keyboard_shift_held()); activity = true; continue; }
                if (keyboard_alt_held() && c == 0x1B) { /* Alt+F4 (handled as ESC scan in some drivers) */
                     window_t *fw = wm_focused();
                     if (fw) wm_close(fw);
                     continue;
                }
                /* Alt+F4 detection if scan is mapped to F4 */
                // if (keyboard_alt_held() && is_f4(c)) ...

                /* Care + key (Keyboard sheet of the design): L lock, T tile every
                 * window, W close, arrows snap / fill / minimize, 1..6 switch Flow. */
                if (care_held() && !launcher_open) {
                    window_t *fw = wm_focused();
                    if (care_alt()) { care_use(); kl = key_chord_letter(c); }       /* Ctrl is down too */
                    if (canvas_on()) {           /* the camera; with Shift the arrows snap as on the classic desktop */
                        int dir = c == (char)KEY_NAV_LEFT ? 0 : c == (char)KEY_NAV_RIGHT ? 1 :
                                  c == (char)KEY_NAV_UP ? 2 : c == (char)KEY_NAV_DOWN ? 3 : -1;
                        if (dir >= 0 && !keyboard_shift_held()) { canvas_next(dir); activity = true; continue; }
                        if (c == '0') { canvas_unzoom(); continue; }
                        if (c == '\n' || c == '\r') { canvas_show(fw); continue; }
                        if (kl == keymap_get(KM_OVERVIEW)) { canvas_see_all(); continue; }
                    }
                    /* The letters come from the user's map (Settings, Keyboard). */
                    if (kl == keymap_get(KM_LOCK)) { g_session_action = SESSION_ACT_LOCK; continue; }
                    if (kl == keymap_get(KM_TILE)) { wm_tile_all(); activity = true; continue; }
                    if (kl == keymap_get(KM_CLOSE) && fw) { wm_close(fw); activity = true; continue; }
                    /* Arrows step between snap zones (halves, quarters, fill, minimize). */
                    if (c == (char)KEY_NAV_LEFT)  { wm_snap_key(0); activity = true; continue; }
                    if (c == (char)KEY_NAV_RIGHT) { wm_snap_key(1); activity = true; continue; }
                    if (c == (char)KEY_NAV_UP)    { wm_snap_key(2); activity = true; continue; }
                    if (c == (char)KEY_NAV_DOWN && fw) { wm_snap_key(3); activity = true; continue; }
                    if (c >= '1' && c <= '6' && (u32)(c - '1') < wm_desktop_count()) {
                        wm_switch_desktop((u32)(c - '1'));
                        activity = true;
                        continue;
                    }
                }

                /* The overview owns the keyboard while it is open (renaming types into it). */
                if (overview_visible() && overview_key(c)) { activity = true; continue; }
                if (keyboard_ctrl_held() && c == (char)KEY_NAV_UP) { overview_toggle(); activity = true; continue; }
                /* Ctrl+Shift+Left/Right carries the focused window to the next desktop and follows it. */
                if (keyboard_ctrl_held() && keyboard_shift_held() && (c == (char)KEY_NAV_LEFT || c == (char)KEY_NAV_RIGHT)) {
                    u32 n = c == (char)KEY_NAV_LEFT ? (g_current_desktop ? g_current_desktop - 1 : 0)
                                                     : (g_current_desktop + 1 < wm_desktop_count() ? g_current_desktop + 1 : g_current_desktop);
                    window_t *fw = wm_focused();
                    if (fw && n != g_current_desktop) {
                        wm_desktop_move_window(fw, n);
                        wm_switch_desktop(n);
                        wm_focus(fw);
                    }
                    activity = true;
                    continue;
                }
                /* Desktops: Ctrl+1..8 jump, Ctrl+Left/Right step, Ctrl+Shift+N makes a new one. */
                if (keyboard_ctrl_held() && c >= '1' && c <= '8' && (u32)(c - '1') < wm_desktop_count()) {
                    wm_switch_desktop((u32)(c - '1'));
                    activity = true;
                    continue;
                }
                if (keyboard_ctrl_held() && (c == (char)KEY_NAV_LEFT || c == (char)KEY_NAV_RIGHT)) {
                    u32 n = c == (char)KEY_NAV_LEFT ? (g_current_desktop ? g_current_desktop - 1 : 0)
                                                     : (g_current_desktop + 1 < wm_desktop_count() ? g_current_desktop + 1 : g_current_desktop);
                    if (n != g_current_desktop) wm_switch_desktop(n);
                    activity = true;
                    continue;
                }
                if (keyboard_ctrl_held() && keyboard_shift_held() && (c == 'n' || c == 'N' || c == 0x0E)) {
                    shell_flow_new(true);
                    activity = true;
                    continue;
                }

                /* Ctrl+<letter> arrives as a control code (Ctrl+M = 0x0D), so
                 * chords compare the normalised letter, not kl -- with kl
                 * none of these shortcuts could ever fire. */
                char ck = key_chord_letter(c);
                /* Frame HUD: Care+Shift+P (Ctrl+Alt+P where the host keeps Super). */
                if ((keyboard_alt_held() && keyboard_ctrl_held() && ck == 'p') ||
                    (keyboard_super_held() && keyboard_shift_held() && (c == 'p' || c == 'P'))) {
                    perf_hud_set(!perf_hud_enabled());
                    activity = true;
                    continue;
                }

                if (appguard_qa_key(wm_focused(), c)) { activity = true; continue; }   /* QA builds only */
                if (ctxmenu_handle_key(c)) { activity = true; continue; }             /* a right-click menu has the keys */
                if (keyboard_alt_held() && keyboard_ctrl_held()) {
                    if (ck == 'h' || ck == 'a') { wm_snap_focused(SNAP_LEFT); continue; }
                    if (ck == 'l' || ck == 'd') { wm_snap_focused(SNAP_RIGHT); continue; }
                    if (ck == 'k' || ck == 'w') { wm_snap_focused(SNAP_TOP); continue; }
                    if (ck == 'j' || ck == 's') { wm_snap_focused(SNAP_BOTTOM); continue; }
                    if (ck == 'm' || ck == 'f') { wm_snap_focused(SNAP_FULL); continue; }
                }
                /* Clipboard history (Win+V / Ctrl+Shift+V), drag cancel, overlays. */
                if ((care_held() && (kl == keymap_get(KM_CLIP) || (c == 0x16 && keymap_get(KM_CLIP) == 'v'))) ||
                    (keyboard_ctrl_held() && keyboard_shift_held() && ck == 'v')) {
                    clip_popup_toggle(); activity = true; continue;
                }
                if (shell_ext_handle_key(c)) { activity = true; continue; }
                if (dnd_handle_key(c)) continue;
                if (clip_popup_visible()) { clip_popup_handle_key(c); activity = true; continue; }
                if (fassoc_ui_visible()) { fassoc_ui_handle_key(c); activity = true; continue; }
                if (launcher_open) shell_in(in_home_key, NULL, c, true);
                else if (widgethost_key(c)) { }
                else {
                    window_t *fw = wm_focused();
                    if (fw) wm_handle_key(c, fw);
                    else if (c == 0x1B) canvas_see_all();    /* Esc on the bare canvas: the overview */
                }
            }

            keyboard_keys_done();
            wl_win_keys(!launcher_open && !overview_visible() && !alttab_active());      /* what the desktop left over */
            if (keyed) wm_touch_input(true);

            /* Tap Super to summon / dismiss the Spotlight launcher, like GNOME
             * or Windows. Polled every frame (it is a modifier, not a char). */
            if (alttab_poll()) activity = true;     /* Alt let go: switch */
            bool care_tap = keyboard_super_tapped();
            if (s_care_armed && !keyboard_key_held(0x39)) { s_care_armed = false; care_tap |= !s_care_used; }
            if (care_tap) {
                if (canvas_on() && !launcher_open) shelf_toggle_command();      /* the command bar at the bottom */
                else { launcher_open = !launcher_open; shelf_close_popovers(); }
                g_last_activity_tick = timer_ms();
                activity = true;
            }

            mouse_set_relative(app_doom_wants_mouse() && !launcher_open && !shelf_popover_open());
            {   /* F11: a CareOS window takes the whole screen, or gives it back. A Linux
                 * program gets the key itself. */
                static bool s_f11;
                bool f11 = keyboard_key_held(0x57);
                window_t *fw = wm_focused();
                if (f11 && !s_f11 && fw && fw->app != APP_LINUX && fw->app != APP_DOOM && !launcher_open && !overview_visible()) { wm_set_fullscreen(fw, !fw->fullscreen); activity = true; }
                s_f11 = f11;
            }
            mouse_update(&mouse);
            { extern i32 g_pointer_x, g_pointer_y; g_pointer_x = mouse.x; g_pointer_y = mouse.y; }
            bool middle = mouse.middle_clicked || mouse.middle_released;
            if (middle || mouse.x != lx || mouse.y != ly || mouse.left != lb || mouse.left_clicked || mouse.right_clicked || mouse.scroll_delta != 0) {
                /* Pure motion while a window is dragged: the window manager
                 * damages the window's old and new place, so only that box
                 * is composed (v0.10). Buttons, clicks and wheel stay full. */
                mouse_changed = true;
                bool drag_motion = (canvas_on() ? wm_in_hand() : wm_drag_active()) && mouse.left == lb && mouse.left && !mouse.left_clicked &&
                                   !mouse.right_clicked && mouse.scroll_delta == 0 && !middle;
                bool pure = mouse.left == lb && !mouse.left_clicked && !mouse.right_clicked && mouse.scroll_delta == 0 && !middle;
                if (drag_motion) { partial_req = true; g_redraw_why |= 1u << 19; }
                else if (pure && !mouse.left) hover_motion = true;
                else activity = true;
                lx = mouse.x; ly = mouse.y; lb = mouse.left;
                g_last_activity_tick = timer_ms();
            }
            if (mouse.left_clicked && !mouse_is_relative()) activity = true;

            /* Explicit lock request (Spotlight "Lock Screen", a power menu, ...). */
            if (g_lock_request) {
                g_lock_request = false;
                session_login(&mouse, true, NULL);
                session_begin(user_current_uid());
                theme_switch(settings_get()->theme == 0);
                g_last_activity_tick = timer_ms();
                needs_redraw = true;
            }

            /* Idle / screensaver timeouts are measured in milliseconds. */
            u32 now = timer_ms();
            if (now - g_last_activity_tick > GUI_AUTOLOCK_MS) {
                /* Auto-lock the screen if idle for 10 mins. Same lock screen
                   as an explicit Lock: current user's password only, windows
                   stay open, no picker and no startup chime replay. */
                serial_write("  [gui] auto-locking due to idle\n");
                session_login(&mouse, true, NULL);
                session_begin(user_current_uid());
                theme_switch(settings_get()->theme == 0);
                g_last_activity_tick = timer_ms();
                needs_redraw = true;
            } else if (now - g_last_activity_tick > GUI_SCREENSAVER_MS) {
                /* The rest screen after five minutes. */
                run_rest_screen(&mouse);
                g_last_activity_tick = timer_ms();
                needs_redraw = true;
            }
            /* Step window open/close/minimise animations every frame so they
             * read as smooth motion instead of the 5 Hz steps the old 200 ms
             * gate produced. */
            if (wm_screen_changed()) { activity = true; needs_redraw = true; }  /* another resolution */
            if (canvas_tick()) { activity = true; g_redraw_why |= 1u << 23; }   /* the camera moved */
            if (wm_animate_all()) { activity = true; g_redraw_why |= 1u << 1; }
            if (wm_glided()) { partial_req = true; g_redraw_why |= 1u << 19; }      /* a window moves on the canvas */
            if (launcher_animating()) { activity = true; g_redraw_why |= 1u << 2; }
            if (wm_ring_tick()) { partial_req = true; g_redraw_why |= 1u << 24; }   /* a focus ring fades */
            if (wm_ghost_tick()) { partial_req = true; g_redraw_why |= 1u << 19; }  /* where a dragged window would go */
            if (shell_bars_slide(&mouse)) { partial_req = true; g_redraw_why |= 1u << 20; }     /* full screen: the taskbar goes, or comes */
            if (launcher_caret_tick()) { partial_req = true; g_redraw_why |= 1u << 2; }
            usearch_tick();                         /* background file index, a few nodes a frame */
            if (wallpics_tick()) { wm_touch_app(APP_SETTINGS); activity = true; }       /* a thumbnail for Settings > Appearance */
            if (looks_hover_tick()) { wm_touch_app(APP_SETTINGS); activity = true; }   /* a Look tried on in Settings */
            { extern bool app_terminal_tick(void); if (app_terminal_tick()) { wm_touch_app(APP_TERMINAL); wm_touch_app(APP_EDITOR); g_redraw_why |= 1u << 12; } }   /* what a program there writes */
            { extern bool app_files_tick(void); if (app_files_tick()) { wm_touch_app(APP_FILES); g_redraw_why |= 1u << 12; } }   /* copy jobs, search, F2/F5 */
            if (notify_toast_animating()) { activity = true; g_redraw_why |= 1u << 3; }
            if (scene_slide_active()) { activity = true; g_redraw_why |= 1u << 4; }
            if (s_fade.old) { activity = true; g_redraw_why |= 1u << 25; }              /* new colours fade in */
            if (overview_animating()) { activity = true; g_redraw_why |= 1u << 5; }
            if (taskbar_animate(&mouse)) { activity = true; g_redraw_why |= 1u << 6; }
            if (app_doom_new_frame()) { activity = true; g_redraw_why |= 1u << 7; }

            /* Theme mode "auto": by the wallpaper, or light 07:00-19:00 (checked
             * every 30 s; a minute boundary is the finest it can change on). */
            {
                static u32 last_auto = 0;
                const careos_settings_t *ac = settings_get();
                if (ac && ac->theme_mode == 2 && (u32)(timer_ms() - last_auto) > 30000u) {
                    last_auto = timer_ms();
                    bool dark = theme_auto_dark();
                    if (dark != g_theme->is_dark) { theme_switch(dark); needs_redraw = true; }
                }
            }

            /* Keep relative times and toast expiry moving while either shows. */
            timeline_tick();
            { extern void clock_tools_tick(void); clock_tools_tick(); }   /* focus timer, alarms, event reminders */
            if (notify_active() || shell_ext_active()) { activity = true; g_redraw_why |= 1u << 8; }

            if (now - last_sysmon >= 200) {
                window_t *sm = wm_find_app(APP_SYSMON);
                window_t *nm = wm_find_app(APP_NETMON);
                if (sm) app_sysmon_tick(sm);
                if (nm) app_netmon_tick(nm);
                last_sysmon = now;
                if (sm || nm) { wm_touch(sm); wm_touch(nm); g_redraw_why |= 1u << 12; }   /* live graphs: just those windows, not the screen */
            }
            /* The browser fetch worker owns the NIC while it runs (it polls it
             * itself); poll here only when the network is free. */
            if (now - last_netmon >= 100 && net_trylock()) { net_poll(); net_unlock(); last_netmon = now; }
            static u32 net_seen;
            if (net_changes() != net_seen) {          /* an address came or went: Settings and the Shelf show it */
                void app_settings_net_changed(void);
                net_seen = net_changes();
                app_settings_net_changed();
                wm_touch_app(APP_SETTINGS); wm_touch_app(APP_NETMON); partial_req = true; g_redraw_why |= 1u << 12;
            }
            static u32 last_media;
            for (int bi = 0; bi < MAX_WINDOWS; bi++) {
                window_t *bw = wm_get_window(bi);
                if (bw && bw->active && bw->app == APP_BROWSER) {
                    app_browser_tick(bw);
                    if (bw->browser_loading) { activity = true; g_redraw_why |= 1u << 13; } /* spinner + result */
                    else if (media_video_due()) { activity = true; g_redraw_why |= 1u << 14; } /* a video's next picture */
                    else if (now - last_media >= 500) {         /* the player's clock */
                        media_status_t ms; media_status(&ms);
                        if (ms.active || ms.loading || ms.error[0]) { wm_touch(bw); activity = true; last_media = now; }
                    }
                }
            }
            if (now - last_notify >= 100)  { notify_tick(); last_notify = now; }

            /* Low-rate heartbeat: keeps on-screen clocks/meters ticking without
             * recompositing the whole glass desktop at 100 Hz while idle. Input
             * and animations (above) still drive full-rate redraws when needed. */
            if (now - last_slow >= 250) {
                last_slow = now; g_redraw_why |= 1u << 11;
                /* The heartbeat keeps the Shelf clock and status current. With
                 * nothing above the Shelf that could change, only the bar is
                 * composed; a glance/meter change upgrades to a whole frame
                 * below (backdrop_rebuild_due). */
                /* Every sixteenth beat stays whole, should anything outside the windows
                 * have changed without asking (they look again by themselves: wcache.h). */
                static u32 s_beat;
                if ((++s_beat & 15u) != 0 && !launcher_open && !shelf_popover_open() && !overview_visible()) {
                    if (shell_in(in_stale, NULL, 0, false)) partial_req = true;
                } else activity = true;
            }
            {   /* Save the session 5 s after the last window change. */
                static u32 seen_sig = 0, saved_sig = 0, changed_ms = 0;
                u32 sig = wm_session_signature();
                if (sig != seen_sig) { seen_sig = sig; changed_ms = now; }
                if (seen_sig != saved_sig && now - changed_ms >= 5000u && !wm_busy()) { saved_sig = seen_sig; wm_session_save(); }
            }
            /* ~25 Hz while a Clock window is showing, so its second hand sweeps. */
            {
                static u32 last_clock = 0;
                window_t *ck = wm_find_app(APP_CLOCK);
                if (ck && !ck->minimized && clock_tools_live() && now - last_clock >= 40) { last_clock = now; wm_touch(ck); g_redraw_why |= 1u << 15; }
            }

            #ifdef CAREOS_QA_WEB
            {   /* QA build only (make QA_WEB=1, qa/next/vbox-web.sh): open the
                 * browser at QA_WEB_URL once the desktop is up; apps/qa_web.inc
                 * drives it from there. */
                extern void app_browser_open_url(window_t *w, const char *url);
                static u32 qa_t0; static bool qa_opened;
                if (!qa_t0) qa_t0 = timer_ms();
                if (!qa_opened && (u32)(timer_ms() - qa_t0) > 4000u) {
                    qa_opened = true;
                    window_t *bw = wm_open(APP_BROWSER, "Browser", (i32)SIDEBAR_W + 20, (i32)TOPBAR_H + 20,
                                           (i32)SCREEN_W - (i32)SIDEBAR_W - 40, (i32)SCREEN_H - (i32)TOPBAR_H - (i32)TASKBAR_H - 40);
                    serial_write(bw ? "[qa-web] browser opened\n" : "[qa-web] could not open the browser\n");
                    if (bw) app_browser_open_url(bw, QA_WEB_URL);
                    launcher_open = false;               /* Home off, so screenshots show the browser */
                }
            }
            #endif
            #ifdef CAREOS_QA_LAYOUT
            {   /* QA build only (make QA_LAYOUT=1): every app at its minimum
                 * size, four at a time, 6 s per group, with a serial marker so
                 * a harness can screenshot each group. */
                static const app_id_t qa_apps[] = { APP_TERMINAL, APP_FILES, APP_SETTINGS, APP_BROWSER,
                    APP_EDITOR, APP_NOTES, APP_CALC, APP_PAINT, APP_USERS, APP_PKGMGR, APP_CLOCK,
                    APP_SYSMON, APP_NETMON, APP_HELP, APP_ABOUT, APP_MAZE };
                static const u32 qa_n = sizeof(qa_apps) / sizeof(qa_apps[0]);
                static u32 grp = 0, t0 = 0;
                static window_t *open_w[4];
                if (!t0) t0 = timer_ms();
                if ((u32)(timer_ms() - t0) > 6000u && grp * 4 < qa_n) {
                    for (int k = 0; k < 4; k++) if (open_w[k] && open_w[k]->active) wm_close(open_w[k]);
                    i32 cw = ((i32)SCREEN_W - (i32)SIDEBAR_W - 30) / 2;
                    i32 ch = ((i32)SCREEN_H - (i32)TOPBAR_H - (i32)TASKBAR_H - 30) / 2;
                    for (int k = 0; k < 4; k++) {
                        u32 ai = grp * 4 + (u32)k; open_w[k] = NULL;
                        if (ai >= qa_n) break;
                        i32 mw, mh; app_min_size(qa_apps[ai], &mw, &mh);
                        i32 x = (i32)SIDEBAR_W + 10 + (k % 2) * (cw + 10);
                        i32 y = (i32)TOPBAR_H + 10 + (k / 2) * (ch + 10);
                        open_w[k] = wm_open(qa_apps[ai], "QA", x, y, mw, mh);
                    }
                    char b[40]; ksprintf(b, "[qa-layout] group %d\n", (int)grp); serial_write(b);
                    grp++; t0 = timer_ms();
                }
                activity = true;
            }
            #endif
            #ifdef CAREOS_PERF_BENCH_AT_BOOT
            {
                static bool started = false;
                static u32 desktop_ms = 0;
                if (!desktop_ms) desktop_ms = timer_ms();
                if (!started)                               /* windows kept from the last session would leave no room for its own */
                    for (int i = 0; i < MAX_WINDOWS; i++)
                        if (wm_get_window(i)->active) { wm_close(wm_get_window(i)); desktop_ms = timer_ms(); }
                if (!started && (u32)(timer_ms() - desktop_ms) > 3000u) {
                    started = true;
                    perf_bench_start(NULL);
                }
            }
            #endif
            if (g_inspect_on) activity = true;       /* the inspector needs whole frames */
            if (perf_bench_active()) {
                bool sampling = perf_bench_sampling();
                perf_bench_step();
                /* While sampling, the bench only moves one window and damages it. */
                if (sampling) partial_req = true; else activity = true;
                g_redraw_why |= 1u << 10;
            }

            /* Route mouse input before drawing its result in this iteration. */
            /* Handlers run every iteration (they track hover state), but only a
             * changed mouse can change what they draw: redrawing on every pass
             * kept the screen at 60 fps whenever the pointer rested on the Shelf
             * or Home was open (v0.10 Phase 0). The 250 ms heartbeat still
             * refreshes anything time-based, such as a tooltip delay. */
            bool hover_on_shelf_now = false;
            g_cursor_shape = CURSOR_ARROW;
            if (alttab_mouse(&mouse)) {                     /* the Alt+Tab switcher, while it shows */
                if (mouse_changed) needs_redraw = true;
            } else if (widgethost_dragging()) {
                widgethost_mouse(&mouse, true);
                if (hover_motion) { partial_req = true; hover_motion = false; }
            } else if (ctxmenu_handle_mouse(&mouse)) {             /* a right-click menu is above everything */
                needs_redraw = true;
            } else if (deskdrag_active() && deskdrag_handle_mouse(&mouse)) {   /* a box drawn on the desktop */
                needs_redraw = true;
            } else if (shell_ext_handle_mouse(&mouse)) {           /* modal overlays first: screenshot region, Sound popover */
                if (mouse_changed) needs_redraw = true;
            } else if (dnd_handle_mouse(&mouse)) {
                if (mouse_changed) needs_redraw = true;
            } else if (clip_popup_handle_mouse(&mouse)) {
                if (mouse_changed) needs_redraw = true;
            } else if (fassoc_ui_handle_mouse(&mouse)) {
                if (mouse_changed) needs_redraw = true;
            } else if (wl_win_pointer_held(&mouse)) {              /* pressed in a Linux program: its drag */
                if (hover_motion) { partial_req = true; hover_motion = false; }
            } else if (wm_in_hand()) {                             /* a window in the hand: over the bars too */
                wm_handle_mouse(&mouse);
            } else if (canvas_handle_mouse(&mouse, care_held())) {  /* zooming and panning */
                if (care_held()) care_use();
                desktop_clear_hover();
                if (mouse_changed) needs_redraw = true;
            } else if (overview_visible() && overview_handle_mouse(&mouse)) {
                if (mouse_changed) needs_redraw = true;
            } else if (shell_in(in_shelf_mouse, &mouse, 0, taskbar_contains(mouse.x, mouse.y))) {   /* the bars, or an open Flow menu / Panel */
                desktop_clear_hover();
                /* Hovering along the Shelf changes only the bar and the tooltip
                 * above it (v0.10). Entering it may clear hover elsewhere: whole. */
                if (hover_motion && s_hover_on_shelf && !shelf_popover_open() && !launcher_open) {
                    shell_hover_damage(); partial_req = true; hover_motion = false;
                    g_redraw_why |= 1u << 20;
                } else if (mouse_changed) needs_redraw = true;
                hover_on_shelf_now = true;
            } else if (shell_in(in_notify_mouse, &mouse, 0, false)) {   /* toasts sit above Home and the windows */
                if (mouse_changed) needs_redraw = true;
            } else if (!launcher_open && !overview_visible() && !wm_busy() && widgethost_mouse(&mouse, false)) {   /* widgets above the windows */
                desktop_clear_hover();
                if (hover_motion) { partial_req = true; hover_motion = false; }
            } else if (launcher_open) {
                shell_in(in_home_mouse, &mouse, 0, true);
                if (mouse_changed) needs_redraw = true;   /* was every iteration: an idle Home ran at 60 fps */
            } else if (!overview_visible() && !wm_busy() && wl_win_pointer_popup(&mouse)) {
                if (hover_motion) { partial_req = true; hover_motion = false; }
            } else if (widgets_dragging()) {
                widgets_handle_mouse(&mouse);
                if (mouse_changed) needs_redraw = true;
            } else {
                /* One owner per event, topmost first: a live window drag,
                 * a window under the pointer, then the desktop layer (the
                 * glance, shortcuts, the empty-Flow button). */
                if (wm_busy()) {
                    wm_handle_mouse(&mouse);
                } else if (wm_pointer_owner(mouse.x, mouse.y)) {
                    desktop_clear_hover();
                    wm_handle_mouse(&mouse);
                } else if (widgethost_mouse(&mouse, true)) {
                    desktop_clear_hover();
                } else if (widgets_handle_mouse(&mouse)) {
                    if (mouse_changed) needs_redraw = true;
                } else {
                    if (canvas_on() && mouse.left_clicked) wm_unfocus();     /* the canvas takes the keyboard */
                    if ((mouse.left_clicked || mouse.right_clicked) && !desktop_point_taken(mouse.x, mouse.y))
                        deskdrag_press(&mouse);                              /* a box may follow */
                    desktop_handle_mouse(&mouse);
                    wm_handle_mouse(&mouse);
                }
                /* The pointer moved over windows or the bare desktop: windows that
                 * look different now say so when they redraw, and the desktop layer
                 * asks for a whole frame itself (backdrop_rebuild_due). */
                if (hover_motion && !s_hover_on_shelf && !wm_flyout_open() && !wm_direct_active() &&
                    !overview_visible() && !shelf_popover_open() && !g_inspect_on) {
                    partial_req = true; hover_motion = false; g_redraw_why |= 1u << 21;
                }
            }
            if (wl_win_pointer_done(&mouse)) partial_req = true;
            if (mouse_changed) wm_touch_input(activity || mouse.left);
            s_hover_on_shelf = hover_on_shelf_now;
            if (hover_motion) activity = true;          /* motion nobody drew partially: whole frame */
            if (dnd_active() || clip_popup_visible() || fassoc_ui_visible() || ctxmenu_visible()) { activity = true; g_redraw_why |= 1u << 9; }
            if (activity) needs_redraw = true;
            careflow_tick();
            pip_tick(mouse.x, mouse.y, (u32)(timer_ms() - g_last_activity_tick));
            {   /* Pip animates at 12 fps */
                static u32 s_pip_frame;
                u32 fm = pip_desktop_frame_ms();
                if (fm && !pip_desktop_hidden() && timer_ms() - s_pip_frame >= fm) { s_pip_frame = timer_ms(); g_redraw_why |= 1u << 18;
                    rect_t pr;   /* Pip lives in the Shelf: only its square changes */
                    if (shelf_pip_rect(&pr)) { gui_damage(pr.x, pr.y, pr.w, pr.h); partial_req = true; }
                }
            }

            if (live_tick(timer_ms())) { partial_req = true; g_redraw_why |= 1u << 27; }

            switch (widgethost_tick(&mouse, timer_ms())) {          /* the widgets: what they show has changed */
            case WH_WHOLE: needs_redraw = true; g_redraw_why |= 1u << 26; break;
            case WH_PART:  partial_req = true;  g_redraw_why |= 1u << 26; break;
            default: break;
            }

            /* Frames start on a steady 60 Hz beat, whatever asked for them: input
             * that came in since the last one has been merged into one step above.
             * On each beat the apps whose windows are due draw into their surfaces
             * first; a beat on which nothing changed ends here. */
            static u32 s_last_beat = 0;
            u32 frame_now = timer_ms(), beat = frame_now / GUI_FRAME_MIN_MS;
            bool on_beat = beat != s_last_beat;
            static u64 frame_us0;
            if (on_beat) {
                s_last_beat = beat;
                if (!needs_redraw && !partial_req && wm_surfaces_due()) { partial_req = true; g_redraw_why |= 1u << 22; }
                if (needs_redraw || partial_req) {
                    gfx_present_settle();   /* the host may still be reading the last frame */
                    perf_frame_begin(); frame_us0 = perf_now_us();
                    if (needs_redraw) inspect_frame_begin();
                    wm_render_surfaces(g_inspect_on ? 0xFFFFFFFFu :
                                       canvas_moving() ? WM_RENDER_BUDGET_US / 4 : WM_RENDER_BUDGET_US, needs_redraw);
                    perf_render_end();
                    { i32 px, py; if (latecursor_pos(&px, &py)) { cursor_lx = px; cursor_ly = py; } }
                    if (!needs_redraw && !g_damage.n && !g_damage.full && !backdrop_rebuild_due(now) &&
                        (mouse_is_relative() || (mouse.x == cursor_lx && mouse.y == cursor_ly))) {
                        partial_req = false; g_redraw_why = 0;
                    }
                }
            }
            if (on_beat && (needs_redraw || partial_req)) {
                /* v0.10 partial frames: when only damage-aware sources asked
                 * (Pip, the Home caret, a window drag, the bench window), add
                 * the cursor (if it moved) and the HUD, then compose and present
                 * just those boxes, each one bottom-up in its own clipped pass.
                 * Any other reason, or too much area: the whole screen. */
                damage_rect_t boxes[4];
                u32 nbox = 0;
                if (!needs_redraw && backdrop_rebuild_due(now)) needs_redraw = true;   /* caches are captured from whole frames */
                {   /* Night light switching on or off (or its strength) changes every pixel. */
                    static u32 s_nl_key = 0xFFFFFFFFu;
                    u32 k = nightlight_active_now() ? 1000u + nightlight_strength() : 0u;
                    if (k != s_nl_key) { s_nl_key = k; needs_redraw = true; }
                }
                if (!needs_redraw) {
                    if (!mouse_is_relative() && (mouse.x != cursor_lx || mouse.y != cursor_ly)) {
                        rect_t a = pointer_box(cursor_lx, cursor_ly), b = pointer_box(mouse.x, mouse.y);
                        gui_damage(a.x, a.y, a.w, a.h);
                        gui_damage(b.x, b.y, b.w, b.h);
                    }
                    if (perf_hud_enabled()) gui_damage((i32)SCREEN_W - 780, 0, 780, 96);
                    nbox = damage_boxes(&g_damage, (i32)SCREEN_W, (i32)SCREEN_H, 600, boxes, 4);
#ifdef CAREOS_NO_PARTIAL_FRAMES
                    nbox = 0;                        /* make NO_PARTIAL=1: always whole frames (A/B, kill switch) */
#endif
                }
                bool live = s_live.due;
                {   /* a lot to draw: the other processors help */
                    u32 much = nbox ? 0 : SCREEN_W * SCREEN_H;
                    for (u32 i = 0; i < nbox; i++) much += (u32)boxes[i].w * (u32)boxes[i].h;
                    par_crew(much);
                }
                ui_frame_begin();
                latecursor_frame_begin(mouse.x, mouse.y);
                if (!nbox) {
                    compose_frame(&mouse, now, true);
                } else {
                    for (u32 bi = 0; bi < nbox; bi++) {
                        gfx_frame_clip_set(boxes[bi].x, boxes[bi].y, boxes[bi].w, boxes[bi].h);
                        compose_frame(&mouse, now, false);
                        gfx_frame_clip_end_pass();
                    }
                }
                if (!mouse_is_relative()) { cursor_lx = mouse.x; cursor_ly = mouse.y; }
                perf_compose_end();
                perf_note_redraw_why(g_redraw_why | (needs_redraw && !activity ? 1u << 17 : 0u) | (nbox ? 1u : 0u));
                g_redraw_why = 0;
                gfx_flip_deferred();      /* settled before the next frame paints */
                gfx_frame_clip_clear();
                if (!mouse_is_relative()) latecursor_frame_end();
                perf_note_input(mouse_take_oldest());
                damage_reset(&g_damage);
                perf_frame_end();
                fade_note(perf_now_us() - frame_us0);
                if (live) live_note((u32)(perf_now_us() - frame_us0));
                ui_frame_end((u32)(timer_ms() - frame_now));
                motion_pressure_note((u32)(timer_ms() - frame_now));
                needs_redraw = false;
                partial_req = false;
            }

            par_rest();
            if (on_beat) wl_win_frame();
            wl_win_flush();
            if (sched_other_ready()) {
                /* Background work (page loads, DOOM, Linux programs) gets the rest
                 * of this frame; the next one begins on time. */
                task_rest_until((timer_ms() / GUI_FRAME_MIN_MS + 1) * GUI_FRAME_MIN_MS);
            } else {
                perf_idle_begin();
                __asm__ volatile("sti; hlt");
                perf_idle_end();
            }
            perf_tick();
    }
}
