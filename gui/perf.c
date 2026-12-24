/* Frame timing HUD and deterministic compositor benchmark. */
#include "canvas.h"
#include "shellprefs.h"
#include "gui.h"
#include "perf.h"
#include "perf_stats.h"
#include "damage.h"
#include "blit.h"
#include "scale.h"
#include "latecursor.h"
#include "../include/cpustat.h"
#include "../include/smp.h"

static perf_clock_t s_clock = { .mhz = 1 };
static bool s_clock_settled;
static inline u64 perf_rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

void perf_init(void) {
    u32 t0 = timer_ms();
    while (timer_ms() == t0) __asm__ volatile("sti; hlt");
    u64 c0 = perf_rdtsc();
    u32 start = timer_ms();
    while ((u32)(timer_ms() - start) < 50u) __asm__ volatile("sti; hlt");
    u32 ran = timer_ms() - start;             /* the timer steps 4 ms, so this is not 50 */
    perf_clock_start(&s_clock, c0, start, (u32)((perf_rdtsc() - c0) / (ran * 1000u)));
}

u32 perf_mhz(void) { return s_clock.mhz; }
u64 perf_now_us(void) { return perf_clock_us(&s_clock, perf_rdtsc()); }

/* Once a second for the first ten: a longer measurement is a truer one. */
static void clock_settle(void) {
    if (s_clock_settled || !s_clock.cal_tsc) return;
    u32 ms = timer_ms();
    perf_clock_refine(&s_clock, perf_rdtsc(), ms);
    if (ms - s_clock.cal_ms < 10000u) return;
    s_clock_settled = true;
    char line[64];
    ksprintf(line, "[perf] tsc %d MHz\n", (int)s_clock.mhz);
    serial_write(line);
}

static perf_ring_t s_frames;
static u64 s_frame_t0;
static u32 s_frames_this_sec, s_fps;
static u64 s_idle_t0, s_window_t0;
static u32 s_cpu_pct;
static bool s_bench;
static bool s_bench_closing, s_bench_pan;
static void bench_record(u32 us);

/* Each frame is split in two: compose (drawing into the back buffer) and
 * present (copying the changed pixels to the screen). The split is what tells
 * a drawing problem from a copy problem (v0.10 plan, Phase 0). */
static perf_ring_t s_compose, s_present, s_damage;   /* us, us, permille of screen */
/* wait: CPU halted between the last frame and this one. With it every frame is
 * compose + present + wait, and what is left over is input and app ticks. */
static perf_ring_t s_wait;
static perf_ring_t s_render;        /* us the apps took to draw into their surfaces, part of the frame */
static u32 s_why_now;
#ifdef CAREOS_QA_WL
u64 sched_qa_used(u32 i);
extern u64 cpustat_frame[]; extern u32 cpustat_frame_n;
static u64 s_qa_own; u64 winqa_own;                  /* cycles of the desktop's own in its frames */
#endif
static perf_ring_t s_input;         /* us from a mouse report to the frame that shows it */
static u64 s_idle_total_us, s_idle_seen_us;
static u64 s_compose_t0;
static u64 s_bench_compose_us, s_bench_present_us;

void perf_frame_begin(void) {
    perf_ring_push(&s_wait, (u32)(s_idle_total_us - s_idle_seen_us));
    s_idle_seen_us = s_idle_total_us;
    s_frame_t0 = s_compose_t0 = perf_now_us();
#ifdef CAREOS_QA_WL
    s_qa_own = sched_qa_used(0); cpustat_frame_n = 0;
#endif
}
void perf_render_end(void) {
    u64 now = perf_now_us();
    perf_ring_push(&s_render, (u32)(now - s_frame_t0));
    s_compose_t0 = now;
}
void perf_compose_end(void) {
    u64 now = perf_now_us();
    u32 us = (u32)(now - s_compose_t0);
    perf_ring_push(&s_compose, us);
    if (s_bench && !s_bench_pan) s_bench_compose_us += us;
    s_compose_t0 = now;
}
void perf_frame_end(void) {
    u64 now = perf_now_us();
    u32 us = (u32)(now - s_frame_t0);
    u32 pres = (u32)(now - s_compose_t0);
    perf_ring_push(&s_frames, us);
    perf_ring_push(&s_present, pres);
    u32 screen = SCREEN_W * SCREEN_H;
    perf_ring_push(&s_damage, screen ? (u32)((u64)gfx_last_present_px * 1000u / screen) : 0);
    if (s_bench && !s_bench_pan) s_bench_present_us += pres;
    s_frames_this_sec++;
#ifdef CAREOS_QA_WL
    winqa_own += sched_qa_used(0) - s_qa_own;
    { u32 own = (u32)((sched_qa_used(0) - s_qa_own) / s_clock.mhz); if (us > 40000) { char b[128]; ksprintf(b, "[frame] %u us, %u of them its own; apps %u, screen %u, why %x\n", us, own, s_render.v[(s_render.head + PERF_WIN - 1) % PERF_WIN], pres, s_why_now); serial_write(b); serial_write("[slow]"); for (u32 i = 0, n = cpustat_frame_n; i < n; i++) { ksprintf(b, " %lx", cpustat_frame[i]); serial_write(b); } serial_write("\n"); } }
    { extern u32 winqa_part[3]; u32 l = PERF_WIN - 1;
      winqa_part[0] += s_render.v[(s_render.head + l) % PERF_WIN]; winqa_part[1] += s_compose.v[(s_compose.head + l) % PERF_WIN]; winqa_part[2] += pres; }
    { extern void winqa_frame(u32 us); winqa_frame(us); }
#endif
    bench_record(us);
}
void perf_note_input(u64 tsc) {
    u64 now = perf_rdtsc();
    if (tsc && now > tsc) perf_ring_push(&s_input, (u32)((now - tsc) / s_clock.mhz));
}
/* Why frames were drawn: per-source frame counts over the last second.
 * Bits as tagged in gui.c: 1 wm anim, 2 Home anim, 3 toast anim, 4 Flow slide,
 * 5 Overview, 6 Shelf anim, 7 DOOM, 8 notify/shell ext, 9 dnd/popups,
 * 10 bench, 11 250 ms heartbeat, 12 monitors, 13 page load, 14 video,
 * 15 Clock, 16 keys, 17 mouse/handler-only, 18 Pip, 19 drag motion,
 * 20 Shelf hover; b0 counts partial frames. */
static u32 s_why_n[24], s_why_last[24];

u32 perf_last_why(void) { return s_why_now; }
void perf_note_redraw_why(u32 mask) {
    s_why_now = mask;
    for (u32 b = 0; b < 24; b++) if (mask & (1u << b)) s_why_n[b]++;
}
static void why_roll(void) {
    for (u32 b = 0; b < 24; b++) { s_why_last[b] = s_why_n[b]; s_why_n[b] = 0; }
}
u32 perf_last_damage_permille(void) { return s_damage.n ? s_damage.v[(s_damage.head + PERF_WIN - 1) % PERF_WIN] : 0; }

void perf_idle_begin(void) { s_idle_t0 = perf_now_us(); }
void perf_idle_end(void) { u64 d = perf_now_us() - s_idle_t0; s_idle_total_us += d; }
u32 perf_cpu_busy_pct(void) { return s_cpu_pct; }

static bool s_hud;
bool perf_hud_enabled(void) { return s_hud; }
void perf_hud_set(bool on) { s_hud = on; }

static u32 s_bench_t0, s_bench_i, s_bench_frames, s_bench_over, s_bench_heap0;
static u32 s_bench_elapsed_ms;
/* Second stage: 5 s of whole-screen frames with the same four windows open. It
 * is what panning the desktop costs if every window is redrawn each frame. */
#define BENCH_PAN_MS 5000u
static u32 s_pan_t0;
static perf_ring_t s_pan_all, s_pan_compose, s_pan_present;
static u32 s_pan_frames, s_pan_late, s_pan_drawn;
static perf_ring_t s_pan_render;
static int s_canvas_stage;           /* 0: not yet; then the camera runs of bench_canvas_step */
static u32 s_canvas_ids[MAX_WINDOWS], s_canvas_n;
static bool s_pan_cpu;              /* the second run: the CPU copies instead of the host */
static u64 s_bench_px;              /* pixels presented by the first stage */
static void bench_pan_begin(void);
static void bench_pan_report(u32 elapsed);
static void bench_copy_report(void);
static void bench_scale_report(void);
static bool s_bench_failed;
static window_t *s_bench_prev_focus;
static u32 s_bench_prev_focus_id;
static u32 s_bench_samples[1024];
static u32 s_bench_sample_n;
static u32 s_bench_worst;
typedef struct {
    window_t *window;
    u32 instance_id;
    bool owned, was_minimized, was_maximized;
    /* Full geometry of a borrowed (pre-existing) window, so cleanup puts it
     * back exactly -- including a maximized window's pre-maximize size. */
    rect_t rect, target_rect, restore_rect;
    u32 z_order;
} bench_window_t;
static bench_window_t s_bench_windows[4];
static i32 s_bench_x, s_bench_y;

static window_t *bench_valid_window(int i) {
    bench_window_t *entry = &s_bench_windows[i];
    window_t *w = entry->window;
    return w && w->active && w->instance_id == entry->instance_id ? w : NULL;
}

static void bench_restore_borrowed(void) {
    for (int i = 0; i < 4; i++) {
        bench_window_t *entry = &s_bench_windows[i];
        window_t *w = bench_valid_window(i);
        if (!w || entry->owned) continue;
        w->rect = entry->rect;
        w->target_rect = entry->target_rect;
        w->restore_rect = entry->restore_rect;
        w->maximized = entry->was_maximized;
        w->z_order = entry->z_order;
        w->minimized = entry->was_minimized;
        w->animating = false;
        w->anim_kind = WM_ANIM_NONE;
        w->opacity = 255;
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w && w->active) w->focused = false;
    }
    if (s_bench_prev_focus && s_bench_prev_focus->active &&
        s_bench_prev_focus->instance_id == s_bench_prev_focus_id)
        s_bench_prev_focus->focused = true;
}

static void bench_record(u32 us) {
    if (!s_bench) return;
    if (s_bench_pan) {
        u32 last = (s_compose.head + PERF_WIN - 1) % PERF_WIN;
        perf_ring_push(&s_pan_all, us);
        perf_ring_push(&s_pan_compose, s_compose.v[last]);
        perf_ring_push(&s_pan_present, s_present.v[last]);
        perf_ring_push(&s_pan_render, s_render.n ? s_render.v[(s_render.head + PERF_WIN - 1) % PERF_WIN] : 0);
        s_pan_drawn += wm_plan_drawn();
        s_pan_frames++; if (us > 16600u) s_pan_late++;
        return;
    }
    if (s_bench_sample_n < (u32)(sizeof(s_bench_samples) / sizeof(s_bench_samples[0])))
        s_bench_samples[s_bench_sample_n++] = us;
    if (us > s_bench_worst) s_bench_worst = us;
    if (us > 33000u) s_bench_over++;
    s_bench_frames++;
}

void perf_hud_draw(void) {
    if (!s_hud) return;
    char line[128], line2[160];
    u32 avg = perf_ring_avg(&s_frames);
    ksprintf(line, "%d fps  avg %d.%d ms  p95 %d ms  cpu %d%%  heap %d MB",
              (int)s_fps, (int)(avg / 1000u), (int)(avg / 100u % 10u),
              (int)(perf_ring_pct(&s_frames, 95) / 1000u), (int)s_cpu_pct,
              (int)(kmem_used() / (1024u * 1024u)));
    u32 c = perf_ring_avg(&s_compose), p = perf_ring_avg(&s_present), d = perf_ring_avg(&s_damage);
    u32 wt = perf_ring_avg(&s_wait), late = 0;
    for (u32 i = 0; i < s_frames.n; i++) if (s_frames.v[i] > 16700u) late++;
    ksprintf(line2, "apps %d.%d  compose %d.%d  upload %d.%d  wait %d.%d ms  damage %d.%d%%  late %d/%d",
              (int)(perf_ring_avg(&s_render) / 1000u), (int)(perf_ring_avg(&s_render) / 100u % 10u),
              (int)(c / 1000u), (int)(c / 100u % 10u), (int)(p / 1000u), (int)(p / 100u % 10u),
              (int)(wt / 1000u), (int)(wt / 100u % 10u), (int)(d / 10u), (int)(d % 10u), (int)late, (int)s_frames.n);
    i32 w1 = gfx_str_width(line), w2 = gfx_str_width(line2);
    i32 w = (w1 > w2 ? w1 : w2) + 16;
    i32 x = (i32)SCREEN_W - w - 12;
    gfx_rect_blend(x, TOPBAR_H + 8, w, 40, COL_BLACK, 170);
    gfx_str(x + 8, TOPBAR_H + 12, line, COL_WHITE, COL_TRANSPARENT);
    gfx_str(x + 8, TOPBAR_H + 30, line2, COL_WHITE, COL_TRANSPARENT);
    /* 2-second graph: one bar per frame, red past the 16.7 ms budget. */
    i32 gx = x + 8, gy = TOPBAR_H + 52, gh = 24;
    gfx_rect_blend(x, gy - 4, w, gh + 8, COL_BLACK, 170);
    for (u32 i = 0; i < s_frames.n && (i32)(i * 2) < w - 16; i++) {
        u32 v = s_frames.v[(s_frames.head + PERF_WIN - s_frames.n + i) % PERF_WIN];
        i32 bh = (i32)(v * (u32)gh / 33400u); if (bh > gh) bh = gh; if (bh < 1) bh = 1;
        gfx_rect(gx + (i32)i * 2, gy + gh - bh, 1, bh, v > 16700u ? COL_RED : COL_GREEN);
    }
    gfx_hline(gx, gy + gh / 2, w - 16, COL_WHITE);       /* the 16.7 ms line */
}

/* All processors, each since the last look. The desktop's own waiting says nothing about the programs beside it. */
static u32 busy_pct(void) {
    static u64 busy0[SMP_MAX_CPUS], all0[SMP_MAX_CPUS];
    u32 sum = 0, n = 0;
    for (u32 c = 0; c < cpustat_cpus(); c++) {
        u64 busy, all;
        if (!cpustat_sample(c, &busy, &all)) continue;
        if (all > all0[c]) { u64 b = (busy - busy0[c]) * 100u / (all - all0[c]); sum += b > 100u ? 100u : (u32)b; }
        n++; busy0[c] = busy; all0[c] = all;
    }
    return n ? (sum + n / 2u) / n : 0;
}

void perf_tick(void) {
    u64 now = perf_now_us();
    if (!s_window_t0) { s_window_t0 = now; return; }
    u64 span = now - s_window_t0;
    if (span < 1000000u) return;
    clock_settle();
    s_cpu_pct = busy_pct();
    s_fps = s_frames_this_sec;
    s_frames_this_sec = 0;
    s_window_t0 = now;
    if (s_hud) {
        char line[280];
        ksprintf(line, "[perf] fps=%d avg_us=%d p95_us=%d worst_us=%d render_us=%d compose_us=%d present_us=%d wait_us=%d damage_pm=%d cpu=%d heap_kb=%d surf_kb=%d input_us=%d input_p95=%d late_moves=%d\n",
                  (int)s_fps, (int)perf_ring_avg(&s_frames),
                  (int)perf_ring_pct(&s_frames, 95), (int)perf_ring_max(&s_frames),
                  (int)perf_ring_avg(&s_render), (int)perf_ring_avg(&s_compose), (int)perf_ring_avg(&s_present),
                  (int)perf_ring_avg(&s_wait), (int)perf_ring_avg(&s_damage),
                  (int)s_cpu_pct, (int)(kmem_used() / 1024u), (int)(surface_bytes() / 1024u),
                  (int)perf_ring_avg(&s_input), (int)perf_ring_pct(&s_input, 95), (int)latecursor_moves());
        serial_write(line);
        why_roll();
        char wl[200]; kstrcpy(wl, "[perf-why]");
        for (u32 b = 0; b < 24; b++) if (s_why_last[b]) {
            char t[20]; ksprintf(t, " b%d=%d", (int)b, (int)s_why_last[b]); kstrcat(wl, t);
        }
        kstrcat(wl, "\n"); serial_write(wl);
    }
}

static u32 bench_pct(u32 pct) {
    if (!s_bench_sample_n) return 0;
    u32 sorted[1024];
    for (u32 i = 0; i < s_bench_sample_n; i++) {
        u32 value = s_bench_samples[i], j = i;
        while (j && sorted[j - 1] > value) { sorted[j] = sorted[j - 1]; j--; }
        sorted[j] = value;
    }
    if (pct > 100) pct = 100;
    u32 rank = (pct * s_bench_sample_n + 99u) / 100u;
    if (!rank) rank = 1;
    return sorted[rank - 1];
}

static window_t *bench_open(app_id_t app, const char *title) {
    i32 w, h;
    app_default_size(app, (i32)SCREEN_W, (i32)SCREEN_H, &w, &h);
    return wm_open(app, title, ((i32)SCREEN_W - w) / 2, ((i32)SCREEN_H - h) / 2, w, h);
}

void perf_bench_start(const char *url) {
    if (perf_bench_active()) {
        serial_write("[perf-bench] REJECTED: benchmark already active\n");
        notify_push("Benchmark", "Already running", COL_YELLOW);
        return;
    }
    s_bench_failed = false;
    s_bench_elapsed_ms = 0;
    kmemset(s_bench_windows, 0, sizeof(s_bench_windows));
    s_bench_prev_focus = wm_focused();
    s_bench_prev_focus_id = s_bench_prev_focus ? s_bench_prev_focus->instance_id : 0;
    launcher_open = false;              /* Home would cover the windows being measured */
    s_bench_heap0 = kmem_used();
    static const app_id_t apps[4] = { APP_TERMINAL, APP_FILES, APP_SETTINGS, APP_BROWSER };
    static const char *titles[4] = { "Terminal", "Files", "Settings", "Browser" };
    /* Snapshot all borrowed windows before opening apps can change focus. */
    for (int i = 0; i < 4; i++) {
        bench_window_t *entry = &s_bench_windows[i];
        window_t *prior = wm_find_app(apps[i]);
        if (prior) {
            entry->window = prior;
            entry->instance_id = prior->instance_id;
            entry->owned = false;
            entry->rect = prior->rect;
            entry->target_rect = prior->target_rect;
            entry->restore_rect = prior->restore_rect;
            entry->was_maximized = prior->maximized;
            entry->z_order = prior->z_order;
            entry->was_minimized = prior->minimized;
        }
    }
    for (int i = 0; i < 4; i++) {
        bench_window_t *entry = &s_bench_windows[i];
        if (entry->window) {
            entry->window = wm_open(apps[i], titles[i], 0, 0, 0, 0);
        } else {
            entry->window = bench_open(apps[i], titles[i]);
            entry->owned = entry->window != NULL;
            if (entry->window) entry->instance_id = entry->window->instance_id;
        }
        if (!entry->window) {
            s_bench_failed = true;
            break;
        }
    }
    if (s_bench_failed) {
        for (int i = 0; i < 4; i++) {
            window_t *w = bench_valid_window(i);
            if (w && s_bench_windows[i].owned) wm_close(w);
        }
        bench_restore_borrowed();
        s_bench_closing = true;
        serial_write("[perf-bench] UNAVAILABLE: could not open all four windows\n");
        notify_push("Benchmark", "Could not open 4 windows", COL_RED);
        return;
    }
    window_t *browser = bench_valid_window(3);
    if (browser) {
        s_bench_x = browser->rect.x;
        s_bench_y = browser->rect.y;
        /* With a URL the page loads in the background during the run, so the
         * benchmark also covers the fetch worker's share of the CPU. */
        if (url && url[0]) app_browser_open_url(browser, url);
    }
    s_bench_sample_n = 0;
    s_bench_frames = s_bench_over = s_bench_i = 0;
    s_bench_worst = 0;
    s_bench_closing = s_bench_pan = false;
    s_canvas_stage = 0;
    s_bench_t0 = timer_ms();
    s_bench = true;
    gfx_flip_count = 0; gfx_flip_us_total = 0; gfx_flip_us_worst = 0;
    gfx_present_px_total = 0; s_bench_compose_us = s_bench_present_us = 0;
    serial_write("[perf-bench] START\n");
}

bool perf_bench_active(void) { return s_bench || s_bench_closing; }

static void bench_canvas_begin(void);
static void bench_glass_report(void);
static bool bench_canvas_step(void);

void perf_bench_step(void) {
    if (s_bench_closing) {
        for (int i = 0; i < 4; i++)
            if (s_bench_windows[i].owned && bench_valid_window(i)) return;
        for (u32 i = 0; i < s_canvas_n; i++)                   /* the memory figure counts them too */
            if (wm_find_instance(s_canvas_ids[i])) return;
        for (int i = 0; i < 4; i++)
            if (!s_bench_windows[i].owned && !bench_valid_window(i)) s_bench_failed = true;
        bench_restore_borrowed();
        s_bench_closing = false;
        if (s_bench_failed) {
            serial_write("[perf-bench] RESULT unavailable (window set changed)\n");
            return;
        }
        u32 elapsed = s_bench_elapsed_ms;
        u32 fps = s_bench_frames * 1000u / (elapsed ? elapsed : 1u);
        u32 p95 = bench_pct(95);
        bool pass = fps >= 30u && p95 <= 33000u;
        char line[220];
        u32 used = kmem_used();
        u32 delta = used >= s_bench_heap0 ? used - s_bench_heap0 : s_bench_heap0 - used;
        char delta_text[20];
        delta_text[0] = used >= s_bench_heap0 ? '+' : '-';
        kutoa(delta / 1024u, delta_text + 1, 10);
        u32 borrowed_alive = 0;
        for (int i = 0; i < 4; i++)
            if (!s_bench_windows[i].owned && bench_valid_window(i)) borrowed_alive++;
        ksprintf(line, "[perf-bench] RESULT elapsed_ms=%d fps=%d p95_ms=%d worst_ms=%d frames_over_33ms=%d borrowed_alive=%d heap_delta_kb=%s %s\n",
                  (int)elapsed,
                  (int)fps, (int)(p95 / 1000u), (int)(s_bench_worst / 1000u),
                  (int)s_bench_over, (int)borrowed_alive, delta_text, pass ? "PASS" : "FAIL");
        serial_write(line);
        ksprintf(line, "[gpu-bench] path=%s flips=%d flip_mean_us=%d flip_worst_us=%d settles=%d settle_mean_us=%d settle_worst_us=%d\n",
                 gfx_present_path(), (int)gfx_flip_count,
                 (int)(gfx_flip_count ? gfx_flip_us_total / gfx_flip_count : 0), (int)gfx_flip_us_worst,
                 (int)gfx_settle_count, (int)(gfx_settle_count ? gfx_settle_us_total / gfx_settle_count : 0), (int)gfx_settle_us_worst);
        serial_write(line);
        {
            u32 nf = s_bench_frames ? s_bench_frames : 1u;
            u64 scr = (u64)SCREEN_W * SCREEN_H;
            ksprintf(line, "[perf-split] compose_mean_us=%d present_mean_us=%d damage_mean_pm=%d screen=%dx%d\n",
                     (int)(s_bench_compose_us / nf), (int)(s_bench_present_us / nf),
                     (int)(scr ? s_bench_px * 1000u / (scr * nf) : 0),
                     (int)SCREEN_W, (int)SCREEN_H);
            serial_write(line);
        }
        notify_push("Benchmark", pass ? "PASS (>=30 fps)" : "FAIL (<30 fps)", pass ? COL_GREEN : COL_RED);
        return;
    }
    if (!s_bench) return;
    for (int i = 0; i < 4; i++) {
        window_t *w = bench_valid_window(i);
        if (!w || w->minimized || w->anim_kind == WM_ANIM_CLOSE) {
            s_bench_failed = true;
            s_bench = false;
            for (int j = 0; j < 4; j++) {
                window_t *owned = bench_valid_window(j);
                if (owned && s_bench_windows[j].owned) wm_close(owned);
            }
            bench_restore_borrowed();
            s_bench_closing = true;
            serial_write("[perf-bench] ABORTED: benchmark window changed during sampling\n");
            return;
        }
    }
    static const i8 orbit[16][2] = {
        {40,0},{37,15},{28,28},{15,37},{0,40},{-15,37},{-28,28},{-37,15},
        {-40,0},{-37,-15},{-28,-28},{-15,-37},{0,-40},{15,-37},{28,-28},{37,-15}
    };
    if (s_bench_pan && s_canvas_stage) {
        if (bench_canvas_step()) return;
        for (int i = 0; i < 4; i++) {
            window_t *w = bench_valid_window(i);
            if (w && s_bench_windows[i].owned) wm_close(w);
        }
        s_bench = s_bench_pan = false;
        s_bench_closing = true;
        return;
    }
    if (s_bench_pan) {
        u32 ran = timer_ms() - s_pan_t0;
        if (ran < BENCH_PAN_MS) return;
        bench_pan_report(ran);
        if (!s_pan_cpu && gfx_backend_on()) {
            s_pan_cpu = true; gfx_backend_pause(true);
            bench_pan_begin();
            return;
        }
        if (s_pan_cpu) { s_pan_cpu = false; gfx_backend_pause(false); }
        bench_copy_report();
        bench_scale_report();
        bench_canvas_begin();
        bench_glass_report();
        return;
    }
    window_t *browser = bench_valid_window(3);
    if (browser) {
        wm_damage_window(browser);           /* a moved window damages where it was and is */
        browser->rect.x = s_bench_x + orbit[s_bench_i % 16][0];
        browser->rect.y = s_bench_y + orbit[s_bench_i % 16][1];
        wm_damage_window(browser);
    }
    s_bench_i++;
    u32 elapsed = timer_ms() - s_bench_t0;
    if (elapsed < 10000u) return;
    s_bench_elapsed_ms = elapsed;
    s_bench_px = gfx_present_px_total;
    bench_pan_begin();
}

static void bench_pan_begin(void) {
    kmemset(&s_pan_all, 0, sizeof(s_pan_all));
    kmemset(&s_pan_compose, 0, sizeof(s_pan_compose));
    kmemset(&s_pan_present, 0, sizeof(s_pan_present));
    kmemset(&s_pan_render, 0, sizeof(s_pan_render));
    s_pan_frames = s_pan_late = s_pan_drawn = 0;
    s_pan_t0 = timer_ms();
    s_bench_pan = true;
}

static void bench_pan_report(u32 elapsed) {
    char line[200];
    ksprintf(line, "[pan-bench] present=%s fps=%d mean_us=%d p95_us=%d compose_us=%d present_us=%d late=%d/%d\n",
             s_pan_cpu || !gfx_backend_on() ? "cpu" : gfx_present_path(),
             (int)(s_pan_frames * 1000u / (elapsed ? elapsed : 1u)), (int)perf_ring_avg(&s_pan_all),
             (int)perf_ring_pct(&s_pan_all, 95), (int)perf_ring_avg(&s_pan_compose),
             (int)perf_ring_avg(&s_pan_present), (int)s_pan_late, (int)s_pan_frames);
    serial_write(line);
}

/* Best of 8, so a timer interrupt in one run does not count. */
static u32 bench_copy_us(u8 *dst, u32 pitch, u32 bpp, i32 y, i32 h) {
    u32 best = 0xFFFFFFFFu;
    for (int n = 0; n < 8; n++) {
        u64 t0 = perf_now_us();
        blit_copy_rows(dst, pitch, bpp, g_screen_buf.pixels, SCREEN_W, 0, y, (i32)SCREEN_W, h, 16, 8, 0);
        __asm__ volatile ("mfence" ::: "memory");     /* write-combined stores count once they leave the CPU */
        u32 us = (u32)(perf_now_us() - t0);
        if (us < best) best = us;
    }
    return best;
}

/* Raw copy speed, RAM to RAM and RAM to the screen, per quarter of the screen:
 * a quarter that is mapped uncached stands out. */
static void bench_copy_report(void) {
    u32 bpp = SCREEN_PITCH / SCREEN_W >= 4 ? 32u : 24u;
    i32 q = (i32)SCREEN_H / 4;
    u32 *tmp = (u32 *)kmalloc((size_t)SCREEN_W * SCREEN_H * 4u);
    if (!tmp || !FRAMEBUFFER || g_screen_buf.pixels == FRAMEBUFFER) { if (tmp) kfree(tmp); return; }
    kmemset(tmp, 0, (size_t)SCREEN_W * SCREEN_H * 4u);
    u32 ram = bench_copy_us((u8 *)tmp, SCREEN_W * 4u, 32, 0, (i32)SCREEN_H);
    kfree(tmp);
    u32 fb[4];
    for (int i = 0; i < 4; i++) fb[i] = bench_copy_us((u8 *)FRAMEBUFFER, SCREEN_PITCH, bpp, q * i, q);
    char line[160];
    ksprintf(line, "[copy-bench] ram_us=%d fb_quarters_us=%d,%d,%d,%d\n", (int)ram,
             (int)fb[0], (int)fb[1], (int)fb[2], (int)fb[3]);
    serial_write(line);
}

/* Time to fill one whole screen from another buffer at zoom 1 (half-pixel
 * offset, so nothing is a plain copy) and 0.75, next to the old nearest-pixel blit. */
static void bench_scale_report(void) {
    u32 w = SCREEN_W, h = SCREEN_H, best[3] = { ~0u, ~0u, ~0u };
    u32 *tmp = (u32 *)kmalloc((size_t)w * h * 4u);
    if (!tmp) return;
    gfx_buffer_t to = g_screen_buf;
    to.pixels = tmp; to.pitch = w * 4u;
    for (int n = 0; n < 24; n++) {
        blit_box_t all = { 0, 0, (i32)w, (i32)h }, part = { 0, 0, (i32)(w * 3u / 4u), (i32)(h * 3u / 4u) };
        u64 t0 = perf_now_us();
        if (n % 3 == 0) scale_bilinear(tmp, w, all, g_screen_buf.pixels, (i32)w, (i32)h, w, 32768, 32768, 65536, 65536);
        else if (n % 3 == 1) scale_bilinear(tmp, w, part, g_screen_buf.pixels, (i32)w, (i32)h, w, 10923, 10923, 87381, 87381);
        else {
            gfx_set_target(&to);
            gfx_blit_argb_scaled((i32)w / 2, (i32)h / 2, g_screen_buf.pixels, (i32)w, (i32)h, 49152, 255);
            gfx_set_target(NULL);
        }
        u32 us = (u32)(perf_now_us() - t0);
        if (n % 3) us = us * 16u / 9u;                /* 0.75 x 0.75 of the screen -> all of it */
        if (us < best[n % 3]) best[n % 3] = us;
    }
    kfree(tmp);
    char line[120];
    ksprintf(line, "[scale-bench] bilinear_1x_us=%d bilinear_075_us=%d nearest_075_us=%d\n",
             (int)best[0], (int)best[1], (int)best[2]);
    serial_write(line);
}

bool perf_bench_sampling(void) { return s_bench && !s_bench_pan; }

/* The canvas: 20 more windows in a grid, with the camera moving over them all
 * the time, so every frame is a whole screen. Panning runs at 2000 world pixels a
 * second; the last run zooms from 1 to 1/8 and back. */
#define CANVAS_RUN_MS  2500u
#define CANVAS_WARM_MS 1500u
static const struct { const char *name; u32 zoom; } CANVAS_RUN[] = {
    { "pan-100", CAMERA_ONE }, { "pan-75", CAMERA_ONE * 3 / 4 }, { "pan-50", CAMERA_ONE / 2 },
    { "pan-25", CAMERA_ONE / 4 }, { "all-16", CAMERA_ONE * 16 / 100 }, { "zoom", 0 },
    { "fly", 1 }, { "windows", 2 } };          /* the springs: flights and wheel zooms; windows opening and closing */
#define CANVAS_RUNS (int)(sizeof CANVAS_RUN / sizeof *CANVAS_RUN)

static i32 bench_wave(u32 t, u32 period, i32 reach) {         /* a triangle between -reach and reach */
    i32 p = (i32)(t % period), h = (i32)period / 2;
    return (p < h ? p : (i32)period - p) * 2 * reach / h - reach;
}
static i32 s_canvas_beat = -1;
static void bench_canvas_fly(u32 ran, bool windows) {
    if (!s_canvas_n) return;                                   /* no room for its windows: the run says windows=0 */
    static u32 own;                                            /* the window that opens and closes */
    i32 beat = (i32)(ran / (windows ? 350u : 500u));
    if (beat == s_canvas_beat) return;
    s_canvas_beat = beat;
    if (windows) {
        if (beat == 0) wm_close(wm_find_instance(s_canvas_ids[s_canvas_n - 1]));   /* there may be no free slot */
        window_t *w = beat & 1 ? wm_open_new(APP_HELP, "Help", 300, 120, 1000, 700) : NULL;
        if (w) own = w->instance_id;
        else if (beat & 1) serial_write("[canvas-bench] no window opened: this run is void\n");
        else if (beat) { w = wm_find_instance(own); if (w) wm_close(w); }
        else canvas_show(wm_find_instance(s_canvas_ids[0]));
    } else if (beat == 0 || beat == 3) canvas_fit();
    else if (beat == 1) canvas_show(wm_find_instance(s_canvas_ids[s_canvas_n / 2]));
    else if (beat == 2) canvas_zoom(-3, 400, 300);
    else canvas_next(0);
}
static void bench_canvas_begin(void) {
    bool seen[MAX_WINDOWS];
    for (int i = 0; i < MAX_WINDOWS; i++) seen[i] = wm_get_window(i)->active;
    (void)canvas_demo(20);
    s_canvas_n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (wm_get_window(i)->active && !seen[i]) s_canvas_ids[s_canvas_n++] = wm_get_window(i)->instance_id;
    s_canvas_stage = 1;
    bench_pan_begin();
}
static bool bench_canvas_step(void) {
    u32 ran = timer_ms() - s_pan_t0;
    int run = s_canvas_stage - 2;                              /* stage 1 lets the windows open */
    i64 cx, cy; canvas_demo_center(&cx, &cy);
    if (run < 0) {
        canvas_look(cx, cy, CAMERA_ONE * 16 / 100);
        if (ran >= CANVAS_WARM_MS) { s_canvas_stage = 2; bench_pan_begin(); }
        return true;
    }
    if (ran >= CANVAS_RUN_MS) {
        char line[240]; u32 n = s_pan_frames ? s_pan_frames : 1u, p95 = perf_ring_pct(&s_pan_all, 95);
        ksprintf(line, "[canvas-bench] run=%s windows=%d drawn=%d fps=%d mean_us=%d p95_us=%d apps_us=%d compose_us=%d present_us=%d late=%d/%d %s\n",
                 CANVAS_RUN[run].name, (int)s_canvas_n, (int)(s_pan_drawn / n), (int)(s_pan_frames * 1000u / ran),
                 (int)perf_ring_avg(&s_pan_all), (int)p95, (int)perf_ring_avg(&s_pan_render),
                 (int)perf_ring_avg(&s_pan_compose), (int)perf_ring_avg(&s_pan_present),
                 (int)s_pan_late, (int)s_pan_frames, p95 <= 16600u ? "PASS" : "FAIL");
        serial_write(line);
        if (run + 1 < CANVAS_RUNS) { s_canvas_stage++; s_canvas_beat = -1; bench_pan_begin(); return true; }
        size_t mips = 0;
        for (int i = 0; i < MAX_WINDOWS; i++) mips += mip_bytes(&wm_get_window(i)->mips);
        ksprintf(line, "[canvas-bench] surfaces_kb=%d mips_kb=%d\n", (int)(surface_bytes() / 1024u), (int)(mips / 1024u));
        serial_write(line);
        for (u32 i = 0; i < s_canvas_n; i++) { window_t *w = wm_find_instance(s_canvas_ids[i]); if (w) wm_close(w); }
        canvas_enable(shellprefs_spatial());
        return false;
    }
    u32 zoom = CANVAS_RUN[run].zoom;
    if (zoom == 1 || zoom == 2) { bench_canvas_fly(ran, zoom == 2); return true; }
    if (!zoom) {                                               /* even steps in log2, straight in between */
        u32 p = (u32)(bench_wave(ran, CANVAS_RUN_MS, 1500) + 1500), oct = p / 1000u, f = p % 1000u;
        u32 hi = CAMERA_ONE >> oct;
        zoom = hi - hi / 2u * f / 1000u;
    }
    canvas_look(cx + (i64)bench_wave(ran, 3000, 1500) * 65536, cy + (i64)bench_wave(ran, 2300, 800) * 65536, zoom);
    return true;
}

/* What glass costs by itself: blurring the wallpaper, and one focused window's
 * shadow drawn the classic way and from the tile. */
static void bench_glass_report(void) {
    static shadow9_t tile; char line[160];
    u16 *scratch = (u16 *)kmalloc(shadow9_scratch(12, 40));
    if (!scratch) return;
    u64 t0 = perf_now_us();
    bool ok = shadow9_make(&tile, 12, 40, scratch);
    u32 make = (u32)(perf_now_us() - t0);
    kfree(scratch);
    gfx_frost_drop(); (void)gfx_frost();
    t0 = perf_now_us();
    for (int i = 0; i < 20; i++) gfx_shadow_soft_hollow(300, 120, 1080, 740, 12, 40, 128, 20);
    u32 old = (u32)(perf_now_us() - t0) / 20u;
    t0 = perf_now_us();
    for (int i = 0; i < 20 && ok; i++) gfx_shadow9(300, 120, 1080, 740, 12, &tile, 65536, 165, 18, true);
    u32 new = (u32)(perf_now_us() - t0) / 20u;
    gui_damage_full();
    ksprintf(line, "[glass-bench] blur_us=%d tile_us=%d shadow_classic_us=%d shadow_tile_us=%d\n",
             (int)gfx_frost_us(), (int)make, (int)old, (int)new);
    serial_write(line);
}
