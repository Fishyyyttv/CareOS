/* gui/wl/wl_qa_win.inc -- part of wl_qa.c (QA builds): any window on the desktop, CareOS's own or a Linux program's.
 *   win max|min|back|close|full|left|right|top|bottom|tl|tr|bl|br|float|center|all    (the front window; back: the last minimised)
 *   enlarge PCT | say | is floating|max|full|min|left|right|tl|tr|bl|br|gone | isrect X Y W H [TOL] | same (as at the last `mark`) | mark | fit
 *   grab PCT | corner | btn min|max|close (the pointer goes there) | glide X Y MS | menu 0|1
 *   bar 0|1 [MS] (is the taskbar on the screen) | barheld 0|1 MS (all that time) | res W H | cs PCT (its content is that large) | direct
 *   work MS MOST (what the frames cost) | meter | rate NAME MINFPS | film N GAP | sheet NAME | reduce 0|1 | canvas 0|1 */
#include "motion.h"
#include "cscale.h"
#include "window_chrome.h"
#include "perf.h"
#include "ctxmenu.h"
#include "careshell.h"
#include "frost.h"
#include "smp.h"
#include "par.h"
#include "latecursor.h"
u32 *gfx_qa_back(void);
i32 shell_bar_shown(void);                                   /* 0 .. 256 of the bar at the bottom (gui/taskbar.c) */
u32 wm_content_scale(const window_t *w);
bool wm_content_direct(const window_t *w);

#define FILM_MAX 16
static struct { bool on; u32 n, last_ms, first_ms, end_ms, gap, work, work_sum, at[64], why[64]; } s_meter;
static struct { u32 *px[FILM_MAX]; u32 at[FILM_MAX], n, want, gap, next; } s_film;
extern u64 winqa_own; u32 perf_mhz(void);
static volatile u32 s_trips;
static void trip_rows(void *p, i32 y0, i32 y1) {
    if (par_me()) { __sync_fetch_and_add(&s_trips, 1); *(volatile u32 *)(uintptr_t)0x4000000000000000ull = 1; }
    u32 *px = p; for (size_t i = (size_t)(u32)y0 * SCREEN_W; i < (size_t)(u32)y1 * SCREEN_W; i++) px[i] = 7;
}
u32 winqa_part[3];                                           /* us spent since `work` began: the apps, putting it together, to the screen */
static struct { u32 n, sum, most, gap, last; } s_work;
void winqa_frame(u32 us) {
    u32 now = timer_ms();
    s_work.n++; s_work.sum += us; if (us > s_work.most) s_work.most = us;
    if (s_work.last && now - s_work.last > s_work.gap) s_work.gap = now - s_work.last;
    s_work.last = now;
    static bool s_was;                          /* only what moves counts: at rest the desktop draws when it has to */
    bool moves = wm_in_hand(), count;
    for (int i = 0; i < MAX_WINDOWS && !moves; i++) { window_t *w = wm_get_window(i); moves = w->active && (w->animating || w->anim_kind != WM_ANIM_NONE); }
    count = moves || s_was; s_was = moves;
    if (s_meter.on && count) {
        if (!s_meter.n) s_meter.first_ms = now; else if (now - s_meter.last_ms > s_meter.gap) s_meter.gap = now - s_meter.last_ms;
        if (s_meter.n < 64) { s_meter.at[s_meter.n] = now; s_meter.why[s_meter.n] = perf_last_why(); }
        s_meter.last_ms = now; s_meter.n++; s_meter.work_sum += us; if (us > s_meter.work) s_meter.work = us;
    }
    if (s_film.n < s_film.want && (i32)(now - s_film.next) >= 0) {
        u32 w = SCREEN_W / 4, h = SCREEN_H / 4, *to = s_film.px[s_film.n];
        if (!to) to = s_film.px[s_film.n] = kmalloc((size_t)w * h * 4u);
        for (u32 y = 0; to && y < h; y++) for (u32 x = 0; x < w; x++) {
            u32 rb = 0, g = 0;
            for (u32 j = 0; j < 4; j += 2) for (u32 i = 0; i < 4; i += 2) { u32 c = g_screen_buf.pixels[(y * 4 + j) * SCREEN_W + x * 4 + i]; rb += c & 0xFF00FF; g += c & 0xFF00; }
            to[y * w + x] = (rb >> 2 & 0xFF00FF) | (g >> 2 & 0xFF00);
        }
        s_film.at[s_film.n++] = now; s_film.next = now + s_film.gap;
    }
}
static window_t *top_win(void) {
    window_t *b = wm_focused(); u32 z = 0;
    if (b) return b;
    for (int i = 0; i < MAX_WINDOWS; i++) { window_t *w = wm_get_window(i); if (w->active && !w->minimized && w->anim_kind != WM_ANIM_CLOSE && w->z_order >= z) { b = w; z = w->z_order; } }
    return b;
}
static bool near_rect(rect_t a, rect_t b, i32 t) { return kabs(a.x - b.x) <= t && kabs(a.y - b.y) <= t && kabs(a.w - b.w) <= t && kabs(a.h - b.h) <= t; }
static const char *state_name(const window_t *w) {
    static const char *const S[] = { "floating", "left", "right", "top", "bottom", "tl", "tr", "bl", "br" };
    if (!w || !w->active || w->anim_kind == WM_ANIM_CLOSE) return "gone";
    return w->minimized ? "min" : w->fullscreen ? "full" : w->maximized ? "max" : S[w->snap < 9 ? w->snap : 0];
}
static bool res(bool ok, const char *got) { if (!ok) s_failed++; say(ok ? "ok: " : "FAIL: ", got); return true; }
/* 0: not one of these; 1: again; 2: on to the next line. */
static int step_win(const char **pp, u32 now) {
    static u32 mark_id, mark_ms; static rect_t mark; char got[400]; const char *p = *pp;
    window_t *w = top_win(); rect_t at = w ? canvas_rect(w->rect) : rect_make(0, 0, 0, 0);
#define DONE(x) return (x) ? 2 : 1
    ksprintf(got, "%s at %d,%d %dx%d%s, content %u%%, camera %u%%", state_name(w), at.x, at.y, at.w, at.h, w && w->animating ? " moving" : "", w ? wm_content_scale(w) * 100u / 65536u : 0, canvas_camera()->zoom * 100u / 65536u);
    if (word(&p, "say")) { say("", got); return 2; }
    if (word(&p, "click2")) { static const u8 B[4] = { 1, 0, 1, 0 }; static u32 k; if (now - s_since < k * 60) return 1; if (k == 4) { k = 0; return 2; } s_btn = B[k++]; mouse_to(s_x, s_y, 0); return 1; }
    if (word(&p, "win")) {
        static const char *const Z[] = { "float", "left", "right", "top", "bottom", "tl", "tr", "bl", "br" };
        if (word(&p, "back")) { window_t *m = 0; for (int i = 0; i < MAX_WINDOWS; i++) { window_t *o = wm_get_window(i); if (o->active && o->minimized && (!m || o->z_order > m->z_order)) m = o; } if (m) wm_minimize(m); return 2; }
        if (word(&p, "all")) { wm_minimize_all(); gui_damage_all_qa(); return 2; }
        if (!w) { res(false, "no window"); return 2; }
        if (word(&p, "max")) wm_maximize(w); else if (word(&p, "min")) wm_minimize(w); else if (word(&p, "close")) wm_close(w); else if (word(&p, "full")) wm_set_fullscreen(w, !w->fullscreen); else if (word(&p, "center")) wm_center(w);
        else for (u32 i = 0; i < 9; i++) if (word(&p, Z[i])) { wm_focus(w); wm_snap_focused((int)i); break; }
        gui_damage_all_qa(); return 2;
    }
    if (word(&p, "is")) DONE(settled(!kstrcmp(state_name(w), p) || (!w && !kstrcmp(p, "gone")), now, 2500, got));
    if (word(&p, "isrect")) { rect_t r; r.x = num(&p); r.y = num(&p); r.w = num(&p); r.h = num(&p); i32 t = num(&p); DONE(settled(w && !w->animating && near_rect(at, r, t), now, 2500, got)); }
    if (word(&p, "mark")) { if (w) { mark = at; mark_id = w->instance_id; } return 2; }
    if (word(&p, "same")) { window_t *m = wm_find_instance(mark_id); rect_t r = m ? canvas_rect(m->rect) : at; ksprintf(got, "%d,%d %dx%d, was %d,%d %dx%d", r.x, r.y, r.w, r.h, mark.x, mark.y, mark.w, mark.h); i32 t = num(&p); DONE(settled(m && !m->animating && near_rect(r, mark, t), now, 2500, got)); }
    if (word(&p, "fit")) { rect_t f = shell_free(); DONE(settled(w && !w->animating && at.x >= f.x && at.y >= f.y && at.x + at.w <= f.x + f.w && at.y + at.h <= f.y + f.h, now, 2500, got)); }
    if (word(&p, "grab")) { i32 k = num(&p); mouse_to(at.x + at.w * k / 100, at.y + TITLEBAR_H / 2, 0); return 2; }
    if (word(&p, "corner")) { mouse_to(at.x + at.w - 4, at.y + at.h - 4, 0); return 2; }
    if (word(&p, "btn")) { i32 c = word(&p, "min") ? WM_CONTROL_MIN : word(&p, "max") ? WM_CONTROL_MAX : WM_CONTROL_CLOSE; mouse_to(wm_control_x(at.x, at.w, c) + 8, at.y + TITLEBAR_H / 2, 0); return 2; }
    if (word(&p, "glide")) {
        static i32 fx, fy; i32 x = num(&p), y = num(&p), ms = num(&p); static u32 last;
        if (s_since == now) { fx = s_x; fy = s_y; last = 0; }
        i32 t = (i32)(now - s_since); if (t >= ms) { mouse_to(x, y, 0); return 2; }
        if (now - last >= 8) { last = now; mouse_to(fx + (x - fx) * t / ms, fy + (y - fy) * t / ms, 0); }
        return 1;
    }
    if (word(&p, "menu")) DONE(settled(ctxmenu_visible() == (num(&p) != 0), now, 1500, ctxmenu_visible() ? "open" : "closed"));
    if (word(&p, "bar")) { i32 want = num(&p), ms = num(&p), is = shell_bar_shown(); ksprintf(got, "%d/256 of it after %u ms", is, now - s_since); bool ok = is == (want ? 256 : 0); if (ok && ms) say("", got); DONE(settled(ok, now, ms ? (u32)ms : 1500, got)); }
    if (word(&p, "barheld")) { i32 want = num(&p), ms = num(&p), is = shell_bar_shown(); ksprintf(got, "%d/256 of it after %u ms", is, now - s_since); if (is != (want ? 256 : 0)) return res(false, got), 2; if (now - s_since < (u32)ms) return 1; return res(true, 0), 2; }
    if (word(&p, "res")) { i32 rw = num(&p); int e = vesa_set_mode((u16)rw, (u16)num(&p)); gui_damage_all_qa(); ksprintf(got, "%ux%u", SCREEN_W, SCREEN_H); res(!e, got); return 2; }
    if (word(&p, "cs")) { i32 k = num(&p), is = w ? (i32)(((u64)wm_content_scale(w) * 1000u / 65536u + 5) / 10u) : 0; DONE(settled(is == k, now, 1500, got)); }
    if (word(&p, "enlarge")) {                              /* its content that large, the window with it */
        u32 s = cscale_step((u32)((u64)(u32)num(&p) * 65536u / 100u)), was = w ? wm_content_scale(w) : 0; rect_t room = shell_free();
        if (!w) return 2;
        i32 ww = (i32)((u64)(u32)w->rect.w * s / was), hh = (i32)((u64)(u32)w->rect.h * s / was);
        if (ww > room.w) ww = room.w;
        if (hh > room.h) hh = room.h;
        w->cscale = s == CSCALE_ONE ? 0 : s;
        wm_center(w); w->rect = w->target_rect = canvas_unrect(rect_make(room.x + (room.w - ww) / 2, room.y + (room.h - hh) / 2, ww, hh));
        w->animating = false; wm_touch(w); gui_damage_all_qa();
        return 2;
    }
    if (word(&p, "direct")) DONE(settled(w && !w->animating && canvas_camera()->zoom == 65536u && wm_content_direct(w), now, 2500, got));
    if (word(&p, "pixels")) {                               /* pixels N: drawn by one processor and by all, N times the same? How long each? */
        extern u32 par_qa_off, par_qa[4];
        u32 n = (u32)num(&p), W = SCREEN_W, H = SCREEN_H, s = 77, bad = 0; u64 us[2][6] = { { 0 } }; const size_t all = (size_t)W * H * 4;
        u32 *src = (u32 *)kmalloc(all), *was = (u32 *)kmalloc(all), *a = (u32 *)kmalloc(all), *b = (u32 *)kmalloc(all);
        if (!src || !was || !a || !b) { res(false, "pixels: no memory"); return 2; }
        #define RND(m) ((s = s * 1103515245u + 12345u, s >> 12) % (m))
        for (size_t i = 0; i < (size_t)W * H; i++) { s = s * 1103515245u + 12345u; u32 al = s >> 28 < 6 ? 255 : s >> 28 < 9 ? 0 : s >> 20 & 255; src[i] = al << 24 | (s >> 16 & 255) * al / 255 << 16 | (s >> 8 & 255) * al / 255 << 8 | (s & 255) * al / 255; }
        gfx_present_settle(); latecursor_drop(); gfx_screen_copy(was); gfx_clear_clip_base(); u32 had = par_qa[2];
        for (u32 i = 0; i < n; i++) {
            u32 op = i % 6; i32 w = 200 + (i32)RND(W - 200), h = 100 + (i32)RND(H - 100), x = (i32)RND(W) - w / 2, y = (i32)RND(H) - h / 2; u32 k = RND(7), c = RND(0xFFFFFF); u8 al = (u8)(3 + RND(249));
            u32 du = 40000 + RND(120000); static const u32 key[4] = { 0x102030, 0x405060, 0x708090, 0x102030 };
            for (int one = 1; one >= 0; one--) {
                par_qa_off = (u32)one; kmemcpy((void *)(uintptr_t)gfx_qa_back(), was, all); par_crew(W * H);
                u64 t0 = perf_now_us();
                switch (op) {
                case 0: gfx_rect_blend(x, y, w, h, c, al); break;
                case 1: gfx_blend_premul(x, y, w, h, src, k & 1 ? w : (i32)W, k & 1 ? h : (i32)H, W, (k & 2) != 0); break;
                case 2: gfx_blit_window(x, y, w, h, src, k & 1 ? w : (i32)W, k & 1 ? h : (i32)H, W, 0, 0, k & 1 ? 65536u : du, 12, (k & 2) != 0, k & 4 ? gfx_frost() : NULL, 255); break;
                case 3: gfx_glass_rect(x, y, w, h, 14, c, al); break;
                case 4: gfx_glass_keyed(x, y, w, h, key, al); break;
                default: gfx_rect(x, y, w, h, c); gfx_blit_window(x, y, w, h, src, w, h, W, 0, 0, 65536u, 12, false, gfx_frost(), 255); break;
                }
                us[one][op] += perf_now_us() - t0;
                gfx_screen_copy(one ? a : b);
            }
            if (kmemcmp(a, b, all)) { bad++; ksprintf(got, "[wl-qa]   pixels differ: kind %u, %d,%d %dx%d\n", op, x, y, w, h); serial_write(got); }
        }
        {   /* another processor meets a fault in the middle of it: the work is done all the same, and that processor helps again */
            kmemset(a, 0, all); u32 before = par_qa[2], again = 0;
            for (u32 i = 0; i < 20; i++) { par_crew(W * H); par_rows(0, (i32)H, (i32)W, trip_rows, a); }
            for (size_t i = 0; i < (size_t)W * H; i++) if (a[i] != 7) again++;
            u32 after = par_qa[2]; for (u32 i = 0; i < 20; i++) { par_crew(W * H); gfx_rect_blend(0, 0, (i32)W, (i32)H, 0x808080, 99); }
            ksprintf(got, "[wl-qa]   faults elsewhere: %u, pixels missing: %u, strips by others afterwards: %u\n", s_trips, again, par_qa[2] - after); serial_write(got); (void)before;
            if (again || (smp_cpu_count() > 1 && (!s_trips || par_qa[2] == after))) bad += 1000;
        }
        par_rest(); par_qa_off = 0; kmemcpy((void *)(uintptr_t)gfx_qa_back(), was, all); kfree(src); kfree(was); kfree(a); kfree(b); gui_damage_all_qa();
        ksprintf(got, "%u of %u pictures differ, %u strips by others; us one / all: tint %u/%u blend %u/%u window %u/%u glass %u/%u keyed %u/%u fill %u/%u", bad, n, par_qa[2] - had,
            (u32)us[1][0], (u32)us[0][0], (u32)us[1][1], (u32)us[0][1], (u32)us[1][2], (u32)us[0][2], (u32)us[1][3], (u32)us[0][3], (u32)us[1][4], (u32)us[0][4], (u32)us[1][5], (u32)us[0][5]);
        res(!bad && (smp_cpu_count() < 2 || par_qa[2] > had), got); return 2;
    }
    if (word(&p, "work")) {                                 /* work MS MOST: every frame of that time; on average at most so many us each */
        extern u32 par_qa[4]; static u32 ph[4], pics; static u64 had[12], idle0; extern u64 sched_qa[12]; void lx_qa_calls(void); u64 sched_qa_idle(void);
        if (s_since == now || !pics) { kmemset(&s_work, 0, sizeof s_work); kmemset(winqa_part, 0, sizeof winqa_part); winqa_own = 0; pics = wl_win_qa_pictures() + 1; kmemcpy(had, sched_qa, sizeof had); kmemcpy(ph, par_qa, sizeof ph); idle0 = sched_qa_idle(); lx_qa_calls(); return 1; }
        u32 ms = (u32)num(&p), most = (u32)num(&p), n = s_work.n ? s_work.n : 1, t = now - s_since;
        if (t < ms) return 1;
        ksprintf(got, "%u frames a second, %u us each, %u its own (apps %u, drawing %u, screen %u), %u at most, longest wait %u ms, programs' pictures %u a second",
                 s_work.n * 1000u / t, s_work.sum / n, (u32)(winqa_own / perf_mhz() / n), winqa_part[0] / n, winqa_part[1] / n, winqa_part[2] / n, s_work.most, s_work.gap, (wl_win_qa_pictures() + 1 - pics) * 1000u / t);
        { u64 all = (u64)t * 1000 * perf_mhz() / 1000; char b[300];
          ksprintf(b, "[core1] per mille: deciding %u, interrupt ends %u, idle task %u, waking others %u, own timer %u; a second: wakes %u, timers %u, decisions %u, interrupts %u, calls %u\n", (u32)((sched_qa[0] - had[0]) / all), (u32)((sched_qa[2] - had[2]) / all), (u32)((sched_qa_idle() - idle0) / all),
                   (u32)((sched_qa[5] - had[5]) / all), (u32)((sched_qa[7] - had[7]) / all), (u32)((sched_qa[6] - had[6]) * 1000 / t), (u32)((sched_qa[8] - had[8]) * 1000 / t),
                   (u32)((sched_qa[1] - had[1]) * 1000 / t), (u32)((sched_qa[3] - had[3]) * 1000 / t), (u32)((sched_qa[4] - had[4]) * 1000 / t)); serial_write(b); lx_qa_calls();
#ifdef CAREOS_SMP
          { extern volatile u32 smp_qa_quick[2]; ksprintf(b, "[quick] answered elsewhere %u, rings spared %u\n", smp_qa_quick[0], smp_qa_quick[1]); serial_write(b); smp_qa_quick[0] = smp_qa_quick[1] = 0; }
#endif
          ksprintf(b, "[hands] works %u, strips here %u, by others %u, woken %u\n", par_qa[0] - ph[0], par_qa[1] - ph[1], par_qa[2] - ph[2], par_qa[3] - ph[3]); serial_write(b); }
        pics = 0; res(!most || s_work.sum / n <= most, got); return 2;
    }
    if (word(&p, "meter")) { kmemset(&s_meter, 0, sizeof s_meter); s_meter.on = true; mark_ms = now; return 2; }
    if (word(&p, "rate")) {
        while (*p && *p != ' ') p++;
        s_meter.on = false;
        for (u32 i = 1; i < s_meter.n && i < 64; i++) if (s_meter.at[i] - s_meter.at[i - 1] > 30) { char b[128]; ksprintf(b, "[wl-qa]   wait of %u ms before frame %u at %u ms, why %x\n", s_meter.at[i] - s_meter.at[i - 1], i, s_meter.at[i] - s_meter.first_ms, s_meter.why[i]); serial_write(b); }
        u32 ms = s_meter.last_ms - s_meter.first_ms, f = ms ? (s_meter.n - 1) * 1000u / ms : 0;
        ksprintf(got, "%u frames in %u ms, %u a second, longest wait %u ms, work %u us each, %u at most", s_meter.n, ms, f, s_meter.gap, s_meter.n ? s_meter.work_sum / s_meter.n : 0, s_meter.work);
        res(f >= (u32)num(&p), got); return 2;
    }
    if (word(&p, "film")) { s_film.n = 0; s_film.want = (u32)num(&p); s_film.gap = (u32)num(&p); s_film.next = now; if (s_film.want > FILM_MAX) s_film.want = FILM_MAX; return 2; }
    if (word(&p, "sheet")) {
        u32 cw = SCREEN_W / 4, ch = SCREEN_H / 4; char l[160]; l[0] = 0;
        s_film.want = 0;
        for (u32 i = 0; i < FILM_MAX; i++) for (u32 y = 0; y < ch; y++) {
            u32 *row = (u32 *)((u8 *)FRAMEBUFFER + (size_t)(i / 4 * ch + y) * SCREEN_PITCH) + i % 4 * cw;
            for (u32 x = 0; x < cw; x++) row[x] = i < s_film.n && s_film.px[i] && y && x ? s_film.px[i][y * cw + x] : 0;
        }
        for (u32 i = 0; i < s_film.n; i++) { ksprintf(got, " %u", s_film.at[i] - s_film.at[0]); kstrcat(l, got); }
        serial_write("[wl-qa] film"); serial_write(l); serial_write("\n[wl-qa] shot "); serial_write(p); serial_write("\n");
        u32 t0 = timer_ms(); while (timer_ms() - t0 < 1700) task_rest_until(timer_ms() + 20);
        gui_damage_all_qa(); return 2;
    }
    if (word(&p, "reduce")) { wm_pref_set_reduce_motion(num(&p) != 0); return 2; }
    if (word(&p, "canvas")) { canvas_enable(num(&p) != 0); gui_damage_all_qa(); return 2; }
    (void)mark_ms;
#undef DONE
    return 0;
}
