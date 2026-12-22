/* =============================================================================
 * CareOS gui/mouse.c -- PS/2 mouse driver
 *
 * Movement profile (v9):
 *   M-01 -- Q8 fixed-point sub-pixel accumulator (256 units = 1 px).
 *   M-02 -- Atomic delta consume for low input latency.
 *   M-03 -- 5-zone acceleration curve for precision and speed.
 *   M-04 -- Small jitter deadzone + per-packet clamp to prevent jump spikes.
 *   M-05 -- Adaptive temporal smoothing: less smoothing at high speed.
 *   M-06 -- IntelliMouse scroll wheel probe.
 *   M-07 -- Larger 13x19 cursor with shadow for better visibility.
 * ============================================================================= */
#include "kernel.h"
#include "gui.h"
#include "usb.h"
#include "a11y.h"
#include "inputq.h"
#include "wl/wl_careos.h"

#define MOUSE_IRQ            (IRQ0 + 12)
#define MOUSE_RESOLUTION_CMD 0x02  /* 4 counts/mm */
#define MOUSE_SAMPLE_HZ      200   /* 200 Hz = 5 ms input latency (was 100) */
#define MOUSE_DEADZONE_RAW   1
#define MOUSE_MAX_RAW_DELTA  24

/* M-01: sub-pixel accumulators in Q8 fixed-point (256 units = 1 pixel) */
/* Reports go through a queue with the time they came in (gui/inputq.h). It is
 * filled with interrupts off and read with interrupts off. */
static inputq_t s_q;
static inline u64 mouse_tsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static void mouse_report(input_event_t e) {
    u64 f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    e.tsc = mouse_tsc();
    inputq_push(&s_q, e);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}
static u8 cycle = 0;
static u8 pkt[4];
static bool has_scroll_wheel = false;

static void ps2w(void) { u32 t = 100000; while (t-- && (inb(0x64) & 2)) {} }
static void ps2r(void) { u32 t = 100000; while (t-- && !(inb(0x64) & 1)) {} }
static void mwrite(u8 c) { ps2w(); outb(0x64, 0xD4); ps2w(); outb(0x60, c); }
static u8   mread(void)  { ps2r(); return inb(0x60); }

static inline i32 accel_q8(i16 raw) {
    i32 v = (i32)raw;
    if (v > MOUSE_MAX_RAW_DELTA) v = MOUSE_MAX_RAW_DELTA;
    if (v < -MOUSE_MAX_RAW_DELTA) v = -MOUSE_MAX_RAW_DELTA;
    
    /* 1:1 pure raw tracking (256 units = 1 pixel) */
    return v * 256; 
}

static void mouse_packet(i32 wheel) {
    if (pkt[0] & 0xC0) return;                 /* overflow: the deltas are junk */
    i16 dx = (i16)(u8)pkt[1]; if (pkt[0] & 0x10) dx -= 256;
    i16 dy = (i16)(u8)pkt[2]; if (pkt[0] & 0x20) dy -= 256;
    /* PS/2: +dx is right, +dy is up; screen y grows downward. Buttons: 1 left, 2 right, 4 middle. */
    mouse_report((input_event_t){ .dx = accel_q8(dx), .dy = -accel_q8(dy), .wheel = wheel, .buttons = pkt[0] & 7 });
}

/* M-02: one event per packet, queued inside the ISR for minimal latency */
static void mouse_irq(registers_t *r) {
    (void)r;
    u8 st = inb(0x64);
    if (!(st & 0x01)) return;
    if (!(st & 0x20)) { inb(0x60); return; }

    u8 b = inb(0x60);
    u8 pkt_size = has_scroll_wheel ? 4 : 3;

    switch (cycle) {
    case 0:
        if (!(b & 0x08)) return;
        pkt[0] = b;
        cycle = 1;
        break;
    case 1:
        pkt[1] = b;
        cycle = 2;
        break;
    case 2:
        pkt[2] = b;
        if (!has_scroll_wheel) {
            cycle = 0;
        } else {
            cycle = 3;
            break;
        }
        mouse_packet(0);
        break;
    case 3:
        pkt[3] = b;
        cycle = 0;
        mouse_packet((i8)pkt[3]);              /* M-06: scroll wheel (4th byte, signed) */
        break;
    }
}

/* M-06: probe for IntelliMouse scroll wheel */
static void mouse_try_intellimouse(void) {
    /* Magic sequence: set sample rate 200, 100, 80 */
    mwrite(0xF3); mread(); mwrite(200); mread();
    mwrite(0xF3); mread(); mwrite(100); mread();
    mwrite(0xF3); mread(); mwrite(80);  mread();

    /* Read device ID */
    mwrite(0xF2); mread();
    u8 id = mread();
    if (id == 3) {
        has_scroll_wheel = true;
        serial_write("  [mouse] IntelliMouse scroll wheel detected\n");
    } else {
        has_scroll_wheel = false;
    }
}

static bool s_present;
bool mouse_present(void) { return s_present; }

void mouse_init(void) {
    ps2w(); outb(0x64, 0xA8);
    ps2w(); outb(0x64, 0x20); ps2r();
    u8 cfg = inb(0x60);
    cfg |= 0x02;
    cfg &= ~0x20;
    ps2w(); outb(0x64, 0x60); ps2w(); outb(0x60, cfg);

    mwrite(0xFF); mread(); mread(); mread();  /* reset */
    mwrite(0xF6); mread();                    /* defaults */

    /* M-06: try to detect scroll wheel before setting resolution */
    mouse_try_intellimouse();

    /* Resolution: 2 = 4 counts/mm */
    mwrite(0xE8); mread(); mwrite(MOUSE_RESOLUTION_CMD); mread();

    /* Sample rate */
    mwrite(0xF3); mread(); mwrite(MOUSE_SAMPLE_HZ); mread();

    mwrite(0xF4); s_present = mread() == 0xFA;  /* enable; one that is there acknowledges */

    register_interrupt_handler(MOUSE_IRQ, mouse_irq);
    outb(0xA1, inb(0xA1) & ~(1 << 4));
    outb(0x21, inb(0x21) & ~(1 << 2));
    serial_write("  [mouse] PS/2 ready, 5-zone accel, adaptive smooth");
    if (has_scroll_wheel) serial_write(", scroll wheel");
    serial_write("\n");
}

/* Entry points for the USB HID mouse / tablet (drivers/usb/xhci.c). */
void mouse_inject(i32 dx, i32 dy, u8 buttons, i32 wheel) {
    /* USB wheel up is +, PS/2 wheel up is - */
    mouse_report((input_event_t){ .dx = dx * 256, .dy = dy * 256, .wheel = -wheel, .buttons = buttons & 7 });
}
void mouse_inject_abs(u32 x, u32 y, u8 buttons, i32 wheel) {   /* x,y in 0..32767 */
    mouse_report((input_event_t){ .abs = true, .ax = x, .ay = y, .wheel = -wheel, .buttons = buttons & 7 });
}

static i32 cur_x = -1, cur_y = -1;
/* M-01: sub-pixel remainder storage between frames */
static i32 sub_x_q8 = 0, sub_y_q8 = 0;
static u8  s_buttons = 0;        /* as last handed to the desktop */
static u64 s_oldest_tsc = 0;     /* first event not yet on the screen, 0 = none */

/* Game capture: motion goes to these accumulators instead of the pointer. */
static bool s_relative = false;
static i32  s_rel_dx = 0, s_rel_dy = 0;
static int  s_rel_buttons = 0;

void mouse_set_relative(bool on) {
    if (on == s_relative) return;
    s_relative = on;
    s_rel_dx = s_rel_dy = 0;
    if (!on) s_rel_buttons = 0;
}

bool mouse_is_relative(void) { return s_relative; }

/* Called from the DOOM task; the GUI loop writes these in mouse_update. */
void mouse_take_relative(i32 *dx, i32 *dy, int *buttons) {
    __asm__ volatile("cli");
    *dx = s_rel_dx; s_rel_dx = 0;
    *dy = s_rel_dy; s_rel_dy = 0;
    *buttons = s_rel_buttons;
    __asm__ volatile("sti");
}

/* Where the pointer goes when batch b is applied to (*x, *y) with the sub-pixel
 * rest (*sx, *sy): sensitivity, then whole pixels, kept on the screen. */
static void pointer_apply(const input_batch_t *b, i32 *x, i32 *y, i32 *sx, i32 *sy, i32 *stepx, i32 *stepy) {
    const careos_settings_t *cfg = settings_get();
    u32 sens = cfg ? cfg->mouse_sensitivity : 100;
    if (sens < 40) sens = 40;
    if (sens > 200) sens = 200;
    i32 qx = *sx + (b->dx * (i32)sens) / 100, qy = *sy + (b->dy * (i32)sens) / 100;
    *stepx = qx >> 8; *stepy = qy >> 8;
    *sx = qx - (*stepx << 8); *sy = qy - (*stepy << 8);      /* signed rest: no drift */
    if (b->abs) {
        *x = (i32)(((u64)b->ax * (u64)SCREEN_W) >> 15);
        *y = (i32)(((u64)b->ay * (u64)SCREEN_H) >> 15);
    }
    if (!s_relative) { *x += *stepx; *y += *stepy; }
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
    if (*x >= (i32)SCREEN_W) *x = (i32)SCREEN_W - 1;
    if (*y >= (i32)SCREEN_H) *y = (i32)SCREEN_H - 1;
}

void mouse_update(mouse_t *m) {
    if (cur_x < 0) { cur_x = (i32)SCREEN_W / 2; cur_y = (i32)SCREEN_H / 2; }
    input_batch_t b;
    u64 f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    bool any = inputq_take(&s_q, &b);
    if (!any) { kmemset(&b, 0, sizeof b); b.buttons = s_buttons; }
    if (any && !s_oldest_tsc) s_oldest_tsc = b.first_tsc;
    i32 step_x, step_y;
    pointer_apply(&b, &cur_x, &cur_y, &sub_x_q8, &sub_y_q8, &step_x, &step_y);
    if (s_relative) {
        /* Captured: hand the motion to the game and leave the pointer alone. */
        s_rel_dx += step_x;
        s_rel_dy += step_y;
        s_rel_buttons = b.buttons & 3;
    }
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");

    u8 down = b.buttons & (u8)~s_buttons, up = s_buttons & (u8)~b.buttons;
    s_buttons = b.buttons;
    m->x = cur_x;
    m->y = cur_y;
    m->left   = (b.buttons & INPUT_LEFT) != 0;
    m->right  = (b.buttons & INPUT_RIGHT) != 0;
    m->middle = (b.buttons & INPUT_MIDDLE) != 0;
    m->left_clicked    = (down & INPUT_LEFT) != 0;
    m->left_released   = (up & INPUT_LEFT) != 0;
    m->right_clicked   = (down & INPUT_RIGHT) != 0;
    m->right_released  = (up & INPUT_RIGHT) != 0;
    m->middle_clicked  = (down & INPUT_MIDDLE) != 0;
    m->middle_released = (up & INPUT_MIDDLE) != 0;
    m->scroll_delta    = b.wheel;
}

/* Where the pointer will be once the queue is read, without reading it: the
 * compositor task moves the arrow with this while the desktop is busy. */
void mouse_peek(i32 *x, i32 *y) {
    u64 f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    inputq_t q = s_q;
    *x = cur_x; *y = cur_y;
    i32 sx = sub_x_q8, sy = sub_y_q8, a, c;
    input_batch_t b;
    while (inputq_take(&q, &b)) pointer_apply(&b, x, y, &sx, &sy, &a, &c);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

/* The input that is about to reach the screen: when its first event came in. */
u64 mouse_take_oldest(void) { u64 t = s_oldest_tsc; s_oldest_tsc = 0; return t; }

/* M-07: Larger 13x19 arrow cursor with shadow for depth */
static const u16 cur_fill[19] = {
    0b1000000000000, 0b1100000000000, 0b1110000000000, 0b1111000000000,
    0b1111100000000, 0b1111110000000, 0b1111111000000, 0b1111111100000,
    0b1111111110000, 0b1111111111000, 0b1111111000000, 0b1111011000000,
    0b1100011000000, 0b1000001100000, 0b0000001100000, 0b0000000110000,
    0b0000000110000, 0b0000000000000, 0b0000000000000,
};
static const u16 cur_outl[19] = {
    0b1100000000000, 0b1110000000000, 0b1111000000000, 0b1111100000000,
    0b1111110000000, 0b1111111000000, 0b1111111100000, 0b1111111110000,
    0b1111111111000, 0b1111111111100, 0b1111111111000, 0b1111111100000,
    0b1110111100000, 0b1100011110000, 0b1000011110000, 0b0000001111000,
    0b0000001111000, 0b0000000110000, 0b0000000000000,
};

/* Current pointer shape, set by wm_handle_mouse from what is under the cursor. */
cursor_shape_t g_cursor_shape = CURSOR_ARROW;

/* Resize / move pointers: double-headed arrows drawn as a dark shadow pass then
 * a white pass, so they stay visible over any window or wallpaper. */
static void draw_resize_cursor(i32 cx, i32 cy, cursor_shape_t s) {
    const i32 L = 9, hs = 4;
    for (int pass = 0; pass < 2; pass++) {
        i32 X = cx + (pass == 0 ? 1 : 0);
        i32 Y = cy + (pass == 0 ? 1 : 0);
        u32 c = pass == 0 ? CD_POINTER_EDGE : COL_WHITE;
        switch (s) {
        case CURSOR_RESIZE_H:
            gfx_line(X - L, Y, X + L, Y, c);
            gfx_triangle_fill(X - L, Y, X - L + hs, Y - hs, X - L + hs, Y + hs, c);
            gfx_triangle_fill(X + L, Y, X + L - hs, Y - hs, X + L - hs, Y + hs, c);
            break;
        case CURSOR_RESIZE_V:
            gfx_line(X, Y - L, X, Y + L, c);
            gfx_triangle_fill(X, Y - L, X - hs, Y - L + hs, X + hs, Y - L + hs, c);
            gfx_triangle_fill(X, Y + L, X - hs, Y + L - hs, X + hs, Y + L - hs, c);
            break;
        case CURSOR_RESIZE_NWSE:
            gfx_line(X - L, Y - L, X + L, Y + L, c);
            gfx_triangle_fill(X - L, Y - L, X - L + hs + 1, Y - L, X - L, Y - L + hs + 1, c);
            gfx_triangle_fill(X + L, Y + L, X + L - hs - 1, Y + L, X + L, Y + L - hs - 1, c);
            break;
        case CURSOR_RESIZE_NESW:
            gfx_line(X + L, Y - L, X - L, Y + L, c);
            gfx_triangle_fill(X + L, Y - L, X + L - hs - 1, Y - L, X + L, Y - L + hs + 1, c);
            gfx_triangle_fill(X - L, Y + L, X - L + hs + 1, Y + L, X - L, Y + L - hs - 1, c);
            break;
        case CURSOR_MOVE:
            gfx_line(X - L, Y, X + L, Y, c);
            gfx_line(X, Y - L, X, Y + L, c);
            gfx_triangle_fill(X - L, Y, X - L + hs, Y - hs, X - L + hs, Y + hs, c);
            gfx_triangle_fill(X + L, Y, X + L - hs, Y - hs, X + L - hs, Y + hs, c);
            gfx_triangle_fill(X, Y - L, X - hs, Y - L + hs, X + hs, Y - L + hs, c);
            gfx_triangle_fill(X, Y + L, X - hs, Y + L - hs, X + hs, Y + L - hs, c);
            break;
        default: break;
        }
    }
}

/* Drawn exactly at the hotspot: easing toward it made the whole desktop feel late. */
void mouse_draw_cursor(i32 x, i32 y) {
    if (wl_win_cursor_draw(x, y)) return;                   /* a Linux program's own */
    /* Resize / move pointers replace the arrow so it's obvious a drag will
     * grab that edge. Centred just under the hotspot. */
    if (g_cursor_shape != CURSOR_ARROW) {
        draw_resize_cursor(x + 3, y + 3, g_cursor_shape);
        return;
    }

    /* Settings > Accessibility > Bigger pointer: the same arrow at twice the size. */
    if (a11y_big_pointer()) {
        for (i32 row = 0; row < 19; row++)
            for (i32 col = 0; col < 13; col++)
                if (cur_outl[row] & (u16)(1 << (12 - col)))
                    gfx_rect(x + col * 2 + 2, y + row * 2 + 2, 2, 2, CD_POINTER_EDGE);
        for (i32 row = 0; row < 19; row++)
            for (i32 col = 0; col < 13; col++) {
                u16 bit = (u16)(1 << (12 - col));
                if (!(cur_outl[row] & bit)) continue;
                gfx_rect(x + col * 2, y + row * 2, 2, 2, (cur_fill[row] & bit) ? COL_WHITE : COL_BLACK);
            }
        return;
    }
    /* Shadow pass (offset by 1,1, dark) */
    for (i32 row = 0; row < 19; row++) {
        for (i32 col = 0; col < 13; col++) {
            u16 bit = (u16)(1 << (12 - col));
            if (cur_outl[row] & bit)
                gfx_setpixel(x + col + 1, y + row + 1, CD_POINTER_EDGE);
        }
    }
    /* Main cursor */
    for (i32 row = 0; row < 19; row++) {
        for (i32 col = 0; col < 13; col++) {
            u16 bit = (u16)(1 << (12 - col));
            if (!(cur_outl[row] & bit)) continue;
            gfx_setpixel(x + col, y + row, (cur_fill[row] & bit) ? COL_WHITE : COL_BLACK);
        }
    }
}
