/* Graphics: draw on a software canvas; show it in a window when the kernel
 * supports CARE_FEAT_WINDOW, otherwise save it as a PPM in the home dir. */
#include "care_gfx.h"
#define W 96
#define H 64
static unsigned pixels[W * H];
int main(void) {
    care_canvas c;
    care_canvas_init(&c, pixels, W, H);
    care_canvas_clear(&c, care_rgb(24, 28, 48));
    care_canvas_rect(&c, 4, 4, W - 8, 12, care_rgb(70, 110, 220));
    care_canvas_text(&c, 8, 6, "CARE SDK", care_rgb(255, 255, 255));
    care_canvas_line(&c, 4, H - 4, W - 5, 20, care_rgb(240, 180, 60));
    care_canvas_rect(&c, 10, 24, 24, 24, care_rgb(220, 70, 90));
    care_canvas_text(&c, 40, 40, "HELLO", care_rgb(120, 230, 160));

    care_window win;
    if (care_window_open(&win, "SDK window", W, H) == 0) {
        care_window_present(&win, &c);
        care_sleep(1000);
        care_window_close(&win);
        care_puts("presented in a window\n");
        return 0;
    }
    care_puts("no window support (CARE_FEAT_WINDOW clear); saving PPM\n");
    char path[128];
    if (care_home_path(path, sizeof path, "sdk-window.ppm") < 0) return 1;
    long rc = care_canvas_save_ppm(&c, path);
    if (rc < 0) { care_printf("save failed: %s\n", care_strerror((int)rc)); return 1; }
    care_printf("saved %dx%d image to %s\n", W, H, path);
    return 0;
}
