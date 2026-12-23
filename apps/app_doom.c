#include "kernel.h"
#include "../gui/gui.h"
#include "../doomgeneric/doomgeneric/doomgeneric.h"
#include "../doomgeneric/doomgeneric/doomkeys.h"

static window_t *doom_win = NULL;
static char *doom_argv[] = {"doom", "-iwad", "/home/user/DOOM1.WAD"};
static bool doom_started = false;
static volatile u32 s_frame_seq = 0;   /* bumped per published frame */

/* -- doomgeneric Implementation ------------------------------------------- */

void DG_Init() {
    kprintf("[doom] DG_Init called from thread.\n");
}

void DG_DrawFrame() {
    /* Runs on the Doom task thread. We only *publish* the latest frame into the
       window's offscreen buffer here; the GUI thread does the actual screen
       compositing in app_doom_draw() and owns gfx_flip(). Guard against the
       window slot being closed (and possibly reused by another app) while the
       Doom task keeps running. */
    if (!doom_win || !doom_win->active || doom_win->app != APP_DOOM) return;
    if (!DG_ScreenBuffer || !doom_win->win_buffer.pixels) return;

    /* Copy Doom's internal 32-bpp frame into the CareOS window buffer. Both use
       0xAARRGGBB (R@16, G@8, B@0), so no channel swizzle is required. */
    kmemcpy(doom_win->win_buffer.pixels, DG_ScreenBuffer,
            DOOMGENERIC_RESX * DOOMGENERIC_RESY * 4);
    /* NOTE: no gfx_dirty()/gfx_flip() from this thread -- the dirty list and
       backbuffer are owned by the GUI loop. Bumping the frame counter tells it
       (app_doom_new_frame) to repaint now rather than at its idle heartbeat. */
    s_frame_seq++;
}

void DG_SleepMs(uint32_t ms) {
    /* Simple yield to keep system responsive */
    task_yield();
}

uint32_t DG_GetTicksMs() {
    return timer_ms();
}

/* Key queue: the GUI thread owns the keyboard buffer and hands the focused
 * Doom window its keys via app_doom_key(); DG_GetKey() drains them on the Doom
 * thread. (Reading the keyboard directly from here raced the GUI loop, which
 * usually won and swallowed the key.) Single producer / single consumer. */
#define DOOM_KQ 64
static volatile u8  s_kq[DOOM_KQ];
static volatile u32 s_kq_head = 0, s_kq_tail = 0;
static int  s_pending_release = -1;   /* key whose synthetic key-up is due */

/* Movement and action keys are polled from the driver's physical key state,
 * so DOOM sees a real key-down while the key is held and a key-up when it is
 * let go. (As taps, a press and its release landed in the same tic and the
 * player never moved.) Everything else -- menus, cheats, y/n -- stays a tap
 * from the char queue. Set-1 make codes, +0x80 for E0-extended keys. */
static const struct { u8 code; unsigned char key; } s_held_keys[] = {
    { 0xC8, KEY_UPARROW }, { 0xD0, KEY_DOWNARROW },
    { 0xCB, KEY_LEFTARROW }, { 0xCD, KEY_RIGHTARROW },
    { 0x1D, KEY_FIRE }, { 0x9D, KEY_FIRE },      /* left / right Ctrl  */
    { 0x39, KEY_USE },                            /* Space              */
    { 0x2A, KEY_RSHIFT }, { 0x36, KEY_RSHIFT },   /* Shift: run         */
    { 0x38, KEY_RALT }, { 0xB8, KEY_RALT },       /* Alt: strafe        */
};
#define HELD_N ((int)(sizeof(s_held_keys) / sizeof(s_held_keys[0])))
static bool s_held_down[HELD_N];

static bool doom_window_open(void);

/* Quit and fatal errors come from the DOOM task; the GUI loop acts on them. */
static volatile bool s_quit_req = false;   /* close the window */
static volatile bool s_dead = false;       /* the engine stopped for good (a fatal error) */
static int s_doom_tid = -1;

/* "Quit Game" in the menu: close the window, keep the engine and the game. */
void DG_Quit(void) { s_quit_req = true; }

/* exit() from the DOOM task (I_Error and friends) used to halt the whole system
 * with a kernel panic. Only DOOM stops now: its task ends and its window closes. */
bool app_doom_on_exit(int status) {
    if (s_doom_tid < 0 || task_self_index() != s_doom_tid) return false;
    serial_write(status ? "[doom] engine exited with an error; task ends\n" : "[doom] engine exited; task ends\n");
    s_dead = true;
    s_quit_req = true;
    task_exit();
}

/* CareOS char / KEY_NAV_* code -> Doom key code, 0 = unmapped. */
static unsigned char doom_map_key(u8 c) {
    switch (c) {
    case KEY_NAV_UP:    return KEY_UPARROW;
    case KEY_NAV_DOWN:  return KEY_DOWNARROW;
    case KEY_NAV_LEFT:  return KEY_LEFTARROW;
    case KEY_NAV_RIGHT: return KEY_RIGHTARROW;
    case '\n':          return KEY_ENTER;
    case 0x1B:          return KEY_ESCAPE;
    case ' ':           return KEY_USE;
    case '\b':          return KEY_BACKSPACE;
    case '\t':          return KEY_TAB;
    }
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c + 32);   /* Doom wants lowercase */
    if (c >= 32 && c < 127)   return c;                          /* menus, cheats, y/n */
    return 0;
}

int DG_GetKey(int* pressed, unsigned char* key) {
    /* The keyboard only delivers make codes, so every key is a tap: emit its
     * key-down now and the matching key-up on the next call. Held keys still
     * move continuously thanks to PS/2 typematic repeat. */
    if (s_pending_release >= 0) {
        *pressed = 0;
        *key = (unsigned char)s_pending_release;
        s_pending_release = -1;
        return 1;
    }
    /* Held keys count only while DOOM has focus; losing focus releases them. */
    bool focused = doom_window_open() && doom_win->focused && !doom_win->minimized;
    for (int i = 0; i < HELD_N; i++) {
        bool down = focused && keyboard_key_held(s_held_keys[i].code);
        if (down == s_held_down[i]) continue;
        s_held_down[i] = down;
        *pressed = down ? 1 : 0;
        *key = s_held_keys[i].key;
        return 1;
    }
    while (s_kq_tail != s_kq_head) {
        u8 c = s_kq[s_kq_tail];
        s_kq_tail = (s_kq_tail + 1) % DOOM_KQ;
        /* Arrows and Space already arrive through the held-key poll. */
        if (c == KEY_NAV_UP || c == KEY_NAV_DOWN || c == KEY_NAV_LEFT ||
            c == KEY_NAV_RIGHT || c == ' ') continue;
        unsigned char k = doom_map_key(c);
        if (!k) continue;
        *pressed = 1;
        *key = k;
        s_pending_release = k;
        return 1;
    }
    return 0;
}

/* Mouse: the engine polls this once per tic from I_GetEvent. Motion is only
 * collected while the GUI has the mouse captured (fullscreen + focused), so a
 * windowed DOOM never steals the desktop pointer. Left = fire, right = strafe. */
int DG_GetMouse(int *dx, int *dy, int *buttons) {
    i32 rx = 0, ry = 0;
    int b = 0;
    mouse_take_relative(&rx, &ry, &b);
    *dx = rx * 3;          /* PS/2 counts are small next to DOOM's turn rate */
    *dy = 0;               /* turn only: forward/back stays on the keyboard */
    *buttons = b;
    return rx != 0 || b != 0;
}

bool app_doom_wants_mouse(void) {
    return doom_win && doom_win->active && doom_win->app == APP_DOOM &&
           doom_win->fullscreen && doom_win->focused && !doom_win->minimized &&
           !doom_win->animating;
}

void DG_SetWindowTitle(const char * title) {
    if (doom_win) kstrncpy(doom_win->title, title, 31);
}

/* -- CareOS App Interface ------------------------------------------------- */

static bool doom_window_open(void) {
    return doom_win && doom_win->active && doom_win->app == APP_DOOM;
}

void doom_task_entry(void) {
    serial_write("[doom] task started, initializing engine\n");
    /* doomgeneric_Create() initializes and runs a single tic; the host owns
     * the loop and must call doomgeneric_Tick() for every frame after it.
     * Without this loop DOOM froze on its first frame. The engine cannot be
     * initialized twice, so the task lives on: while the window is closed it
     * idles, and reopening DOOM resumes the same game. */
    doomgeneric_Create(3, doom_argv);
    serial_write("[doom] engine up, entering game loop\n");
    for (;;) {
        if (doom_window_open()) doomgeneric_Tick();
        else                    task_yield();
    }
}

/* True once per frame the DOOM task has published since the last call, so the
 * GUI loop repaints at DOOM's frame rate while it runs. */
bool app_doom_new_frame(void) {
    static u32 seen = 0;
    if (s_quit_req) {                                 /* on the GUI loop, where closing a window is safe */
        s_quit_req = false;
        if (doom_window_open()) wm_close(doom_win);
        if (s_dead) notify_push("DOOM", "DOOM stopped. Restart CareOS to play again.", g_theme->warning);
        return false;
    }
    u32 now = s_frame_seq;
    if (now == seen || !doom_window_open() || doom_win->minimized) return false;
    seen = now;
    return true;
}

void app_doom_init(window_t *w) {
    /* Keep w->app == APP_DOOM (set by wm_open) so the WM's switch(w->app)
       dispatch actually routes draw/key events to app_doom_draw/app_doom_key.
       Previously this was forced to APP_NONE, which left the window undispatched
       and blank. */
    doom_win = w;

    /* DOOM's private frame: the Doom task publishes into it and
     * app_doom_draw composites it. Fixed size regardless of window size.
     * (wm_open no longer gives every window a screen-sized buffer.) */
    w->win_buffer.w = DOOMGENERIC_RESX;
    w->win_buffer.h = DOOMGENERIC_RESY;
    w->win_buffer.pitch = DOOMGENERIC_RESX * 4;
    w->win_buffer.pixels = (u32 *)kmalloc((size_t)DOOMGENERIC_RESX * DOOMGENERIC_RESY * 4);
    if (w->win_buffer.pixels)
        kmemset(w->win_buffer.pixels, 0, (size_t)DOOMGENERIC_RESX * DOOMGENERIC_RESY * 4);
    
    kprintf("[doom] Checking for /home/user/DOOM1.WAD...\n");
    fs_node_t *wad = vfs_resolve_path("/home/user/DOOM1.WAD");
    if (!wad) {
        kprintf("[doom] ERROR: DOOM1.WAD not found.\n");
        kstrncpy(w->title, "Doom (WAD Missing)", 31);
        return;
    }
    
    if (s_dead) {                                     /* the engine cannot be started twice */
        kstrncpy(w->title, "DOOM (stopped)", 31);
        notify_push("DOOM", "DOOM stopped earlier. Restart CareOS to play again.", g_theme->warning);
        return;
    }
    /* Games run fullscreen, like a normal game. Ctrl+Alt+F drops back to a window. */
    wm_set_fullscreen(w, true);
    notify_push("DOOM", "Mouse captured. Ctrl+Alt+F: window, Alt+F4: quit", COL_ACCENT);

    if (!doom_started) {
        kprintf("[doom] Spawning Doom thread...\n");
        {   /* 10 ms slices: the GUI loop yields to runnable tasks, so a
             * long slice here would stall desktop frames. */
            int tid = task_create("doom", doom_task_entry);
            s_doom_tid = tid;
            task_set_timeslice(tid, 10 * PIT_HZ / 1000);
        }
        doom_started = true;
    }
}

void app_doom_draw(window_t *w) {
    /* Composite the frame the Doom thread published into win_buffer onto the
       window's client area. draw_window() has already set a gfx clip rect for
       us, but we write straight into the backbuffer for speed, so we bound the
       copy to the client rect (and the screen) ourselves.

       The Doom image is a fixed DOOMGENERIC_RESX x DOOMGENERIC_RESY block at the
       top-left of win_buffer. win_buffer keeps its original geometry even if the
       window is resized, so its stride is constant. */
    if (!w->win_buffer.pixels || !g_target || !g_target->pixels) return;

    rect_t cr = wm_client_rect(w);
    bool enlarged = gfx_zoom() != 65536u;
    gfx_zoom_box(&cr.x, &cr.y, &cr.w, &cr.h);       /* what follows writes real pixels */

    const i32 src_w = DOOMGENERIC_RESX;
    const i32 src_h = DOOMGENERIC_RESY;
    u32 sp = w->win_buffer.pitch / 4;   /* src stride in pixels */

    if (w->maximized || enlarged) {
        /* Scale the frame up to fill the client area, keeping the aspect ratio
         * and centring it (black bars). Nearest-neighbour keeps the pixels crisp. */
        static u16 xmap[2048];
        bool wide_limited = cr.w * src_h < cr.h * src_w;            /* width is the tighter axis */
        i32 dw = wide_limited ? cr.w : cr.h * src_w / src_h;
        i32 dh = wide_limited ? cr.w * src_h / src_w : cr.h;
        if (dw > 2048) dw = 2048;
        if (dw < 1 || dh < 1) return;
        i32 ox = cr.x + (cr.w - dw) / 2, oy = cr.y + (cr.h - dh) / 2;
        for (i32 i = 0; i < dw; i++) xmap[i] = (u16)(i * src_w / dw);

        i32 y0 = oy < gfx_ty0() ? gfx_ty0() : oy;
        i32 y1 = oy + dh > gfx_ty1() ? gfx_ty1() : oy + dh;
        i32 x0 = ox < gfx_tx0() ? gfx_tx0() : ox;
        i32 x1 = ox + dw > gfx_tx1() ? gfx_tx1() : ox + dw;
        for (i32 dy = y0; dy < y1; dy++) {
            const u32 *src = &w->win_buffer.pixels[(u32)((dy - oy) * src_h / dh) * sp];
            u32       *dst = gfx_tpx(x0, dy);
            for (i32 dx = x0; dx < x1; dx++)
                dst[dx - x0] = src[xmap[dx - ox]] & 0x00FFFFFF;
        }
        if (x1 > x0 && y1 > y0) gfx_dirty(x0, y0, x1 - x0, y1 - y0);
        return;
    }

    /* Destination bounds = Doom image, clipped to client rect and screen. */
    i32 x0 = cr.x, y0 = cr.y;
    i32 x1 = cr.x + src_w, y1 = cr.y + src_h;
    if (x1 > cr.x + cr.w)      x1 = cr.x + cr.w;
    if (y1 > cr.y + cr.h)      y1 = cr.y + cr.h;
    if (x0 < gfx_tx0()) x0 = gfx_tx0();
    if (y0 < gfx_ty0()) y0 = gfx_ty0();
    if (x1 > gfx_tx1()) x1 = gfx_tx1();
    if (y1 > gfx_ty1()) y1 = gfx_ty1();

    for (i32 dy = y0; dy < y1; dy++) {
        const u32 *src = &w->win_buffer.pixels[(u32)(dy - cr.y) * sp];
        u32       *dst = gfx_tpx(x0, dy);
        for (i32 dx = x0; dx < x1; dx++)
            dst[dx - x0] = src[dx - cr.x] & 0x00FFFFFF;   /* drop Doom's alpha byte */
    }
    /* Raw backbuffer writes bypass the gfx_* primitives that normally record
     * damage, so report the frame or the flip may skip it. */
    if (x1 > x0 && y1 > y0) gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

void app_doom_key(window_t *w, char c) {
    (void)w;
    u32 next = (s_kq_head + 1) % DOOM_KQ;
    if (next == s_kq_tail) return;          /* full: drop rather than block the GUI */
    s_kq[s_kq_head] = (u8)c;
    s_kq_head = next;
}
