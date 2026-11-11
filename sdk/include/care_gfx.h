#ifndef CARE_GFX_H
#define CARE_GFX_H
/* Software canvas + window front-end for CareOS programs.
 *
 * The canvas is pure user-space (works on every ABI 1.x kernel). Presenting it
 * in a desktop window needs CARE_FEAT_WINDOW, which ABI 1.x kernels do NOT
 * provide yet: care_window_open() returns -CARE_ENOSYS there, and programs
 * should fall back to care_canvas_save_ppm(). The window calls are the stable
 * source-level API that will bind to syscalls when the feature is assigned. */
#include "care.h"

typedef struct {
    int w, h;
    unsigned *px;           /* w*h pixels, 0x00RRGGBB, caller-owned */
} care_canvas;

typedef struct { int id; int w, h; } care_window;

static inline unsigned care_rgb(unsigned r, unsigned g, unsigned b) { return (r << 16) | (g << 8) | b; }

void care_canvas_init(care_canvas *c, unsigned *pixels, int w, int h);
void care_canvas_clear(care_canvas *c, unsigned color);
void care_canvas_pixel(care_canvas *c, int x, int y, unsigned color);
void care_canvas_rect(care_canvas *c, int x, int y, int w, int h, unsigned color);
void care_canvas_line(care_canvas *c, int x0, int y0, int x1, int y1, unsigned color);
/* 5x7 uppercase/digit/punct bitmap text; returns advance in pixels. */
int care_canvas_text(care_canvas *c, int x, int y, const char *s, unsigned color);
/* Save as binary PPM (P6) at an absolute path (e.g. under care_home_path()). */
long care_canvas_save_ppm(const care_canvas *c, const char *path);

/* Window front-end. Returns 0 or -errno (-CARE_ENOSYS on ABI 1.x). */
int care_window_open(care_window *win, const char *title, int w, int h);
int care_window_present(care_window *win, const care_canvas *c);
void care_window_close(care_window *win);
#endif
