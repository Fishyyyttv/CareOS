# CareOS Motion Physics & Solid Visual Refresh Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give CareOS macOS-style motion and make the desktop match the user's three mockups:
- motion: spring window open/close, a Genie minimize into the app's dock icon, dock magnification, momentum scrolling with rubber-banding, a notification stack that glides, and desktop widgets that lift and snap to a grid
- visuals: solid, opaque panels with 1 px borders and drop shadows (no glassmorphism), a sans UI font with a monospace Terminal, a navy/violet palette and matching wallpaper, restyled widgets and notifications

**Architecture:** One small pure motion library (`gui/motion.c`: fixed-point springs, easing, friction, rubber band, falloff) drives every animation from a millisecond `dt`. Scaled and Genie window animations work on a one-time snapshot of the window (captured in z-order, then the backbuffer is restored), drawn by CPU scanline warps, not a GPU mesh. Visual changes are mostly palette plus one change in `gfx_glass_panel_ex` (solid instead of blurred), so every existing caller changes look at once, and the frame gets cheaper.

**Tech Stack:** Freestanding C, Q16.16 fixed-point (`i64` intermediates), existing `gfx_*` primitives, host unit tests (`make host-test`), QEMU/VirtualBox QA from the first plan.

**Spec (inputs, verbatim sources):**
- The user's pasted prompt specs of 2026-09-26: Genie (ease-in-out quintic `cubic-bezier(0.83,0,0.17,1)`, bottom rows converge first), spring open (0.85→1.0, mass 1, stiffness 170, damping 15, slight overshoot, ~400 ms), dock magnification (Gaussian/sine falloff over 3–4 icons, base and max size parameters), inertial scrolling (exponential friction `V = V0·rate^dt`, rubber-band overscroll, critically damped snap-back), notification pool (no allocation; enter from the right with overshoot, older ones glide down, dismissal slides out right and the stack glides up), widgets (lift to 1.03× with a larger shadow, snap to the nearest grid cell with a damped spring). "STRICTLY NO glassmorphism… solid opaque quads with crisp 1px borders and distinct drop shadows." All motion is `dt`-based.
- Mockups: `C:\Users\mhetm\OneDrive\Pictures\Screenshots\Screenshot 2026-09-26 154614.png` (primary: desktop + Terminal), `…155119.png` (Genie in flight, notification stack, Calendar / System Status / To-Do widgets, dock, app-grid popover), `…155113.png` (four-up concept board; the Settings theme picker and Paint tool palette there are **out of scope**, see Deferred).

**Depends on:** `2026-09-26-careos-perf-ram-qol.md` Tasks 1–7. Tasks 1–5 are done on `perf/qol-30fps` @ `336e26c`. This plan needs Task 6 (`gfx_blit_argb`, `gfx_snapshot_rect`, `gui/blit.c`) and Task 7 (`gfx_shadow_soft_hollow`). Execute this plan **after** that plan's Task 7, on the same branch.

## How the pasted specs are adapted to CareOS (read before any task)

| Pasted spec says | CareOS reality (verified) | This plan does |
|---|---|---|
| `float` math, `dt` in seconds | The GUI is kernel code built with `-mno-sse -mno-sse2 -mno-mmx` (`Makefile` `KERN_CFLAGS`). Floats are unavailable there | **Q16.16 fixed-point**, `i64` intermediates, `dt` in integer ms from `timer_ms()` |
| AVX `_mm256_*` / inline `vmovaps ymm` genie mesh | The scheduler saves state with `fxsave` (`kernel/scheduler.c:117`), which covers x87/SSE only. There's no XSAVE/`CR4.OSXSAVE` setup, so **YMM state isn't preserved**: AVX in any task corrupts other tasks, and a `vmovaps` on a misaligned address faults (#GP) | **No AVX.** Genie is a CPU **scanline warp**: one nearest-neighbour row copy per output row. That's O(pixels), needs no rasterizer, and is cheaper than mesh + raster |
| `malloc` in the render loop | `kmalloc` is a first-fit list walk | No per-frame allocation. Pools are static arrays. Snapshot buffers are allocated **once per animation start** and freed at settle |
| Explicit Euler `v += a·dt` with frame `dt` | Frame `dt` varies (paced 16 ms, stalls ≥ 100 ms) | **Semi-implicit Euler in fixed 2 ms substeps**, `dt` clamped to 50 ms. Deterministic and stable (`ω·h ≪ 2`) |
| `stiffness 170, damping 15` "~400 ms" | ζ = 15 / (2√170) = 0.575, ω = 13.0 rad/s: overshoot ≈ 11 % of travel (0.85→1.0 peaks ≈ 1.016), within 0.5 % of rest at ≈ 0.5 s | Keep the given constants as `SPRING_WINDOW`; tests pin peak ∈ [1.010, 1.022] and rest ∈ [300, 700] ms |
| Notification layout by pool index | Pool index ≠ age once slots recycle, so cards would reorder | Layout by **spawn sequence** (newest on top) |
| Base 48 px / max 128 px dock icons | The dock pill is 72 px tall with 48 px slots (`gui/taskbar.c:10-24`) | Function takes base/max parameters. CareOS defaults are **base 40, max 72**, and 48/128 still works via the constants |

## Visual targets (from the mockups)

| ID | Target | Today (`qa/shots2/00-desktop.png`) | Task |
|---|---|---|---|
| V1 | Opaque navy panels (sidebar, dock, cards, popovers) with 1 px border and shadow | Frosted blur + tint + white sheen | 2 |
| V2 | Palette: bg `#0a0f1e`, panels `#0f172a`, window `#0d1321`, border `#1f2a44`, text `#e5e7eb`, accent `#3b82f6` | Darker grey-navy, glass tint | 2 |
| V3 | Window chrome: icon tile + title left; yellow/green/red dots right; 1 px border; no titlebar sheen | Similar layout, sheen, no border | 2 |
| V4 | Sans UI labels (sidebar, menus, titles); Terminal in mono ~16 px with roomy lines | Everything JetBrains Mono 13 px | 3 |
| V5 | Terminal prompt: `user` green, `@careos` cyan, `:~$` default; scrollbar; `$` input bar | Whole prompt one colour | 3 |
| V6 | Dock: grid button · apps · separator · Trash; magnifies smoothly | Linear magnify, no Trash | 7 |
| V7 | Genie funnel into the dock icon | Shrink + fade to the dock centre | 6 |
| V8 | Notification cards top-right: icon tile, bold title, dim body; stack glides | Glass toasts, fixed slots, not clickable | 9 |
| V9 | Right column widgets: Calendar (titled), System Status (graphs), To-Do List | Clock, Calendar, System (meter) | 10 |
| V10 | Deep navy → violet wallpaper with soft diagonal sheets | Dark photographic wallpaper | 11 |

## Global Constraints

- Everything in the first plan's Global Constraints still applies (WSL build, D: scratch, `make host-test`, fail-fast, commit per task, the `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` trailer).
- No `float`/`double` or SIMD intrinsics in GUI code. Q16.16 only: `typedef i32 q16; #define Q16_ONE 65536`.
- No allocation in per-frame paths. Allocations are allowed only at animation start or at window/app open.
- No blur, no translucent panels. The allowed alpha uses are drop shadows, fades during open/close transitions, hover highlights, and anti-aliased glyphs.
- Frame budget: `bash tools/qa/perf-bench.sh` must not regress versus the run recorded before this plan starts. After Task 2 it should improve (no per-frame blur).
- Animation timings are constants in `gui/motion.h`, so they can be tuned in one place.

## Review Focus

1. **Animation interrupted mid-flight.** Minimize during an open spring, close during a Genie, restore while minimizing, or theme/font change mid-animation. Expected: no leaked snapshot buffer and no stuck `animating` window; the new animation starts from the current visual state. *Pinned by* Task 5 Step 7 and Task 6 Step 8 (QA sequences plus a `kmem_used()` check before and after).
2. **Huge `dt`** (a 2 s stall from a network wait or the screensaver). Expected: springs don't explode or teleport past their target. *Pinned by* Task 1 test `test_spring_huge_dt_stable`.
3. **Off-screen or partially off-screen windows** captured for scale/Genie. Expected: no out-of-bounds read or write; off-screen parts are transparent. *Pinned by* Task 4 tests `test_scaled_clip` and `test_scaled_skips_sentinel`.
4. **Scrolling a view shorter than its viewport** (max = 0) and wheel spam at the bound. Expected: it never rests out of bounds and never shows a negative offset beyond the rubber limit. *Pinned by* Task 1 tests `test_scroller_short_content` and `test_scroller_spam_at_bound`.
5. **Proportional UI font with fixed-cell text helpers.** `gfx_str_clipped` steps by the nominal advance (`gui/gfx.c:821`), so with a proportional face it spaces text wrongly and cuts it short. Expected: after Task 3 every clipped label renders with true glyph advances. *Pinned by* Task 3 Step 3 (the fix) and Step 7 (screenshot check of Files/Settings/Browser labels).

---

### Task 1: Motion core: fixed-point springs, easing, friction, rubber band, falloff

**Files:**
- Create: `gui/motion.c`, `gui/motion.h`, `tests/host/test_motion.c`
- Modify: `Makefile` (`C_SRC += gui/motion.c`; `HT_SRC_motion := gui/motion.c`; append `motion` to `HOST_TESTS`)

**Interfaces (Produces, `gui/motion.h`):**

```c
#include "pure.h"
typedef i32 q16;
#define Q16_ONE  65536
#define Q16(x)   ((q16)((x) * 65536))          /* compile-time constants only */
#define PX(q)    ((i32)((q) >> 16))
#define TOQ(px)  ((i64)(px) << 16)

typedef struct { i32 k, c; } spring_cfg_t;     /* stiffness 1/s^2, damping 1/s, mass 1 */
#define SPRING_WINDOW ((spring_cfg_t){170, 15})  /* spec: slight overshoot */
#define SPRING_SNAP   ((spring_cfg_t){400, 40})  /* critically damped: c = 2*sqrt(k) */
#define SPRING_NOTIF  ((spring_cfg_t){260, 24})  /* small overshoot */
#define MOTION_SUBSTEP_MS 2
#define MOTION_MAX_DT_MS  50

typedef struct { i64 x, v, target; i64 xr, vr; } spring_t;  /* x,target: Q16 units; v: Q16 units/s */
void spring_set(spring_t *s, i64 x, i64 target);             /* v = 0 */
void spring_step(spring_t *s, spring_cfg_t cfg, u32 dt_ms);
bool spring_rest(spring_t *s, i64 eps_x, i64 eps_v);         /* snaps to target when true */

q16  ease_in_out_quint(q16 t);                               /* 0..ONE -> 0..ONE */
q16  cos_falloff(i32 dist, i32 radius);                      /* ONE at 0, 0 at >= radius */
i32  rubber_band(i32 overscroll_px, i32 dim_px);             /* iOS curve, c = 0.55 */

#define SCROLL_NOTCH_VEL   1400   /* px/s added per wheel notch */
#define SCROLL_MAX_VEL     7000   /* px/s */
#define SCROLL_FRICTION_2MS 65134 /* Q16 of exp(-2ms/325ms): velocity keeps 99.39 % per 2 ms */
#define SCROLL_FRICTION_1MS 65335 /* Q16 of exp(-1ms/325ms), for the odd final 1 ms substep */
typedef struct { i64 pos, vel; i64 pr, vr; i32 min, max, dim; } scroller_t;
void scroller_init(scroller_t *s, i32 min, i32 max, i32 dim);
void scroller_set_bounds(scroller_t *s, i32 min, i32 max, i32 dim);
void scroller_wheel(scroller_t *s, i32 notches);             /* +: content moves up (pos grows) */
void scroller_jump(scroller_t *s, i32 px);                   /* no animation, clamps */
bool scroller_step(scroller_t *s, u32 dt_ms);                /* true while moving */
i32  scroller_view(const scroller_t *s);                     /* draw offset incl. rubber band */
```

- [ ] **Step 1: Write the failing tests**

`tests/host/test_motion.c`:

```c
#include "pure.h"
#include "motion.h"
#include <assert.h>

static void test_spring_open_curve(void){
    spring_t s; spring_set(&s, TOQ(1) * 85 / 100, TOQ(1));
    i64 peak = 0; u32 t_rest = 0;
    for (u32 t = 0; t < 2000; t += 16) {
        spring_step(&s, SPRING_WINDOW, 16);
        if (s.x > peak) peak = s.x;
        if (!t_rest && spring_rest(&s, TOQ(1) / 200, TOQ(1) / 20)) t_rest = t + 16;
    }
    assert(peak >= TOQ(1) * 1010 / 1000 && peak <= TOQ(1) * 1022 / 1000);   /* overshoot */
    assert(t_rest >= 300 && t_rest <= 700);                                 /* ~0.5 s */
    assert(s.x == TOQ(1) && s.v == 0);
}
static void test_spring_framerate_independent(void){
    spring_t a, b; spring_set(&a, 0, TOQ(500)); spring_set(&b, 0, TOQ(500));
    for (int i = 0; i < 25; i++) spring_step(&a, SPRING_SNAP, 16);    /* 400 ms @ 60 fps  */
    for (int i = 0; i < 50; i++) spring_step(&b, SPRING_SNAP, 8);     /* 400 ms @ 125 fps */
    assert(a.x == b.x);                                               /* 2 ms substeps: exact */
    spring_t c; spring_set(&c, 0, TOQ(500));
    for (int i = 0; i < 57; i++) spring_step(&c, SPRING_SNAP, 7);     /* 399 ms @ 144 fps */
    i64 d = c.x - a.x; if (d < 0) d = -d;
    assert(d < TOQ(5));                                               /* within 5 px */
}
static void test_spring_critical_no_overshoot(void){
    spring_t s; spring_set(&s, 0, TOQ(300));
    /* Semi-implicit Euler is marginally under-damped; allow < 0.5 px. */
    for (int i = 0; i < 200; i++) { spring_step(&s, SPRING_SNAP, 10); assert(s.x <= TOQ(300) + TOQ(1) / 2); }
}
static void test_spring_huge_dt_stable(void){
    spring_t s; spring_set(&s, 0, TOQ(100));
    spring_step(&s, SPRING_WINDOW, 5000);          /* clamped to 50 ms */
    assert(s.x > 0 && s.x < TOQ(100) * 2);
}
static void test_ease(void){
    assert(ease_in_out_quint(0) == 0 && ease_in_out_quint(Q16_ONE) == Q16_ONE);
    assert(ease_in_out_quint(Q16_ONE / 2) == Q16_ONE / 2);
    q16 a = ease_in_out_quint(Q16_ONE / 4), b = ease_in_out_quint(Q16_ONE * 3 / 4);
    assert(a < Q16_ONE / 20);                      /* slow start: 16*(1/4)^5 = 1.6% */
    i32 sym = (a + b) - Q16_ONE; if (sym < 0) sym = -sym; assert(sym <= 4);
    q16 prev = 0; for (q16 t = 0; t <= Q16_ONE; t += Q16_ONE / 64) { q16 e = ease_in_out_quint(t); assert(e >= prev); prev = e; }
}
static void test_falloff(void){
    assert(cos_falloff(0, 200) == Q16_ONE && cos_falloff(200, 200) == 0 && cos_falloff(900, 200) == 0);
    assert(cos_falloff(-50, 200) == cos_falloff(50, 200));
    q16 prev = Q16_ONE; for (i32 d = 0; d <= 200; d += 10) { q16 f = cos_falloff(d, 200); assert(f <= prev); prev = f; }
    i32 mid = cos_falloff(100, 200) - Q16_ONE / 2; if (mid < 0) mid = -mid; assert(mid < Q16_ONE / 100);
}
static void test_rubber(void){
    assert(rubber_band(0, 800) == 0);
    i32 prev = 0; for (i32 x = 1; x < 5000; x += 37) { i32 r = rubber_band(x, 800); assert(r >= prev && r <= x * 55 / 100 + 1 && r < 800); prev = r; }
}
static void test_scroller_decays_in_bounds(void){
    scroller_t s; scroller_init(&s, 0, 10000, 600);
    scroller_wheel(&s, 3);
    for (int i = 0; i < 400; i++) scroller_step(&s, 16);
    assert(!scroller_step(&s, 16));
    assert(scroller_view(&s) > 0 && scroller_view(&s) <= 10000);
}
static void test_scroller_spam_at_bound(void){
    scroller_t s; scroller_init(&s, 0, 1000, 600); scroller_jump(&s, 990);
    i32 worst = 0;
    for (int i = 0; i < 300; i++) { if (i < 40) scroller_wheel(&s, 1); scroller_step(&s, 16);
        i32 v = scroller_view(&s); if (v > worst) worst = v; }
    assert(worst <= 1000 + 600 * 55 / 100);          /* rubber limit */
    assert(scroller_view(&s) == 1000);               /* springs back, rests at bound */
}
static void test_scroller_short_content(void){
    scroller_t s; scroller_init(&s, 0, 0, 600);
    scroller_wheel(&s, 5); for (int i = 0; i < 300; i++) scroller_step(&s, 16);
    assert(scroller_view(&s) == 0);
    scroller_wheel(&s, -5); for (int i = 0; i < 300; i++) scroller_step(&s, 16);
    assert(scroller_view(&s) == 0);
}
static void test_scroller_framerate(void){
    scroller_t a, b; scroller_init(&a, 0, 100000, 600); scroller_init(&b, 0, 100000, 600);
    scroller_wheel(&a, 4); scroller_wheel(&b, 4);
    for (int i = 0; i < 60; i++) scroller_step(&a, 16);
    for (int i = 0; i < 137; i++) scroller_step(&b, 7);
    i32 d = scroller_view(&a) - scroller_view(&b); if (d < 0) d = -d; assert(d <= 3);
}
int main(void){
    test_spring_open_curve(); test_spring_framerate_independent(); test_spring_critical_no_overshoot();
    test_spring_huge_dt_stable(); test_ease(); test_falloff(); test_rubber();
    test_scroller_decays_in_bounds(); test_scroller_spam_at_bound(); test_scroller_short_content();
    test_scroller_framerate();
    puts("motion OK"); return 0;
}
```

- [ ] **Step 2: Run to verify it fails**

`make host-test` → FAIL (`motion.h` missing).

- [ ] **Step 3: Implement `gui/motion.c`**

```c
/* gui/motion.c -- fixed-point motion physics shared by every CareOS animation.
 * Q16.16 values, i64 intermediates, dt in ms integrated in fixed 2 ms
 * substeps (semi-implicit Euler) so results do not depend on frame rate. */
#include "motion.h"

void spring_set(spring_t *s, i64 x, i64 target) {
    s->x = x; s->target = target; s->v = 0; s->xr = 0; s->vr = 0;
}

void spring_step(spring_t *s, spring_cfg_t c, u32 dt_ms) {
    if (dt_ms > MOTION_MAX_DT_MS) dt_ms = MOTION_MAX_DT_MS;
    while (dt_ms) {
        i64 h = dt_ms < MOTION_SUBSTEP_MS ? dt_ms : MOTION_SUBSTEP_MS;
        i64 a  = -(i64)c.k * (s->x - s->target) - (i64)c.c * s->v;  /* units/s^2 */
        i64 vn = a * h + s->vr;  s->v += vn / 1000; s->vr = vn % 1000;
        i64 xn = s->v * h + s->xr; s->x += xn / 1000; s->xr = xn % 1000;
        dt_ms -= (u32)h;
    }
}

bool spring_rest(spring_t *s, i64 eps_x, i64 eps_v) {
    i64 dx = s->x - s->target, v = s->v;
    if (dx < 0) dx = -dx;
    if (v < 0) v = -v;
    if (dx > eps_x || v > eps_v) return false;
    s->x = s->target; s->v = 0; s->xr = s->vr = 0;
    return true;
}

/* easeInOutQuint: 16t^5 below 1/2, 1 - (2-2t)^5/2 above. Matches the spec's
 * cubic-bezier(0.83,0,0.17,1) to within ~1 % across the range. */
q16 ease_in_out_quint(q16 t) {
    if (t <= 0) return 0;
    if (t >= Q16_ONE) return Q16_ONE;
    if (t < Q16_ONE / 2) {
        i64 p = t; for (int i = 0; i < 4; i++) p = (p * t) >> 16;
        return (q16)(16 * p);
    }
    i64 u = 2 * (i64)Q16_ONE - 2 * (i64)t;
    i64 p = u; for (int i = 0; i < 4; i++) p = (p * u) >> 16;
    return (q16)(Q16_ONE - p / 2);
}

/* (1 + cos(pi*i/32)) / 2 in Q16, i = 0..32. */
static const q16 k_cosf[33] = {
    65536,65378,64906,64125,63042,61667,60014,58098,55938,53556,50973,48215,45308,
    42280,39161,35980,32768,29556,26375,23256,20228,17321,14563,11980, 9598, 7438,
     5522, 3869, 2494, 1411,  630,  158,    0 };

q16 cos_falloff(i32 dist, i32 radius) {
    if (dist < 0) dist = -dist;
    if (radius <= 0 || dist >= radius) return 0;
    i64 pos = (i64)dist * 32 * Q16_ONE / radius;        /* Q16 index into table */
    i32 i = (i32)(pos >> 16); i64 f = pos & 0xFFFF;
    return (q16)(k_cosf[i] + ((k_cosf[i + 1] - k_cosf[i]) * f >> 16));
}

/* f(x) = (1 - 1/(x*c/d + 1)) * d = d - d^2/(x*c + d), c = 0.55 */
i32 rubber_band(i32 x, i32 d) {
    if (x <= 0 || d <= 0) return 0;
    i64 xc = (i64)x * 11 / 20;
    return (i32)((i64)d - (i64)d * d / (xc + d));
}

void scroller_init(scroller_t *s, i32 min, i32 max, i32 dim) {
    s->pos = TOQ(min); s->vel = 0; s->pr = s->vr = 0;
    scroller_set_bounds(s, min, max, dim);
}
void scroller_set_bounds(scroller_t *s, i32 min, i32 max, i32 dim) {
    if (max < min) max = min;
    s->min = min; s->max = max; s->dim = dim > 1 ? dim : 1;
}
void scroller_wheel(scroller_t *s, i32 notches) {
    s->vel += TOQ(notches) * SCROLL_NOTCH_VEL;
    if (s->vel >  TOQ(SCROLL_MAX_VEL)) s->vel =  TOQ(SCROLL_MAX_VEL);
    if (s->vel < -TOQ(SCROLL_MAX_VEL)) s->vel = -TOQ(SCROLL_MAX_VEL);
}
void scroller_jump(scroller_t *s, i32 px) {
    if (px < s->min) px = s->min;
    if (px > s->max) px = s->max;
    s->pos = TOQ(px); s->vel = 0; s->pr = s->vr = 0;
}

bool scroller_step(scroller_t *s, u32 dt_ms) {
    if (dt_ms > MOTION_MAX_DT_MS) dt_ms = MOTION_MAX_DT_MS;
    i64 lo = TOQ(s->min), hi = TOQ(s->max);
    while (dt_ms) {
        i64 h = dt_ms < MOTION_SUBSTEP_MS ? dt_ms : MOTION_SUBSTEP_MS;
        i64 bound = s->pos < lo ? lo : (s->pos > hi ? hi : s->pos);
        if (bound != s->pos) {
            /* Out of bounds: critically damped spring back to the edge. */
            i64 a  = -(i64)SPRING_SNAP.k * (s->pos - bound) - (i64)SPRING_SNAP.c * s->vel;
            i64 vn = a * h + s->vr; s->vel += vn / 1000; s->vr = vn % 1000;
        } else {
            /* V = V0 * r^dt, with r matched to this substep's length so a 7 ms
             * frame (2+2+2+1) decays exactly like 7 ms, not like 8. */
            s->vel = (s->vel * (h == 2 ? SCROLL_FRICTION_2MS : SCROLL_FRICTION_1MS)) >> 16;
        }
        i64 xn = s->vel * h + s->pr; s->pos += xn / 1000; s->pr = xn % 1000;
        dt_ms -= (u32)h;
    }
    i64 av = s->vel < 0 ? -s->vel : s->vel;
    bool in = s->pos >= lo && s->pos <= hi;
    if (av < TOQ(5)) {
        if (in) {
            /* The discrete spring can settle a hair inside the edge; a view
             * resting 0.x px short of its bound would never read as "at end". */
            if (s->pos - lo < TOQ(1)) s->pos = lo;
            else if (hi - s->pos < TOQ(1)) s->pos = hi;
            s->vel = 0; return false;
        }
        i64 bound = s->pos < lo ? lo : hi, d = s->pos - bound; if (d < 0) d = -d;
        if (d < TOQ(1) / 2) { s->pos = bound; s->vel = 0; return false; }
    }
    return true;
}

i32 scroller_view(const scroller_t *s) {
    i32 p = PX(s->pos);
    if (p < s->min) return s->min - rubber_band(s->min - p, s->dim);
    if (p > s->max) return s->max + rubber_band(p - s->max, s->dim);
    return p;
}
```

(`k_cosf[i] = round(65536*(1+cos(πi/32))/2)`, generated with `python3 -c "import math;print([round(65536*(1+math.cos(math.pi*i/32))/2) for i in range(33)])"`. The friction constants are `round(65536*exp(-h/325))` for h = 2 and 1 ms.)

- [ ] **Step 4: Run to verify pass**

`make host-test` → `motion OK`. If `test_spring_open_curve`'s window check fails, print `peak` and `t_rest` and compare them to the analytic values in the adaptation table before touching the constants. The constants are the user's.

- [ ] **Step 5: Commit**

```bash
git add gui/motion.c gui/motion.h tests/host/test_motion.c Makefile
git commit -m "feat(motion): fixed-point springs, quint easing, friction, rubber band, cos falloff"
```

---

### Task 2: Solid visual language (no glass) + palette + window chrome

**Files:**
- Modify: `gui/gfx.c:483-495` (`gfx_glass_panel_ex` → solid), `gui/theme.c` (dark palette), `gui/wm.c` (`draw_window` chrome), `gui/gui.h` (`CDL_*` constants)

**Interfaces:**
- Produces: `void gfx_panel(i32 x, i32 y, i32 w, i32 h, i32 r);`, the solid panel (fill `COL_GLASS_TINT` + 1 px `COL_BORDER`). `gfx_glass_panel*` remain as thin wrappers, so there are no caller changes in this task.

- [ ] **Step 1: Record the before**

`bash tools/qa/perf-bench.sh` (note the `RESULT` line). Then build `make QA_AUTOLOGIN=1` and take a desktop screendump through the qa monitor scripts; save it as `../qa/visual-before.png`.

- [ ] **Step 2: Make panels solid**

Replace `gfx_glass_panel_ex` and `gfx_glass_panel` in `gui/gfx.c`:

```c
/* Solid panel: opaque fill + crisp 1px border. CareOS dropped glassmorphism
 * (2026-09-26 visual spec): no backdrop blur, no translucency, no sheen. The
 * old glass entry points forward here so every caller changes at once, and
 * each panel stops costing a per-frame blur. */
void gfx_panel(i32 x, i32 y, i32 w, i32 h, i32 r) {
    gfx_rect_rounded(x, y, w, h, r, COL_GLASS_TINT);
    gfx_rect_rounded_outline(x, y, w, h, r, COL_BORDER);
}
void gfx_glass_panel_ex(i32 x, i32 y, i32 w, i32 h, i32 r, u32 tint, u8 alpha, i32 blur) {
    (void)alpha; (void)blur;
    gfx_rect_rounded(x, y, w, h, r, tint);
    gfx_rect_rounded_outline(x, y, w, h, r, COL_BORDER);
}
void gfx_glass_panel(i32 x, i32 y, i32 w, i32 h, i32 r) { gfx_panel(x, y, w, h, r); }
```

Declare `gfx_panel` in `gui/gui.h`. `gfx_blur_region` stays defined but now has no callers. Confirm with `grep -rn gfx_blur_region gui apps` → only its definition.

The launcher search field (`gui/launcher.c:322`) passes `COL_GLASS_TINT, 90`. It now renders as a solid tinted field, which is intended (see V1).

- [ ] **Step 3: Palette**

In `gui/theme.c`, set the **dark** theme's fields to the mockup palette (the struct fields are listed in `gui/gui.h:80-86`):

| field | value | field | value |
|---|---|---|---|
| `bg` | `rgb(0x0a,0x0f,0x1e)` | `text` | `rgb(0xe5,0xe7,0xeb)` |
| `surface` | `rgb(0x0d,0x13,0x21)` | `dim` | `rgb(0x94,0xa3,0xb8)` |
| `surface2` | `rgb(0x11,0x18,0x27)` | `muted` | `rgb(0x64,0x74,0x8b)` |
| `surface3` | `rgb(0x16,0x1f,0x33)` | `primary` / `accent` | `rgb(0x3b,0x82,0xf6)` |
| `border` | `rgb(0x1f,0x2a,0x44)` | `success` | `rgb(0x4a,0xde,0x80)` |
| `winbar` | `rgb(0x11,0x18,0x27)` | `info` | `rgb(0x38,0xbd,0xf8)` |
| `taskbar` | `rgb(0x0f,0x17,0x2a)` | `warning` / `error` | `rgb(0xf5,0x9e,0x0b)` / `rgb(0xef,0x44,0x44)` |
| `glass_tint` (= panel) | `rgb(0x0f,0x17,0x2a)` | `input_bg` | `rgb(0x0b,0x11,0x1f)` |
| `selection` / `hover` | `rgb(0x1d,0x4e,0xd8)` / `rgb(0x1a,0x24,0x3b)` | `shadow`, `shadow_alpha` | `rgb(0,0,0)`, `110` |

Keep `is_dark` and the light theme's structure. For the light theme set only `glass_tint = surface2` and `shadow_alpha = 60`, so it's opaque too. If a field named here doesn't exist, skip it. Don't add fields in this task.

- [ ] **Step 4: Window chrome**

In `gui/wm.c` `draw_window`:
- delete the titlebar sheen `gfx_rect_blend(wx + 1, wy + 1, wd - 2, TITLEBAR_H - 2, COL_WHITE, w->focused ? 25 : 12);`
- after the body and titlebar are drawn, add a 1 px frame and a titlebar hairline:

  ```c
  gfx_rect_rounded_outline(wx, wy, wd, ht, CDL_R_WINDOW, COL_BORDER);
  gfx_hline(wx + 1, wy + TITLEBAR_H - 1, wd - 2, COL_BORDER);
  ```

- traffic lights: keep their positions (right side, yellow/green/red as today) and set their colours to `rgb(0xf5,0xb8,0x3d)`, `rgb(0x3f,0xcf,0x5f)` and `rgb(0xef,0x4d,0x4d)`.

Shadows stay (Task 7 of the first plan made them hollow). Make them a bit stronger to separate opaque windows: in `gui/gui.h` raise `CDL_SHADOW_ALPHA` by about 30 % (read the current value first) and keep the blur.

- [ ] **Step 5: Build, screenshot, bench**

`make QA_AUTOLOGIN=1`, then screendump to `../qa/visual-after-t2.png`. Compare with `…154614.png`: the sidebar, dock, cards and window are solid navy with thin borders, and there's no frosting anywhere. Run `bash tools/qa/perf-bench.sh`: expect p95 **lower** than Step 1, since blur was a per-frame cost for the dock and toasts. Record both numbers.

- [ ] **Step 6: Commit**

```bash
make
git add gui/gfx.c gui/gui.h gui/theme.c gui/wm.c
git commit -m "feat(ui): solid panels with 1px borders (no glassmorphism), mockup palette (bench: <before> -> <after>)"
```

---

### Task 3: Typography: sans UI, mono Terminal, prompt colours

**Files:**
- Modify: `gui/font.c`, `gui/font.h` (override API)
- Modify: `gui/gfx.c:821-827` (`gfx_str_clipped` proportional-correct)
- Modify: `kernel/settings.c:135` (default family)
- Modify: `apps/app_terminal.c` (mono H3 under override, prompt segment colours)

**Interfaces:**
- Produces: `void font_override_begin(u32 family_index); void font_override_end(void);` (non-nesting; `font_face_at`/`font_bold_face_at` honour it), plus `#define FONT_FAMILY_MONO 0` (JetBrains Mono) and `#define FONT_FAMILY_SANS 5` (IBM Plex Sans) in `font.h`. `#define TERM_FONT FONT_H3` in `app_terminal.c`.

- [ ] **Step 1: Override API**

In `gui/font.c`:

```c
static i32 s_override = -1;
void font_override_begin(u32 idx) { if (idx < REGISTRY_COUNT) s_override = (i32)idx; }
void font_override_end(void)      { s_override = -1; }
static u32 effective(void) { return s_override >= 0 ? (u32)s_override : active_index; }
```

Replace every read of `active_index` inside `font_face_at` and `font_bold_face_at` with `effective()`. Declare the two public functions and the two `FONT_FAMILY_*` defines in `gui/font.h`. The indices must match `registry[]` order at `gui/font.c:14-22`: 0 = JetBrains Mono, 5 = IBM Plex Sans. Verify before committing.

- [ ] **Step 2: Default UI font = sans**

`kernel/settings.c:135`: `g_settings.font_family = 5;   /* IBM Plex Sans (UI); Terminal forces mono */`.
Existing disks keep their saved choice. To see the new default on the dev disk, choose IBM Plex Sans in Settings → Personalize (or `make reset-disk`, which wipes users/data; ask the user first).

- [ ] **Step 3: Fix `gfx_str_clipped` for proportional faces**

Replace its body (`gui/gfx.c:821-827`):

```c
void gfx_str_clipped(i32 x, i32 y, i32 maxw, const char *s, u32 fg, u32 bg) {
    /* Walk real glyph advances: the old code stepped by the nominal cell width,
     * which mis-spaced and truncated proportional faces. */
    const font_face_t *f = font_face_at((u32)FONT_BODY);
    i32 px = x, sc = (i32)GFX_FONT_SCALE;
    for (u32 i = 0; s[i]; i++) {
        i32 adv = glyph_adv(f, (u8)s[i]) * sc;
        if (px + adv > x + maxw) break;
        gfx_char(px, y, s[i], fg, bg);
        px += adv;
    }
}
```

(`glyph_adv` is the static helper at `gui/gfx.c:636`. `gfx_str_clipped` must be defined after it; move the function if needed.)

- [ ] **Step 4: Terminal in mono 16 px with roomy lines**

In `apps/app_terminal.c`:
- add `#define TERM_FONT FONT_H3`
- at the top of `app_terminal_draw` add `font_override_begin(FONT_FAMILY_MONO);`, and before **every** `return` and at the end add `font_override_end();`
- in `term_metrics` (first plan, Task 17) wrap the body in the same override and set `m.lh = gfx_line_h_ex(TERM_FONT) + 5;`
- `term_char_w` becomes `return gfx_str_width_n(&c, 1, TERM_FONT);`. It's only called from `term_relayout` inside the draw, so the override is active.
- draw output lines with `gfx_str_ex(m.text_x, y, tmp, col, COL_TRANSPARENT, TERM_FONT)` inside the existing `gfx_set_clip` (glyphs go through `gfx_setpixel_blend`, which honours the clip), instead of `gfx_str_clipped`
- the input line: `gfx_str_ex(..., TERM_FONT)`, with cursor x from `gfx_str_width_n(..., TERM_FONT)`

If the first plan's Task 17 hasn't landed yet, apply the same substitutions to the current draw code: every `FONT_BODY` or `gfx_str`/`gfx_str_clipped` in the Terminal becomes `TERM_FONT` / `gfx_str_ex` under the override.

- [ ] **Step 5: Prompt segment colours (V5)**

Replace the single-colour prompt decision with a segment draw, used when a visual line starts a logical line and begins with `pfx` (`<user>@careos:`):

```c
static i32 term_draw_prompt_line(i32 x, i32 y, const char *line, u32 user_len,
                                 const term_theme_t *th) {
    char seg[256];
    /* user */
    kmemcpy(seg, line, user_len); seg[user_len] = '\0';
    gfx_str_ex(x, y, seg, g_theme->success, COL_TRANSPARENT, TERM_FONT);
    x += gfx_str_width_n(line, user_len, TERM_FONT);
    /* @careos */
    gfx_str_ex(x, y, "@careos", g_theme->info, COL_TRANSPARENT, TERM_FONT);
    x += gfx_str_width_n("@careos", 7, TERM_FONT);
    /* :path$ and the typed command */
    gfx_str_ex(x, y, line + user_len + 7, th->text, COL_TRANSPARENT, TERM_FONT);
    return x;
}
```

(`user_len = kstrlen(user_current_name())`. `pfx_len` from Task 17 is `user_len + 8` including the `:`.) Also change the prompt text in `term_prompt` from `@careos:` + path + `$ ` to the mockup form `@careos:~$ ` when the cwd is the user's home. Keep full paths elsewhere.

- [ ] **Step 6: Terminal theme to the mockup**

In `g_term_themes[0]` ("CareOS Dark"), set `bg = rgb(0x0b,0x11,0x1f)`, `input_bg = rgb(0x0d,0x14,0x24)`, `border = rgb(0x1f,0x2a,0x44)`, `prompt = rgb(0x38,0xbd,0xf8)`, `cursor = rgb(0xe5,0xe7,0xeb)`. Set the default opacity `g_term_opacity = 255`: the mockup Terminal is opaque, and translucency is out of the visual language.

- [ ] **Step 7: Screenshot check**

Build (`make QA_AUTOLOGIN=1`), choose IBM Plex Sans in Settings, open Terminal, run `help`, then open Files, Settings and Browser. Screendump each one:
- sidebar and menu labels are sans with correct spacing
- the Terminal is mono and larger, with `user` green and `@careos` cyan
- no clipped label overlaps its neighbour

Compare the Terminal against `…154614.png`.

- [ ] **Step 8: Commit**

```bash
make
git add gui/font.c gui/font.h gui/gfx.c kernel/settings.c apps/app_terminal.c
git commit -m "feat(ui): sans UI font, mono 16px Terminal via font override, coloured prompt; fix proportional clipping"
```

---

### Task 4: Window capture + scaled/sentinel blit

**Files:**
- Modify: `gui/blit.c`, `gui/blit.h` (pure scaled copy), `tests/host/test_blit.c`
- Modify: `gui/gfx.c` (`gfx_blit_scaled`), `gui/gui.h`
- Modify: `gui/wm.c` (`wm_capture`), `gui/gui.h` (`window_t` fields)

**Interfaces:**
- Produces (`blit.h`): `#define BLIT_KEY 0xFFFFFFFFu` (transparent sentinel; real pixels are `0x00RRGGBB`), and `void blit_scaled(u32 *dst, u32 dst_stride, i32 tw, i32 th, i32 cx, i32 cy, i32 cw, i32 ch, const u32 *src, i32 sw, i32 sh, i32 dx, i32 dy, i32 dw, i32 dh, u8 alpha);` — nearest-neighbour Q16 stepping, clipped to the target and clip rect, skips `BLIT_KEY`, alpha-blends when `alpha < 255`.
- Produces (`gui.h`): `void gfx_blit_scaled(const u32 *src, i32 sw, i32 sh, i32 dx, i32 dy, i32 dw, i32 dh, u8 alpha);`, and `window_t` fields `u32 *snap_px; i32 snap_w, snap_h; bool needs_capture;`.
- Produces (`wm.c`, static): `static bool wm_capture(window_t *w, rect_t at);` — renders the window (without shadow) at `at` into `w->snap_px`, masks rounded corners to `BLIT_KEY`, and restores the backbuffer underneath.

- [ ] **Step 1: Failing tests (append to `tests/host/test_blit.c`)**

```c
static void test_scaled_identity_and_half(void){
    u32 src[4] = {1,2,3,4};                 /* 2x2 */
    u32 dst[16] = {0};                      /* 4x4 */
    blit_scaled(dst, 4, 4,4, 0,0,4,4, src, 2,2, 0,0,4,4, 255);   /* 2x upscale */
    assert(dst[0]==1 && dst[1]==1 && dst[2]==2 && dst[15]==4);
    u32 d2[1] = {0};
    blit_scaled(d2, 1, 1,1, 0,0,1,1, src, 2,2, 0,0,1,1, 255);    /* downscale */
    assert(d2[0]==1);
}
static void test_scaled_clip(void){
    u32 src[4] = {7,7,7,7}; u32 dst[4] = {0};                   /* 2x2 target */
    blit_scaled(dst, 2, 2,2, 0,0,2,2, src, 2,2, -1,-1,4,4, 255); /* mostly off-screen */
    assert(dst[0]==7 && dst[3]==7);                              /* no OOB: ASan checks */
    u32 d3[4] = {0};
    blit_scaled(d3, 2, 2,2, 1,0,1,2, src, 2,2, 0,0,2,2, 255);    /* clip to column 1 */
    assert(d3[0]==0 && d3[1]==7);
}
static void test_scaled_skips_sentinel(void){
    u32 src[2] = {BLIT_KEY, 0x00FF0000}; u32 dst[2] = {5,5};
    blit_scaled(dst, 2, 2,1, 0,0,2,1, src, 2,1, 0,0,2,1, 255);
    assert(dst[0]==5 && dst[1]==0x00FF0000);
}
static void test_scaled_alpha(void){
    u32 src[1] = {0x00FFFFFF}; u32 dst[1] = {0x00000000};
    blit_scaled(dst, 1, 1,1, 0,0,1,1, src, 1,1, 0,0,1,1, 128);
    u32 r = (dst[0] >> 16) & 0xFF; assert(r >= 126 && r <= 129);
}
```

Call all four from `main`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → FAIL (undefined `blit_scaled`).

- [ ] **Step 3: Implement `blit_scaled`**

```c
void blit_scaled(u32 *dst, u32 stride, i32 tw, i32 th, i32 cx, i32 cy, i32 cw, i32 ch,
                 const u32 *src, i32 sw, i32 sh, i32 dx, i32 dy, i32 dw, i32 dh, u8 alpha) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    blit_box_t b;
    if (!blit_clip(dx, dy, dw, dh, cx, cy, cw, ch, tw, th, &b)) return;
    i64 stx = ((i64)sw << 16) / dw, sty = ((i64)sh << 16) / dh;
    u32 a = alpha, ia = 256 - a;
    for (i32 y = b.y0; y < b.y1; y++) {
        i32 sy = (i32)(((i64)(y - dy) * sty) >> 16); if (sy >= sh) sy = sh - 1;
        const u32 *srow = src + (u32)sy * (u32)sw;
        u32 *drow = dst + (u32)y * stride;
        i64 fx = (i64)(b.x0 - dx) * stx;
        for (i32 x = b.x0; x < b.x1; x++, fx += stx) {
            i32 sx = (i32)(fx >> 16); if (sx >= sw) sx = sw - 1;
            u32 p = srow[sx];
            if (p == BLIT_KEY) continue;
            if (alpha == 255) { drow[x] = p; continue; }
            u32 q = drow[x];
            u32 rr = (((q >> 16) & 0xFF) * ia + ((p >> 16) & 0xFF) * a) >> 8;
            u32 gg = (((q >> 8) & 0xFF) * ia + ((p >> 8) & 0xFF) * a) >> 8;
            u32 bb = ((q & 0xFF) * ia + (p & 0xFF) * a) >> 8;
            drow[x] = (rr << 16) | (gg << 8) | bb;
        }
    }
}
```

`gfx_blit_scaled` in `gfx.c` calls it with `g_target->pixels`, `g_target->pitch/4`, the target size, and the active clip (or the full target when `!clip_active`), then `gfx_dirty(dx, dy, dw, dh)`.

- [ ] **Step 4: Run to verify pass**

`make host-test` → `blit OK`.

- [ ] **Step 5: `wm_capture`**

Add the `window_t` fields. In `gui/wm.c` split `draw_window` into `draw_window_shadow(w)` (the shadow calls) and `draw_window_body(w)` (everything else), with `draw_window` calling both. Then:

```c
/* Render w (no shadow) at `at` into w->snap_px. Must be called while
 * compositing in z-order (inside wm_draw_all, at w's turn), so what lies
 * underneath is already in the backbuffer and can be restored exactly. */
static bool wm_capture(window_t *w, rect_t at) {
    size_t n = (size_t)at.w * (size_t)at.h;
    if (!n) return false;
    u32 *under = (u32 *)kmalloc(n * 4u);
    if (!under) return false;
    if (w->snap_px && (w->snap_w != at.w || w->snap_h != at.h)) { kfree(w->snap_px); w->snap_px = NULL; }
    if (!w->snap_px) w->snap_px = (u32 *)kmalloc(n * 4u);
    if (!w->snap_px) { kfree(under); return false; }
    gfx_clear_clip();
    gfx_snapshot_rect(at.x, at.y, at.w, at.h, under);
    rect_t r0 = w->rect; u8 op = w->opacity; u8 ak = w->anim_kind; bool an = w->animating;
    w->rect = at; w->opacity = 255; w->anim_kind = WM_ANIM_NONE; w->animating = false;
    draw_window_body(w);
    gfx_snapshot_rect(at.x, at.y, at.w, at.h, w->snap_px);
    w->rect = r0; w->opacity = op; w->anim_kind = ak; w->animating = an;
    gfx_blit_argb(at.x, at.y, under, at.w, at.h, at.x, at.y, at.w, at.h);
    kfree(under);
    /* Rounded corners: pixels outside the radius are backdrop, not window. */
    i32 r = CDL_R_WINDOW;
    for (i32 row = 0; row < r && row < at.h; row++) {
        i32 dy = r - 1 - row;
        i32 inset = r - (i32)gfx_isqrt((u32)(r * r - dy * dy));
        for (i32 k = 0; k < inset && k < at.w; k++) {
            w->snap_px[(u32)row * at.w + k] = BLIT_KEY;
            w->snap_px[(u32)row * at.w + (at.w - 1 - k)] = BLIT_KEY;
            w->snap_px[(u32)(at.h - 1 - row) * at.w + k] = BLIT_KEY;
            w->snap_px[(u32)(at.h - 1 - row) * at.w + (at.w - 1 - k)] = BLIT_KEY;
        }
    }
    w->snap_w = at.w; w->snap_h = at.h;
    return true;
}
```

Off-screen parts of `at` come back as 0 from `gfx_snapshot_rect`. Set those to `BLIT_KEY` too: after the second snapshot, for rows/columns outside `0..SCREEN_W/H` write `BLIT_KEY`. Free `snap_px` in `wm_finish_close` and whenever an animation settles (Tasks 5–6).

- [ ] **Step 6: Commit** (no behaviour change yet)

```bash
make
git add gui/blit.c gui/blit.h tests/host/test_blit.c gui/gfx.c gui/gui.h gui/wm.c
git commit -m "feat(gfx): scaled/sentinel blit + in-z-order window capture"
```

---

### Task 5: Spring window open/close; spring snap/maximize geometry

**Files:**
- Modify: `gui/wm.c` (`wm_open`, `wm_close`, `wm_animate_all`, `draw_window`), `gui/gui.h` (fields, constants)

**Interfaces:**
- Consumes: `spring_*`, `SPRING_WINDOW`, `SPRING_SNAP` (Task 1), `wm_capture`, `gfx_blit_scaled` (Task 4).
- Produces: `window_t` fields `spring_t anim_scale; spring_t geo[4]; u32 anim_last_ms;` and constants `WM_OPEN_FADE_MS 140`, `WM_CLOSE_MS 160` in `gui/motion.h`.

- [ ] **Step 1: Open = scale spring 0.85 → 1.0 + short fade**

In `wm_open` (where it sets `anim_kind = WM_ANIM_OPEN`), add:

```c
        spring_set(&win->anim_scale, TOQ(1) * 85 / 100, TOQ(1));
        win->needs_capture = true;
        win->anim_last_ms  = timer_ms();
```

- [ ] **Step 2: Close = quick scale-down + fade, no bounce**

In `wm_close`, where it starts `WM_ANIM_CLOSE`: `spring_set(&w->anim_scale, TOQ(1), TOQ(1) * 92 / 100); w->needs_capture = true; w->anim_last_ms = timer_ms();`.

- [ ] **Step 3: Drive OPEN/CLOSE from springs in `wm_animate_all`**

At the start of the `anim_kind != WM_ANIM_NONE` branch, handle OPEN and CLOSE before the existing lerp code (MINIMIZE/RESTORE move to Task 6):

```c
            u32 dt = now - w->anim_last_ms; w->anim_last_ms = now;
            u32 age = now - w->anim_start_tick;
            if (w->anim_kind == WM_ANIM_OPEN) {
                spring_step(&w->anim_scale, SPRING_WINDOW, dt);
                w->opacity = age >= WM_OPEN_FADE_MS ? 255 : (u8)(age * 255 / WM_OPEN_FADE_MS);
                w->rect = w->target_rect;                       /* layout rect is final */
                if (age >= WM_OPEN_FADE_MS && spring_rest(&w->anim_scale, TOQ(1) / 500, TOQ(1) / 50)) {
                    w->anim_kind = WM_ANIM_NONE; w->animating = false; w->opacity = 255;
                    if (w->snap_px) { kfree(w->snap_px); w->snap_px = NULL; }
                } else any = true;
                continue;
            }
            if (w->anim_kind == WM_ANIM_CLOSE) {
                spring_step(&w->anim_scale, SPRING_SNAP, dt);
                w->opacity = age >= WM_CLOSE_MS ? 0 : (u8)(255 - age * 255 / WM_CLOSE_MS);
                if (age >= WM_CLOSE_MS) {
                    if (w->snap_px) { kfree(w->snap_px); w->snap_px = NULL; }
                    wm_finish_close(w);
                    continue;
                }
                any = true; continue;
            }
```

- [ ] **Step 4: Draw scaled snapshots during OPEN/CLOSE**

At the top of `draw_window` (before today's `transition` logic):

```c
    if ((w->anim_kind == WM_ANIM_OPEN || w->anim_kind == WM_ANIM_CLOSE)) {
        rect_t base = (w->anim_kind == WM_ANIM_OPEN) ? w->target_rect : w->rect;
        if (w->needs_capture) { w->needs_capture = false; wm_capture(w, base); }
        if (w->snap_px) {
            i64 s = w->anim_scale.x;                                   /* Q16 scale */
            i32 dw = (i32)((i64)base.w * s >> 16), dh = (i32)((i64)base.h * s >> 16);
            i32 dx = base.x + (base.w - dw) / 2, dy = base.y + (base.h - dh) / 2;
            if (w->opacity > 64)
                gfx_shadow_soft_ex(dx, dy, dw, dh, CDL_R_WINDOW,
                                   CDL_SHADOW_BLUR, (u8)(CDL_SHADOW_ALPHA * w->opacity / 255), CDL_SHADOW_DY);
            gfx_blit_scaled(w->snap_px, w->snap_w, w->snap_h, dx, dy, dw, dh, w->opacity);
            return;
        }
    }
```

(Full, not hollow, shadow here: the body is fading. If capture failed from low memory, `snap_px` is NULL and the window just draws normally.)

- [ ] **Step 5: Spring the snap/maximize geometry**

Replace the `dx / 4` lerp block at the bottom of `wm_animate_all`, which is frame-rate dependent (it moves 2.4× farther per second at 144 fps than at 60). The four springs live in `w->geo[0..3]` = x, y, w, h. Wherever `target_rect` is set for snap/maximize/restore-size (`wm_snap_focused`, maximize toggle), also call `spring_set(&w->geo[i], TOQ(current), TOQ(target))` for each component (retarget with `w->geo[i].target = TOQ(t)` if one is already running, keeping the velocity) and set `w->anim_last_ms = timer_ms()`. Then:

```c
        u32 dt = now - w->anim_last_ms; w->anim_last_ms = now;
        i32 *comp[4] = { &w->rect.x, &w->rect.y, &w->rect.w, &w->rect.h };
        bool moving = false;
        for (int k = 0; k < 4; k++) {
            spring_step(&w->geo[k], SPRING_SNAP, dt);
            if (!spring_rest(&w->geo[k], TOQ(1) / 2, TOQ(20))) moving = true;
            *comp[k] = PX(w->geo[k].x);
        }
        if (moving) any = true; else { w->rect = w->target_rect; w->animating = false; }
```

- [ ] **Step 6: Build and visual check**

`make`, then in VirtualBox: open several apps. Each pops from 85 % with a small overshoot and settles in about half a second. Close: a quick shrink and fade. Snap (Ctrl+Alt+H/L/M) glides without jitter. With the HUD on, frames during the open stay under 33 ms.

- [ ] **Step 7: Interruption QA (Review Focus 1)**

With `free` noted in the Terminal:
- close a window while its open animation runs
- open and close Calc 20 times quickly
- snap a window and immediately maximize it

Expected: no stuck window, and `free` returns to the same used value (snapshot buffers freed).

- [ ] **Step 8: Commit**

```bash
git add gui/wm.c gui/gui.h gui/motion.h
git commit -m "feat(wm): spring open/close from window snapshots; spring snap/maximize geometry"
```

---

### Task 6: Genie minimize/restore into the app's dock icon

**Files:**
- Create: `gui/geom.h`, `gui/genie.c`, `gui/genie.h` (pure geometry), `tests/host/test_genie.c`
- Modify: `gui/gfx.c` (`gfx_genie_draw`), `gui/wm.c` (minimize/restore), `gui/taskbar.c` (`taskbar_app_slot_rect`), `gui/gui.h`, `gui/motion.h` (`WM_GENIE_MS 520`, `WM_UNGENIE_MS 460`), `Makefile`

**Interfaces:**
- Produces (`gui/geom.h`, new, pure; includes `pure.h`): `typedef struct { i32 x, y, w, h; } grect_t;`, shared by Genie (this task) and the widget grid (Task 10).
- Produces (`genie.h`, includes `geom.h` and `motion.h`): `typedef struct { i32 y, l, r; } genie_row_t;`, and `genie_row_t genie_map_row(grect_t src, grect_t dst, i32 row, q16 p);` — where source row `row` lands at progress `p` (0 = window, ONE = inside the dock slot).
- Produces (`gui.h`): `void gfx_genie_draw(const u32 *snap, grect_t src, grect_t dst, q16 p, genie_row_t *scratch);` and `bool taskbar_app_slot_rect(app_id_t app, rect_t *out);`. New `window_t` field: `genie_row_t *genie_rows;`.

- [ ] **Step 1: Failing tests**

`tests/host/test_genie.c`:

```c
#include "pure.h"
#include "motion.h"
#include "genie.h"
#include <assert.h>
static const grect_t SRC = {400, 100, 800, 500}, DST = {940, 1010, 48, 48};
int main(void){
    genie_row_t a = genie_map_row(SRC, DST, 0, 0), b = genie_map_row(SRC, DST, 499, 0);
    assert(a.y == 100 && a.l == 400 && a.r == 1200 && b.y == 599);          /* p=0: identity */
    for (i32 row = 0; row < 500; row += 50) {                                /* p=1: in slot */
        genie_row_t e = genie_map_row(SRC, DST, row, Q16_ONE);
        assert(e.l >= DST.x && e.r <= DST.x + DST.w && e.y >= DST.y && e.y <= DST.y + DST.h);
    }
    genie_row_t top = genie_map_row(SRC, DST, 0, Q16_ONE/2), bot = genie_map_row(SRC, DST, 499, Q16_ONE/2);
    assert((bot.r - bot.l) < (top.r - top.l));                               /* bottom leads */
    for (q16 p = 0; p <= Q16_ONE; p += Q16_ONE/16) {                         /* rows stay ordered */
        i32 prev = -100000;
        for (i32 row = 0; row < 500; row++) { genie_row_t r = genie_map_row(SRC, DST, row, p); assert(r.y >= prev); assert(r.l <= r.r); prev = r.y; }
    }
    puts("genie OK"); return 0;
}
```

Makefile: `HT_SRC_genie := gui/genie.c gui/motion.c`; append `genie`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → FAIL.

- [ ] **Step 3: Implement the geometry**

```c
/* gui/genie.c -- macOS Genie geometry (pure). Each source row gets its own
 * eased progress; bottom rows start at once and finish at 62.5 %, the top row
 * starts at 37.5 % and finishes at 100 %, which bends the window into a
 * funnel whose neck travels toward the dock slot. */
#include "genie.h"

static i32 lerp_i(i32 a, i32 b, q16 t) { return a + (i32)(((i64)(b - a) * t) >> 16); }

genie_row_t genie_map_row(grect_t s, grect_t d, i32 row, q16 p) {
    q16 v = s.h > 1 ? (q16)((i64)row * Q16_ONE / (s.h - 1)) : Q16_ONE;
    i64 raw = (i64)p * 8 / 5 - (i64)(Q16_ONE - v) * 3 / 5;
    if (raw < 0) raw = 0;
    if (raw > Q16_ONE) raw = Q16_ONE;
    q16 pr = ease_in_out_quint((q16)raw);
    genie_row_t o;
    o.l = lerp_i(s.x, d.x, pr);
    o.r = lerp_i(s.x + s.w, d.x + d.w, pr);
    i32 dy_row = d.y + (s.h > 0 ? (i32)((i64)row * d.h / s.h) : 0);
    o.y = lerp_i(s.y + row, dy_row, pr);
    return o;
}
```

`gui/geom.h` holds `grect_t` (include `"pure.h"`). `gui/genie.h` includes `"geom.h"` and `"motion.h"` and declares `genie_row_t` and `genie_map_row`. The "rows stay ordered" test holds while the dock is below the window, which is the normal case. If the window overlaps the dock (a window dragged low), the renderer tolerates non-monotonic rows (Step 4), and the test deliberately uses the normal case.

- [ ] **Step 4: Renderer**

In `gui/gfx.c`:

```c
/* Scanline warp: map every source row, then fill each output row with the
 * nearest mapped source row, resampled horizontally. Rows that stretch apart
 * repeat (no gaps); rows that compress overwrite (later wins). */
void gfx_genie_draw(const u32 *snap, grect_t src, grect_t dst, q16 p, genie_row_t *rows) {
    if (!snap || !rows || src.w <= 0 || src.h <= 0 || !g_target) return;
    for (i32 r = 0; r < src.h; r++) rows[r] = genie_map_row(src, dst, r, p);
    i32 tw = (i32)g_target->w, th = (i32)g_target->h, st = (i32)(g_target->pitch / 4);
    i32 miny = 1 << 30, maxy = -(1 << 30), minx = 1 << 30, maxx = -(1 << 30);
    for (i32 r = 0; r < src.h; r++) {
        i32 y0 = rows[r].y, y1 = (r + 1 < src.h) ? rows[r + 1].y : y0 + 1;
        if (y1 <= y0) y1 = y0 + 1;
        i32 len = rows[r].r - rows[r].l;
        if (len <= 0) continue;
        const u32 *srow = snap + (u32)r * (u32)src.w;
        i64 step = ((i64)src.w << 16) / len;
        for (i32 y = y0; y < y1; y++) {
            if (y < 0 || y >= th) continue;
            u32 *drow = g_target->pixels + (u32)y * (u32)st;
            i32 x0 = rows[r].l < 0 ? 0 : rows[r].l, x1 = rows[r].r > tw ? tw : rows[r].r;
            i64 fx = (i64)(x0 - rows[r].l) * step;
            for (i32 x = x0; x < x1; x++, fx += step) {
                i32 sx = (i32)(fx >> 16); if (sx >= src.w) sx = src.w - 1;
                u32 px = srow[sx];
                if (px != BLIT_KEY) drow[x] = px;
            }
        }
        if (y0 < miny) miny = y0;
        if (y1 > maxy) maxy = y1;
        if (rows[r].l < minx) minx = rows[r].l;
        if (rows[r].r > maxx) maxx = rows[r].r;
    }
    if (maxy > miny) gfx_dirty(minx, miny, maxx - minx, maxy - miny);
}
```

Include `"genie.h"` and `"blit.h"`. Declare it in `gui/gui.h`. Add `gui/genie.c` to `C_SRC`.

- [ ] **Step 5: Dock slot target**

In `gui/taskbar.c`:

```c
/* The dock slot an app's window minimises into (pinned or running). */
bool taskbar_app_slot_rect(app_id_t app, rect_t *out) {
    dock_layout_t L; dock_build_layout(&L);
    for (i32 i = 0; i < L.slot_count; i++)
        if (L.slots[i].app == app) { *out = L.slots[i].rect; return true; }
    return false;
}
```

(Use the real field names of `dock_slot_t`/`dock_layout_t`, per `gui/taskbar.c:89-105`.)

- [ ] **Step 6: Minimize/restore use Genie**

In `gui/wm.c`:
- Where minimize starts (`anim_kind = WM_ANIM_MINIMIZE`), set `w->needs_capture = true`, allocate `w->genie_rows = kmalloc(sizeof(genie_row_t) * w->rect.h)` if NULL, and set `anim_start_tick`.
- In `wm_start_restore`, do the same (its capture rect is the stored home rect; the window isn't on screen, so draw it into place as in `wm_capture`).
- In `wm_animate_all`, for MINIMIZE/RESTORE: `age = now - anim_start_tick`, and done when `age >= WM_GENIE_MS` (minimize) or `WM_UNGENIE_MS` (restore). On done, free `snap_px` and `genie_rows`; minimize sets `w->minimized = true`; restore sets `w->rect = w->target_rect; w->opacity = 255`. `any = true` while running. Remove the old rect lerp for these kinds.
- In `draw_window`, for MINIMIZE/RESTORE:

  ```c
      rect_t home = (w->anim_kind == WM_ANIM_MINIMIZE) ? w->rect : w->target_rect;
      if (w->needs_capture) { w->needs_capture = false; wm_capture(w, home); }
      rect_t slot; if (!taskbar_app_slot_rect(w->app, &slot)) slot = wm_dock_rect();
      u32 dur = (w->anim_kind == WM_ANIM_MINIMIZE) ? WM_GENIE_MS : WM_UNGENIE_MS;
      u32 age = timer_ms() - w->anim_start_tick; if (age > dur) age = dur;
      q16 p = (q16)((i64)age * Q16_ONE / dur);
      if (w->anim_kind == WM_ANIM_RESTORE) p = Q16_ONE - p;
      if (w->snap_px && w->genie_rows) {
          grect_t s = { home.x, home.y, w->snap_w, w->snap_h }, d = { slot.x, slot.y, slot.w, slot.h };
          gfx_genie_draw(w->snap_px, s, d, p, w->genie_rows);
      }
      return;
  ```

(No shadow during Genie: macOS drops it too, and a warped shadow would cost as much as the window.)

- [ ] **Step 7: Build and visual check against `…155119.png`**

Minimize the Terminal. It funnels into its own dock icon: the bottom narrows first, and the top follows along a curve. Restore it from the dock: it's the exact reverse. Do the same for Files and the Browser. Watch the HUD: frames during the Genie stay under 33 ms. Screendump mid-animation (Super → type terminal → minimize via the yellow dot, `screendump` ~250 ms later) and compare its shape with the mockup.

- [ ] **Step 8: Interruption QA (Review Focus 1)**

- Click the dock icon to restore while a minimize is still animating.
- Close a window from the dock menu while it's minimizing (if possible).
- Minimize and restore 20 times.

Expected: no stuck window, and `free` returns to the same used value.

- [ ] **Step 9: Commit**

```bash
make
git add gui/genie.c gui/genie.h tests/host/test_genie.c gui/gfx.c gui/wm.c gui/taskbar.c gui/gui.h gui/motion.h Makefile
git commit -m "feat(wm): Genie minimize/restore into the app's dock icon (scanline warp, quint easing)"
```

---

### Task 7: Dock: cosine magnification with spring sizes, spread, Trash

**Files:**
- Modify: `gui/taskbar.c` (constants, layout, draw, click), `gui/gui.h` (`taskbar_animate`), `gui/gui.c` (tick)

**Interfaces:**
- Consumes: `cos_falloff`, `spring_*` (Task 1).
- Produces:
  - `i32 dock_mag_size(i32 dist_px, i32 base, i32 max, i32 radius_px);` — `base + (max-base)·cos_falloff(dist, radius)`
  - `bool taskbar_animate(u32 now_ms);` — true while any icon size spring is moving
  - a Trash slot

- [ ] **Step 1: Constants**

Replace `DOCK_ICON_BASE 32 / DOCK_MAG_EXTRA 16 / DOCK_MAG_RANGE` with:

```c
#define DOCK_ICON_BASE   40                   /* resting icon size             */
#define DOCK_ICON_MAX    72                   /* spec example: 128 (set here)  */
#define DOCK_MAG_RADIUS  (DOCK_ICON_W * 7 / 2)/* ~3.5 icons each side          */
```

Keep `DOCK_ICON_W 48` as the resting slot pitch.

- [ ] **Step 2: Size springs + magnification function**

```c
static spring_t s_mag[APP_DOOM + 2];     /* per app id; last index = launcher/folder/trash share */
static u32 s_mag_last;

i32 dock_mag_size(i32 dist, i32 base, i32 max, i32 radius) {
    return base + (i32)(((i64)(max - base) * cos_falloff(dist, radius)) >> 16);
}

/* Retarget every visible slot from the pointer and step the springs.
 * Called once per loop from gui.c; drawing just reads PX(s_mag[..].x). */
bool taskbar_animate(u32 now) {
    u32 dt = now - s_mag_last; s_mag_last = now;
    dock_layout_t L; dock_build_layout(&L);
    bool over = rect_contains(L.dock_rect, g_dock_mouse_x, g_dock_mouse_y + 24); /* small hover margin */
    bool moving = false;
    for (i32 i = 0; i < L.slot_count; i++) {
        spring_t *s = &s_mag[L.slots[i].app];
        if (!s->target) spring_set(s, TOQ(DOCK_ICON_BASE), TOQ(DOCK_ICON_BASE));
        i32 cx = L.slots[i].rect.x + L.slots[i].rect.w / 2;
        i32 want = over ? dock_mag_size(g_dock_mouse_x - cx, DOCK_ICON_BASE, DOCK_ICON_MAX, DOCK_MAG_RADIUS)
                        : DOCK_ICON_BASE;
        s->target = TOQ(want);
        spring_step(s, SPRING_SNAP, dt);
        if (!spring_rest(s, TOQ(1) / 4, TOQ(10))) moving = true;
    }
    return moving;
}
```

In `gui/gui.c` next to the other ticks: `if (taskbar_animate(now)) activity = true;`.

- [ ] **Step 3: Draw from spring sizes; spread neighbours**

In `dock_build_layout`, compute each slot's width as `max(DOCK_ICON_W, PX(s_mag[app].x) + 8)` instead of `DOCK_ICON_W`, so the pill widens and neighbours spread. The dock stays centred because `dock_w` is summed from the widths. Keep the magnification centre computed from the **resting** layout: build once with resting widths for `cx` in `taskbar_animate`. Otherwise the target moves under the cursor and oscillates. Add a `bool resting` parameter to `dock_build_layout`, where `true` = resting widths.

In `taskbar_draw`, replace the two linear-falloff blocks (≈306–315 and ≈366–373) with `i32 size = PX(s_mag[app].x);`, keeping the existing `base_bottom` anchoring so icons grow upward out of the pill.

- [ ] **Step 4: Trash slot (V6)**

After the folder slot, add a separator (`gfx_rect(x, dock_y + DOCK_PAD_H, DOCK_SEP_W, dock_h - 2*DOCK_PAD_H, COL_BORDER)`) and a Trash slot drawn with the existing icon renderer's trash glyph. If the icon archive has no trash icon, draw a simple glyph: a rounded rect body plus a lid line in `COL_DIM`. Clicking it opens Files at `<home>/.trash`, creating the directory if missing:

```c
    char home[64], p[96];
    app_home_path(home);
    kstrcpy(p, home); kstrcat(p, "/.trash");
    struct fs_node *t = vfs_resolve_path(p);
    if (!t) { struct fs_node *hd = vfs_resolve_path(home); if (hd) t = vfs_mkdir(hd, ".trash"); }
    i32 ww, wh; app_default_size(APP_FILES, (i32)SCREEN_W, (i32)SCREEN_H, &ww, &wh);
    window_t *fw = wm_open(APP_FILES, "Trash", ((i32)SCREEN_W-ww)/2, ((i32)SCREEN_H-wh)/2, ww, wh);
    if (fw && t) fw->fm_dir = t;
```

(The `vfs_mkdir(parent, name)` signature matches `apps/app_terminal.c:306`.)

- [ ] **Step 5: Visual check**

Sweep the pointer along the dock. Icons swell smoothly over about 3 neighbours on each side, neighbours spread, and everything eases back when the pointer leaves. There's no jitter when the pointer is still. Compare against the dock in `…154614.png` / `…155119.png`. HUD: still under 33 ms.

- [ ] **Step 6: Commit**

```bash
make
git add gui/taskbar.c gui/gui.h gui/gui.c
git commit -m "feat(dock): cosine magnification with spring-eased sizes, neighbour spread, Trash slot"
```

---

### Task 8: Momentum scrolling with rubber-banding (Browser, Terminal)

**Files:**
- Modify: `apps/app_browser.c` (scroll → `scroller_t`), `apps/app_terminal.c` (pixel-smooth scroll), `gui/gui.h` (fields), `gui/wm.c` (wheel dispatch), `gui/gui.c` (tick)

**Interfaces:**
- Consumes: `scroller_*` (Task 1).
- Produces:
  - `window_t` fields `scroller_t scr; u32 scr_last_ms;`
  - `bool app_scroll_tick(window_t *w, u32 now_ms);` — steps the window's scroller; true while moving
  - Browser: `browser_scroll = scroller_view(&w->scr)`
  - Terminal: first line = `view / lh`, pixel offset = `view % lh`

- [ ] **Step 1: Browser**

- In `app_browser_scroll(w, delta)`: `scroller_wheel(&w->scr, delta);` instead of adding pixels.
- In `app_browser_draw`, before rendering: `w->browser_scroll = scroller_view(&w->scr);`.
- After rendering, when `total_h` is known: `scroller_set_bounds(&w->scr, 0, total_h > cont_h ? total_h - cont_h : 0, cont_h);`.
- Keyboard scrolling (arrows, PgUp/PgDn, Home/End) uses `scroller_wheel` for arrows and `scroller_jump` for Home/End.
- Every `browser_scroll = 0` reset (navigation, tab switch) also calls `scroller_jump(&w->scr, 0)`.

When `scroller_view` is negative (rubber band at the top), the render simply starts lower: `ctx.cy = cont_y + 12 - w->browser_scroll` already handles negative offsets.

- [ ] **Step 2: Terminal**

Scroll units become pixels:
- `scroller_set_bounds(&w->scr, 0, max_scroll_lines * m.lh, m.text_h)` each draw
- follow mode = `scroller_jump(&w->scr, bound_max)`
- `app_terminal_scroll(w, delta)` → `scroller_wheel(&w->scr, delta); w->term_follow = false;`
- follow resumes when `scroller_view == max` and the scroller is idle
- PgUp/PgDn → `scroller_jump(&w->scr, view ∓ (vis-1)*lh)`

In the draw:

```c
    i32 view = scroller_view(&w->scr);
    i32 first = view >= 0 ? view / m.lh : 0, yoff = view >= 0 ? view % m.lh : view;  /* view<0: rubber at top */
    i32 y = cr.y + 6 - yoff;
    /* draw lines first .. first+vis (one extra line for the partial row) */
```

Draw `vis + 1` lines inside the existing clip. `w->scroll = first` stays for any code reading it.

- [ ] **Step 3: Tick**

In `gui/gui.c`, loop over the windows each iteration: for `APP_BROWSER` and `APP_TERMINAL`, `if (app_scroll_tick(w, now)) activity = true;` with

```c
bool app_scroll_tick(window_t *w, u32 now) {
    u32 dt = now - w->scr_last_ms; w->scr_last_ms = now;
    return scroller_step(&w->scr, dt);
}
```

(in `gui/wm.c`, declared in `gui.h`). Initialize `w->scr` with `scroller_init(&w->scr, 0, 0, 1)` in `wm_open`.

- [ ] **Step 4: Visual check**

- Browser: a long Wikipedia page. One wheel notch glides and decelerates. Flicking several notches coasts. At the top or bottom, extra notches stretch past the edge with resistance and spring back without bouncing.
- Terminal: 300 lines of output. Scrolling is pixel-smooth, and follow mode still pins new output.
- Short page (content < viewport): it never drifts.

- [ ] **Step 5: Commit**

```bash
make
git add apps/app_browser.c apps/app_terminal.c gui/gui.h gui/wm.c gui/gui.c
git commit -m "feat(scroll): momentum + rubber-band scrolling for Browser and Terminal"
```

---

### Task 9: Notification stack with spring physics + mockup cards

**Files:**
- Create: `gui/notif_stack.c`, `gui/notif_stack.h` (pure), `tests/host/test_notif_stack.c`
- Modify: `gui/gfx.c:961-1011` (`notify_push`, `notify_tick`, `notify_draw`, `notify_handle_mouse`), `gui/gui.h` (`MAX_NOTIFICATIONS 4 → 8`), `gui/gui.c` (tick), `Makefile`

**Interfaces:**
- Produces (`notif_stack.h`):

```c
#include "motion.h"
#define NSTACK_MAX 8
typedef enum { NS_FREE = 0, NS_ENTER, NS_IDLE, NS_LEAVE } ns_state_t;
typedef struct { ns_state_t st; spring_t x, y; i32 ttl_ms; bool hover; u32 seq; } ns_item_t;
typedef struct { ns_item_t it[NSTACK_MAX]; u32 seq; i32 screen_w, top, card_w, card_h, gap; } nstack_t;
void nstack_init(nstack_t *s, i32 screen_w, i32 top, i32 card_w, i32 card_h, i32 gap);
int  nstack_spawn(nstack_t *s, i32 ttl_ms);   /* slot; evicts the oldest (it slides out) when full */
void nstack_dismiss(nstack_t *s, int slot);
bool nstack_step(nstack_t *s, u32 dt_ms);     /* true while anything is alive or moving */
i32  nstack_x(const nstack_t *s, int slot);
i32  nstack_y(const nstack_t *s, int slot);
```

- [ ] **Step 1: Failing tests**

`tests/host/test_notif_stack.c`:

```c
#include "pure.h"
#include "notif_stack.h"
#include <assert.h>
static nstack_t S;
static void settle(u32 ms){ for (u32 t = 0; t < ms; t += 16) nstack_step(&S, 16); }
int main(void){
    nstack_init(&S, 1920, 46, 340, 72, 10);
    int a = nstack_spawn(&S, 5000); settle(50);
    int b = nstack_spawn(&S, 5000);
    int c = nstack_spawn(&S, 5000); settle(1200);
    assert(nstack_y(&S, c) < nstack_y(&S, b) && nstack_y(&S, b) < nstack_y(&S, a)); /* newest on top */
    assert(nstack_y(&S, c) == 46 && nstack_y(&S, b) == 46 + 82);
    assert(nstack_x(&S, a) == 1920 - 340 - 12);                                     /* arrived */
    assert(S.it[a].st == NS_IDLE);
    nstack_dismiss(&S, b); settle(1200);
    assert(S.it[b].st == NS_FREE);                                                  /* slid out */
    assert(nstack_y(&S, a) == 46 + 82);                                             /* glided up */
    S.it[a].hover = true; i32 ttl = S.it[a].ttl_ms; settle(500);
    assert(S.it[a].ttl_ms == ttl);                                                  /* hover pauses TTL */
    S.it[a].hover = false;
    int d = nstack_spawn(&S, 300); settle(3000);
    assert(S.it[d].st == NS_FREE);                                                  /* TTL expiry */
    for (int i = 0; i < 12; i++) nstack_spawn(&S, 5000);
    int alive = 0; for (int i = 0; i < NSTACK_MAX; i++) if (S.it[i].st != NS_FREE) alive++;
    assert(alive <= NSTACK_MAX);
    puts("notif_stack OK"); return 0;
}
```

Makefile: `HT_SRC_notif_stack := gui/notif_stack.c gui/motion.c`; append `notif_stack`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → FAIL.

- [ ] **Step 3: Implement**

```c
/* gui/notif_stack.c -- allocation-free notification stack. Pool slots are
 * recycled; visual order is by spawn sequence (newest on top), never by slot
 * index, so recycled slots do not reorder the stack. */
#include "notif_stack.h"

void nstack_init(nstack_t *s, i32 sw, i32 top, i32 cw, i32 ch, i32 gap) {
    kmemset(s, 0, sizeof *s);
    s->screen_w = sw; s->top = top; s->card_w = cw; s->card_h = ch; s->gap = gap;
}

static void relayout(nstack_t *s) {
    for (int i = 0; i < NSTACK_MAX; i++) {
        ns_item_t *n = &s->it[i];
        if (n->st != NS_ENTER && n->st != NS_IDLE) continue;
        i32 rank = 0;                                   /* number of newer live cards */
        for (int j = 0; j < NSTACK_MAX; j++) {
            ns_item_t *m = &s->it[j];
            if ((m->st == NS_ENTER || m->st == NS_IDLE) && m->seq > n->seq) rank++;
        }
        n->y.target = TOQ(s->top + rank * (s->card_h + s->gap));
    }
}

int nstack_spawn(nstack_t *s, i32 ttl_ms) {
    int slot = -1;
    for (int i = 0; i < NSTACK_MAX && slot < 0; i++) if (s->it[i].st == NS_FREE) slot = i;
    if (slot < 0) {                                     /* full: evict the oldest live card */
        u32 best = 0xFFFFFFFFu; int old = -1;
        for (int i = 0; i < NSTACK_MAX; i++)
            if (s->it[i].st != NS_LEAVE && s->it[i].seq < best) { best = s->it[i].seq; old = i; }
        if (old < 0) return -1;
        nstack_dismiss(s, old);
        s->it[old].st = NS_FREE;                        /* recycle immediately */
        slot = old;
    }
    ns_item_t *n = &s->it[slot];
    kmemset(n, 0, sizeof *n);
    n->st = NS_ENTER; n->ttl_ms = ttl_ms; n->seq = ++s->seq;
    spring_set(&n->x, TOQ(s->screen_w + 20), TOQ(s->screen_w - s->card_w - 12));
    relayout(s);
    spring_set(&n->y, n->y.target, n->y.target);       /* enter straight from the side */
    return slot;
}

void nstack_dismiss(nstack_t *s, int slot) {
    if (slot < 0 || slot >= NSTACK_MAX || s->it[slot].st == NS_FREE) return;
    s->it[slot].st = NS_LEAVE;
    s->it[slot].x.target = TOQ(s->screen_w + 40);
    relayout(s);
}

bool nstack_step(nstack_t *s, u32 dt) {
    bool live = false;
    for (int i = 0; i < NSTACK_MAX; i++) {
        ns_item_t *n = &s->it[i];
        if (n->st == NS_FREE) continue;
        live = true;
        if (n->st == NS_IDLE && !n->hover) {
            n->ttl_ms -= (i32)dt;
            if (n->ttl_ms <= 0) nstack_dismiss(s, i);
        }
        spring_step(&n->x, n->st == NS_LEAVE ? SPRING_SNAP : SPRING_NOTIF, dt);
        spring_step(&n->y, SPRING_NOTIF, dt);
        if (n->st == NS_ENTER && spring_rest(&n->x, TOQ(1) / 2, TOQ(20))) n->st = NS_IDLE;
        if (n->st != NS_LEAVE) spring_rest(&n->y, TOQ(1) / 2, TOQ(20));
        if (n->st == NS_LEAVE && PX(n->x.x) >= s->screen_w) { n->st = NS_FREE; relayout(s); }
    }
    return live;
}

i32 nstack_x(const nstack_t *s, int i) { return PX(s->it[i].x.x); }
i32 nstack_y(const nstack_t *s, int i) { return PX(s->it[i].y.x); }
```

- [ ] **Step 4: Run to verify pass**

`make host-test` → `notif_stack OK`.

- [ ] **Step 5: Wire into gfx.c and restyle the cards (V8)**

In `gui/gfx.c`:
- Keep the `notifs[]` payload arrays (title, body, colour), indexed by nstack slot, and add a `static nstack_t s_ns; static u32 s_ns_last;`.
- `notify_push` → `int k = nstack_spawn(&s_ns, NOTIFY_LIFE_MS); if (k >= 0) { copy payload into notifs[k]; notifs[k].active = true; }`. Lazily `nstack_init(&s_ns, SCREEN_W, TOPBAR_H + 12, 340, card_h, 10)` on the first push, with `card_h` from the font heights as today.
- `notify_tick` → `u32 now = timer_ms(); bool live = nstack_step(&s_ns, now - s_ns_last); s_ns_last = now;` and mark `notifs[i].active = (s_ns.it[i].st != NS_FREE)`. Have it return `live`, and in `gui.c` set `activity = true` while live, replacing the 100 ms notify gate with every-iteration stepping.
- `notify_draw` draws each live slot at `(nstack_x, nstack_y)`: `gfx_shadow_soft_hollow(...)`, `gfx_panel(x, y, 340, card_h, CDL_R_CARD)`, a 32 px rounded icon tile in the notification colour at the left with a white glyph (use the existing icon for known titles like "Network", else a dot), a bold title (`gfx_str_bold`), a dim body. Drop the life bar: the mockup has none.
- `notify_handle_mouse(m)` (currently a stub returning false): hit-test the live cards. Set `hover` for the card under the pointer (TTL pauses). A left click on a card calls `nstack_dismiss` and returns true (consumed).

- [ ] **Step 6: Visual check against `…155119.png`**

Fire three toasts quickly: `perf bench` fires one, disconnecting the network in Settings fires one, and so does saving a note. Each slides in from the right with a small overshoot, and older ones glide down. Click the middle one: it slides out, and the lower one glides up. Hover pauses expiry.

- [ ] **Step 7: Commit**

```bash
make
git add gui/notif_stack.c gui/notif_stack.h tests/host/test_notif_stack.c gui/gfx.c gui/gui.h gui/gui.c Makefile
git commit -m "feat(notify): spring-physics notification stack (pool, glide, dismiss, hover-pause) + mockup cards"
```

---

### Task 10: Widgets: lift, grid snap spring, mockup restyle, To-Do list

**Files:**
- Create: `gui/wgrid.c`, `gui/wgrid.h` (pure), `tests/host/test_wgrid.c`
- Modify: `gui/widgets.c`, `gui/gui.c` (tick), `Makefile`

**Interfaces:**
- Produces (`wgrid.h`, includes `geom.h` from Task 6): `bool wgrid_snap(grect_t want, const grect_t *others, int n, i32 cell, grect_t bounds, grect_t *out);` — nearest free grid-aligned position (ring search up to 24 cells).
- Produces (`widgets.c`): per-card `spring_t sx, sy, lift;`, `bool widgets_animate(u32 now_ms);`, and `WIDGET_TODO` backed by `<home>/todo.txt`.

- [ ] **Step 1: Failing tests**

```c
#include "pure.h"
#include "wgrid.h"
#include <assert.h>
int main(void){
    grect_t B = {0, 40, 1920, 980}, out;
    grect_t others[1] = {{1600, 60, 260, 200}};
    assert(wgrid_snap((grect_t){1003, 507, 260, 150}, others, 1, 20, B, &out));
    assert(out.x == 1000 && out.y == 500);                      /* nearest cell */
    assert(wgrid_snap((grect_t){1610, 70, 260, 150}, others, 1, 20, B, &out));
    assert(!(out.x < 1600+260 && out.x+260 > 1600 && out.y < 60+200 && out.y+150 > 60)); /* no overlap */
    assert(wgrid_snap((grect_t){-50, 5, 260, 150}, NULL, 0, 20, B, &out));
    assert(out.x >= 0 && out.y >= 40);                          /* clamped into bounds */
    puts("wgrid OK"); return 0;
}
```

Makefile: `HT_SRC_wgrid := gui/wgrid.c`; append `wgrid`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → FAIL.

- [ ] **Step 3: Implement `wgrid_snap`**

```c
#include "wgrid.h"
static bool overlaps(grect_t a, grect_t b) {
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}
static i32 snapv(i32 v, i32 c) { return ((v + (v >= 0 ? c / 2 : -c / 2)) / c) * c; }
bool wgrid_snap(grect_t want, const grect_t *o, int n, i32 cell, grect_t B, grect_t *out) {
    i32 bx = snapv(want.x, cell), by = snapv(want.y, cell);
    for (i32 ring = 0; ring <= 24; ring++) {
        for (i32 dy = -ring; dy <= ring; dy++) for (i32 dx = -ring; dx <= ring; dx++) {
            if (dx != -ring && dx != ring && dy != -ring && dy != ring) continue;   /* ring edge only */
            grect_t c = { bx + dx * cell, by + dy * cell, want.w, want.h };
            if (c.x < B.x) c.x = B.x - (B.x % cell) + (B.x % cell ? cell : 0);
            if (c.y < B.y) c.y = ((B.y + cell - 1) / cell) * cell;
            if (c.x + c.w > B.x + B.w) c.x = ((B.x + B.w - c.w) / cell) * cell;
            if (c.y + c.h > B.y + B.h) c.y = ((B.y + B.h - c.h) / cell) * cell;
            bool hit = false;
            for (int i = 0; i < n && !hit; i++) hit = overlaps(c, o[i]);
            if (!hit) { *out = c; return true; }
        }
    }
    return false;
}
```

- [ ] **Step 4: Run to verify pass**

`make host-test` → `wgrid OK`.

- [ ] **Step 5: Lift + snap in `widgets.c`**

- On drag start: `s_widget[i].lift.target = Q16_ONE`.
- During drag: the rect follows the cursor as today, with `sx`/`sy` springs set to the rect (no animation).
- On release: compute `wgrid_snap` against the other cards' rects, with bounds `(SIDEBAR_W, TOPBAR_H, SCREEN_W - SIDEBAR_W, SCREEN_H - TOPBAR_H - TASKBAR_H)` and cell 20. Set `sx/sy` targets to it with `SPRING_WINDOW` (a slight settle bounce, per the spec) and `lift.target = 0`.
- `widgets_animate(now)` steps all springs (`SPRING_SNAP` for lift) and writes `rect.x/y = PX(sx.x/sy.x)` when not dragging. It returns true while moving. In `gui.c`: `if (widgets_animate(now)) activity = true;`, and invalidate the desktop cache while it's true (`gfx_desktop_cache_invalidate()`), because widgets are part of the cached backdrop.
- Draw the lifted card: `grow = PX(lift.x * 3 / 100 * r.w)`, i.e. 3 % of its size. Expand the card rect by `grow/2` each side and use a larger shadow (`gfx_shadow_soft_ex(..., blur + 10·lift, alpha + 30·lift, dy + 6·lift)`). The contents are drawn at the unscaled offset, which is visually fine at 3 %.

- [ ] **Step 6: Restyle + To-Do (V9)**

- Calendar card: a header row "Calendar" in bold H3 with a thin divider, then the month grid as today, with today's date in an accent-filled circle.
- System card becomes **"System Status"**: two 110×36 sparklines (CPU from a 32-sample ring of `perf_cpu_busy_pct()` sampled every 500 ms; Memory from `kmem_used()*100/kheap_size()`), labels under each, and the current percentage at the right.
- New `WIDGET_TODO` card, "To-Do List", below System Status. It shows up to 5 lines from `<home>/todo.txt`; a line starting with `[x] ` is done (strikethrough-dim), and anything else is open with a hollow circle. Clicking a row toggles its prefix and writes the file back with `vfs_write`. If the file is missing, show "Add tasks to ~/todo.txt" in dim text.
- The Clock card stays optional. Keep it but move it last, since the mockup column is Calendar → System Status → To-Do.

- [ ] **Step 7: Visual check against `…155119.png`**

Drag a card: it lifts and grows its shadow. Drop it between cells: it glides into the grid with a small settle. Drop it onto another card: it lands in the nearest free spot. The To-Do list toggles and persists across reboots (it's in the home directory).

- [ ] **Step 8: Commit**

```bash
make
git add gui/wgrid.c gui/wgrid.h tests/host/test_wgrid.c gui/widgets.c gui/gui.c Makefile
git commit -m "feat(widgets): lift + spring grid snap; Calendar/System Status restyle; To-Do list widget"
```

---

### Task 11: Wallpaper to match the mockup

**Files:**
- Modify: `tools/gen-wallpaper.py` (new `--style wave`)
- Modify: the resource archive via the tool (per `docs/graphics-assets.md` §8a)

**Interfaces:**
- Produces: `python3 tools/gen-wallpaper.py --style wave --slot 0`, a 1920×1080 procedurally generated wallpaper written as slot 0 (the default), plus its thumbnail.

- [ ] **Step 1: Read the tool first**

Read `tools/gen-wallpaper.py` completely and `docs/graphics-assets.md` §8a. The tool is **stdlib-only**, and `--generate-set` already produces built-in images. Hook the new style into the same code path that `--generate-set` uses to turn a pixel buffer into `.cri` entries.

- [ ] **Step 2: Add the generator (stdlib only)**

```python
def gen_wave(w=1920, h=1080):
    """Deep navy -> violet with two soft diagonal sheets (CareOS mockup look).
    Returns rows of (r, g, b) tuples, the form --generate-set images use.
    Adapt the return type if the tool's built-ins use a flat BGRA bytearray."""
    import math
    top, bot = (10, 15, 40), (22, 18, 70)
    sheet1, sheet2 = (58, 42, 143), (30, 58, 138)
    rows = []
    for y in range(h):
        fy = y / (h - 1)
        base = tuple(int(top[i] + (bot[i] - top[i]) * fy) for i in range(3))
        row = []
        for x in range(w):
            fx = x / (w - 1)
            # sheet 1: large curve sweeping from bottom-left up to top-right
            e1 = fy - (0.95 - 0.55 * fx - 0.18 * math.sin(fx * math.pi))
            a1 = max(0.0, min(1.0, e1 * 6.0)) * 0.55
            # sheet 2: softer band below it
            e2 = fy - (1.05 - 0.35 * fx)
            a2 = max(0.0, min(1.0, e2 * 5.0)) * 0.45
            c = [base[i] * (1 - a1) + sheet1[i] * a1 for i in range(3)]
            c = [c[i] * (1 - a2) + sheet2[i] * a2 for i in range(3)]
            row.append(tuple(int(v) for v in c))
        rows.append(row)
    return rows
```

Add `--style {wave}` to argparse. When it's given with `--slot N`, generate with `gen_wave` instead of reading `--image`. It takes a few seconds in pure Python, which is acceptable for an offline tool.

- [ ] **Step 3: Bake + build + compare**

`python3 tools/gen-wallpaper.py --style wave --slot 0 && make`. Boot, and if another slot is selected, pick slot 0 in Settings. Screendump and compare with `…154614.png`: navy base, violet sheet sweeping from bottom-left toward top-right. Check the archive size change reported by the tool: one 1920×1080 slot is about 8 MB decoded, and the stored size depends on the encoding the tool uses. If the first plan's Task 15 QOI repack landed, re-run it afterwards.

- [ ] **Step 4: Commit**

```bash
git add tools/gen-wallpaper.py assets/careos-icons.cra
git commit -m "feat(theme): procedural navy/violet 'wave' wallpaper as the default (mockup match)"
```

---

### Task 12: Final visual + performance acceptance

**Files:** none (verification). Fixes go in the owning task's files, each with its own commit.

- [ ] **Step 1: Side-by-side screenshots**

In QEMU (`make QA_AUTOLOGIN=1`) capture three states:
1. **Desktop + Terminal** after running `help` and `network --status` (compare to `…154614.png`).
2. **Genie mid-flight + three toasts + widget column** (compare to `…155119.png`).
3. **Dock magnified** with the pointer over the Browser icon.

For each, list the remaining differences as a table (element, mockup, CareOS, fix-or-accept). Fix everything marked *fix* in the owning task's files.

- [ ] **Step 2: Performance**

`bash tools/qa/perf-bench.sh` → PASS at the first plan's floor, and no regression versus the Task 2 number. In VirtualBox, with the HUD on, do all of these once:
- open an app
- Genie it down and back
- sweep the dock
- flick-scroll the Browser
- fire three toasts
- drag a widget

p95 ≤ 33 ms throughout.

- [ ] **Step 3: Motion QA against the spec numbers**

With `perf on`, record a few frames around a window open (the serial `[perf]` line is 1 Hz, so rely on visual timing): the open settles in about half a second with a visible slight overshoot. Genie ≈ 0.5 s with the bottom leading. The notification overshoot is visible but small. Rubber band returns without oscillating.

- [ ] **Step 4: Commit the comparison notes**

Add the Step 1 tables to this plan file under a "Results" heading, then commit:

```bash
git add docs/superpowers/plans/2026-09-26-careos-motion-and-visuals.md
git commit -m "docs: motion/visual acceptance results vs mockups"
```

---

## Deferred / out of scope

- **Settings "Themes" palette and background picker** and the **Paint tool palette** from the four-up concept board (`…155113.png`). These are feature redesigns, not motion or visual-language work. They deserve their own spec.
- **App-grid popover restyle** (bottom-right of `…155119.png`). Task 2 already makes it solid. Changing its layout to the mockup's 3-column grid is a small follow-up.
- **AVX/SSE acceleration.** Only reconsider if the benchmark shows the Genie or scaled blits above budget. SSE (not AVX) is possible because task switches `fxsave`, but it would need a per-file `-msse2` build rule and kernel code that never touches FP in IRQ context.
- **Trackpad-style continuous scroll input.** The PS/2 wheel gives discrete notches; `scroller_t` also accepts continuous deltas if a touchpad driver ever exists.
