#include "care_gfx.h"

void care_canvas_init(care_canvas *c, unsigned *pixels, int w, int h) { c->w = w; c->h = h; c->px = pixels; }
void care_canvas_clear(care_canvas *c, unsigned color) {
    for (long i = 0; i < (long)c->w * c->h; i++) c->px[i] = color;
}
void care_canvas_pixel(care_canvas *c, int x, int y, unsigned color) {
    if (x >= 0 && y >= 0 && x < c->w && y < c->h) c->px[(long)y * c->w + x] = color;
}
void care_canvas_rect(care_canvas *c, int x, int y, int w, int h, unsigned color) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) care_canvas_pixel(c, x + i, y + j, color);
}
void care_canvas_line(care_canvas *c, int x0, int y0, int x1, int y1, unsigned color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        care_canvas_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* 5x7 glyphs for ASCII 32..95 (space..underscore); 7 rows, 5 bits each. */
static const unsigned char font5x7[64][7] = {
{0,0,0,0,0,0,0},{4,4,4,4,4,0,4},{10,10,0,0,0,0,0},{10,31,10,10,31,10,0},
{14,21,20,14,5,21,14},{24,25,2,4,8,19,3},{12,18,20,8,21,18,13},{4,4,0,0,0,0,0},
{2,4,8,8,8,4,2},{8,4,2,2,2,4,8},{0,10,4,31,4,10,0},{0,4,4,31,4,4,0},
{0,0,0,0,4,4,8},{0,0,0,31,0,0,0},{0,0,0,0,0,12,12},{1,1,2,4,8,16,16},
{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{31,2,4,2,1,17,14},
{2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},
{14,17,17,14,17,17,14},{14,17,17,15,1,2,12},{0,12,12,0,12,12,0},{0,12,12,0,12,4,8},
{2,4,8,16,8,4,2},{0,0,31,0,31,0,0},{8,4,2,1,2,4,8},{14,17,1,2,4,0,4},
{14,17,1,13,21,21,14},{14,17,17,17,31,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
{28,18,17,17,17,18,28},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},
{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},
{16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,17,25,21,19,17,17},{14,17,17,17,17,17,14},
{30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},
{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,27,17},
{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},{31,1,2,4,8,16,31},{14,8,8,8,8,8,14},
{16,16,8,4,2,1,1},{14,2,2,2,2,2,14},{4,10,17,0,0,0,0},{0,0,0,0,0,0,31}};

int care_canvas_text(care_canvas *c, int x, int y, const char *s, unsigned color) {
    int x0 = x;
    for (; *s; s++, x += 6) {
        char ch = *s;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 32 || ch > 95) ch = '?';
        const unsigned char *g = font5x7[ch - 32];
        for (int r = 0; r < 7; r++)
            for (int col = 0; col < 5; col++)
                if (g[r] & (16 >> col)) care_canvas_pixel(c, x + col, y + r, color);
    }
    return x - x0;
}

long care_canvas_save_ppm(const care_canvas *c, const char *path) {
    int fd = care_open(path, CARE_O_WRITE | CARE_O_CREATE);
    if (fd < 0) return fd;
    char hdr[32]; unsigned n = 0;
    hdr[n++] = 'P'; hdr[n++] = '6'; hdr[n++] = '\n';
    int vals[3] = { c->w, c->h, 255 };
    for (int v = 0; v < 3; v++) {
        char t[12]; unsigned k = 0; int x = vals[v];
        do { t[k++] = '0' + x % 10; x /= 10; } while (x);
        while (k) hdr[n++] = t[--k];
        hdr[n++] = v == 0 ? ' ' : '\n';
    }
    long r = care_write(fd, hdr, n);
    unsigned char row[3 * 64]; long total = (long)c->w * c->h; long i = 0;
    while (r >= 0 && i < total) {
        unsigned k = 0;
        while (k + 3 <= sizeof row && i < total) {
            unsigned p = c->px[i++];
            row[k++] = (p >> 16) & 255; row[k++] = (p >> 8) & 255; row[k++] = p & 255;
        }
        r = care_write(fd, row, k);
    }
    care_close(fd);
    return r < 0 ? r : 0;
}

int care_window_open(care_window *win, const char *title, int w, int h) {
    (void)title;
    win->id = -1; win->w = w; win->h = h;
    if (!care_has_features(CARE_FEAT_WINDOW)) return -CARE_ENOSYS;
    return -CARE_ENOSYS; /* feature bit reserved; no syscall assigned in ABI 1.x */
}
int care_window_present(care_window *win, const care_canvas *c) { (void)win; (void)c; return -CARE_ENOSYS; }
void care_window_close(care_window *win) { win->id = -1; }
