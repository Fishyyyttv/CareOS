/* web/host/webrender.c -- host harness: render a URL or HTML file to PNG.
 *
 *   webrender <url|file.html> <out.png> [width=1024] [viewport_h=768] [max_h=4000]
 *
 * Fetches with curl(1); fonts are read from ../../fonts. Build: web/host/build.sh */
#define _GNU_SOURCE
#include "../engine/web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb_image_write.h"

static const char *g_font_dir = "fonts";
static unsigned char *g_fonts[WEB_FONT_COUNT];
static size_t g_font_len[WEB_FONT_COUNT];
static int g_fetches;

static unsigned char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    b[n] = 0; fclose(f);
    *len = (size_t)n;
    return b;
}

static unsigned char *h_fetch(void *ctx, const char *url, size_t *len, char *final_url, size_t cap) {
    (void)ctx;
    if (strncmp(url, "file://", 7) == 0) return read_file(url + 7, len);
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return NULL;
    char cmd[4600], esc[4096]; size_t o = 0;
    for (const char *p = url; *p && o + 4 < sizeof esc; p++) { if (*p == '\'') { memcpy(esc + o, "%27", 3); o += 3; } else esc[o++] = *p; }
    esc[o] = 0;
    char tmp[64]; snprintf(tmp, sizeof tmp, "/tmp/webrender_%d.bin", g_fetches++);
    snprintf(cmd, sizeof cmd, "curl -sL --compressed --max-time 20 -A 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36' -o %s -w '%%{url_effective}' '%s'", tmp, esc);
    FILE *p = popen(cmd, "r");
    if (!p) return NULL;
    char eff[4096] = {0};
    size_t n = fread(eff, 1, sizeof eff - 1, p);
    eff[n] = 0;
    pclose(p);
    if (final_url && cap) snprintf(final_url, cap, "%s", eff);
    unsigned char *b = read_file(tmp, len);
    remove(tmp);
    fprintf(stderr, "  fetch %s -> %zu bytes\n", url, b ? *len : 0);
    return b;
}

static const unsigned char *h_font(void *ctx, int face, size_t *len) {
    (void)ctx;
    static const char *names[WEB_FONT_COUNT] = {
        "IBMPlexSans-Regular.ttf", "IBMPlexSans-Bold.ttf", "IBMPlexMono-Regular.ttf", "IBMPlexMono-Bold.ttf", "Unifont.otf" };
    if (face < 0 || face >= WEB_FONT_COUNT) return NULL;
    if (!g_fonts[face]) {
        char path[512]; snprintf(path, sizeof path, "%s/%s", g_font_dir, names[face]);
        g_fonts[face] = read_file(path, &g_font_len[face]);
    }
    *len = g_font_len[face];
    return g_fonts[face];
}

/* Background requests, done at once with curl (the page sees them finish on its next step). */
#define NETS 64
static struct { int used, done; web_resp_t r; } g_net[NETS];
static int h_net_start(void *ctx, const web_req_t *q) {
    (void)ctx;
    int h = -1;
    for (int i = 0; i < NETS; i++) if (!g_net[i].used) { h = i; break; }
    if (h < 0) return 0;
    memset(&g_net[h], 0, sizeof g_net[h]);
    g_net[h].used = 1;
    char hf[64], bf[64], of[64], cmd[16384];
    snprintf(hf, sizeof hf, "/tmp/wr_h_%d", h); snprintf(bf, sizeof bf, "/tmp/wr_b_%d", h); snprintf(of, sizeof of, "/tmp/wr_o_%d", h);
    int o = snprintf(cmd, sizeof cmd, "curl -s --compressed --max-time 30 -A 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36' -L -D %s -o %s -w '%%{http_code} %%{url_effective}' -X '%s'", hf, of, q->method);
    if (q->referer) o += snprintf(cmd + o, sizeof cmd - o, " -e '%s'", q->referer);
    if (q->headers) {
        const char *p = q->headers;
        while (*p) {
            const char *e = strstr(p, "\r\n"); size_t n = e ? (size_t)(e - p) : strlen(p);
            if (n && !memchr(p, '\'', n)) o += snprintf(cmd + o, sizeof cmd - o, " -H '%.*s'", (int)n, p);
            p += n + (e ? 2 : 0);
        }
    }
    if (q->body) { FILE *b = fopen(bf, "wb"); if (b) { fwrite(q->body, 1, q->body_len, b); fclose(b); } o += snprintf(cmd + o, sizeof cmd - o, " --data-binary @%s", bf); }
    char esc[4096]; size_t k = 0;
    for (const char *p = q->url; *p && k + 4 < sizeof esc; p++) { if (*p == '\'') { memcpy(esc + k, "%27", 3); k += 3; } else esc[k++] = *p; }
    esc[k] = 0;
    snprintf(cmd + o, sizeof cmd - o, " '%s'", esc);
    FILE *p = popen(cmd, "r");
    char out[4200] = {0};
    if (p) { size_t n = fread(out, 1, sizeof out - 1, p); out[n] = 0; pclose(p); }
    int code = atoi(out); char *sp = strchr(out, ' ');
    g_net[h].r.status = code;
    if (sp) snprintf(g_net[h].r.final_url, sizeof g_net[h].r.final_url, "%s", sp + 1);
    size_t hl = 0; unsigned char *hd = read_file(hf, &hl);
    if (hd) {                                  /* the last response's headers only (after redirects) */
        char *last = (char *)hd, *s = (char *)hd;
        while ((s = strstr(s, "\r\n\r\nHTTP/"))) { last = s + 4; s += 4; }
        char *nl = strstr(last, "\r\n");
        g_net[h].r.headers = strdup(nl ? nl + 2 : "");
        for (char *c = g_net[h].r.headers; *c; c++) {
            if ((c == g_net[h].r.headers || c[-1] == '\n') && !strncasecmp(c, "content-type:", 13)) {
                const char *v = c + 13; while (*v == ' ') v++;
                size_t n = strcspn(v, "\r\n"); if (n > 127) n = 127;
                memcpy(g_net[h].r.content_type, v, n); g_net[h].r.content_type[n] = 0;
            }
        }
        free(hd);
    }
    g_net[h].r.body = read_file(of, &g_net[h].r.len);
    remove(hf); remove(bf); remove(of);
    fprintf(stderr, "  net %s %.160s -> %d, %zu bytes%s\n", q->method, q->url, code, g_net[h].r.len, q->body ? " (sent a body)" : "");
    g_net[h].done = 1;
    return h + 1;
}
static int h_net_poll(void *ctx, int h, web_resp_t *r) {
    (void)ctx; h--;
    if (h < 0 || h >= NETS || !g_net[h].used) return -1;
    *r = g_net[h].r; g_net[h].used = 0;
    return 1;
}
static void h_net_cancel(void *ctx, int h) { (void)ctx; h--; if (h >= 0 && h < NETS && g_net[h].used) { free(g_net[h].r.body); free(g_net[h].r.headers); g_net[h].used = 0; } }
static bool h_mse_play(void *ctx, int s, int kind, double start) {
    (void)ctx;
    fprintf(stderr, "[mse] play session %d (kind %d) from %.2f s: %d buffers, duration %.1f\n", s, kind, start, web_mse_buffers(s), web_mse_duration(s));
    for (int b = 0; b < web_mse_buffers(s); b++) {
        double r[16]; int n = web_mse_buffered(s, b, r, 8); int w = 0, hh = 0; bool v = 0, a = 0;
        web_mse_info(s, b, &w, &hh, &v, &a);
        fprintf(stderr, "[mse]  buffer %d: %s%s %dx%d, buffered:", b, v ? "video" : "", a ? "audio" : "", w, hh);
        for (int i = 0; i < n; i++) fprintf(stderr, " %.2f-%.2f", r[2 * i], r[2 * i + 1]);
        fprintf(stderr, "\n");
        /* what the player would read, for checking with ffprobe */
        char fn[64]; snprintf(fn, sizeof fn, "/tmp/mse_%d_%d.bin", s, b);
        FILE *f = fopen(fn, "wb");
        web_mse_cursor_t c; web_mse_cursor_at(&c, start);
        unsigned char tmp[65536]; int got, total = 0;
        while (f && (got = web_mse_read(s, b, &c, tmp, sizeof tmp)) > 0) { fwrite(tmp, 1, got, f); total += got; }
        if (f) fclose(f);
        fprintf(stderr, "[mse]  -> %s, %d bytes readable (last read %d)\n", fn, total, got);
    }
    return true;
}
static void h_media_ctl(void *ctx, int op, double v) { (void)ctx; fprintf(stderr, "[mse] control %d %.2f\n", op, v); }

static void h_log(void *ctx, const char *m) { (void)ctx; fprintf(stderr, "[web] %s\n", m); }

static uint64_t h_now(void *ctx) { (void)ctx; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void dump_line(const char *l) { puts(l); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: webrender <url|file> <out.png> [w] [vh] [maxh]\n"); return 1; }
    const char *src = argv[1], *out = argv[2];
    int w = argc > 3 ? atoi(argv[3]) : 1024, vh = argc > 4 ? atoi(argv[4]) : 768;
    int maxh = argc > 5 ? atoi(argv[5]) : 4000;
    const char *fd = getenv("WEB_FONT_DIR"); if (fd) g_font_dir = fd;
    web_platform_t p = { NULL, h_fetch, h_font, h_now, h_log };
    p.net_start = getenv("WEB_SYNCNET") ? NULL : h_net_start; p.net_poll = h_net_poll; p.net_cancel = h_net_cancel;
    p.mse_play = h_mse_play; p.media_ctl = h_media_ctl;
    web_init(&p);
    { extern bool web_mse_log; web_mse_log = true; }
    size_t len = 0;
    char final_url[4096];
    unsigned char *html;
    double t0 = now();
    if (strncmp(src, "http", 4) == 0) { html = h_fetch(NULL, src, &len, final_url, sizeof final_url); }
    else { html = read_file(src, &len); snprintf(final_url, sizeof final_url, "file://%s", src); }
    if (!html) { fprintf(stderr, "cannot load %s\n", src); return 1; }
    double t1 = now();
    web_page_t *pg = web_page_load_ex(final_url, (const char *)html, len, w, vh, getenv("WEB_NOJS") ? WEB_LOAD_NO_SCRIPTS : 0);
    double t2 = now();
    int pending = web_page_load_images(pg, 0);
    double t3 = now();
    web_page_relayout_if_needed(pg, w, vh);
    double t4 = now();
    /* WEB_ACTIONS="click:x,y;type:text;key:enter|tab|esc|bs" (document coords) */
    if (getenv("WEB_PRE_EVAL")) { static char res[65536]; web_page_eval(pg, getenv("WEB_PRE_EVAL"), res, sizeof res); fprintf(stderr, "pre-eval: %s\n", res); }
    const char *acts = getenv("WEB_ACTIONS");
    while (acts && *acts) {
        const char *end = strchr(acts, ';');
        size_t n = end ? (size_t)(end - acts) : strlen(acts);
        char a[512]; snprintf(a, sizeof a, "%.*s", (int)(n < 511 ? n : 511), acts);
        char nav[2048] = "";
        int r = WEB_ACT_NONE;
        if (!strncmp(a, "click:", 6)) { int x = 0, y = 0; sscanf(a + 6, "%d,%d", &x, &y); r = web_page_click(pg, x, y, nav, sizeof nav); }
        else if (!strncmp(a, "type:", 5)) { for (const char *p = a + 5; *p; p++) r = web_page_key(pg, (unsigned char)*p, nav, sizeof nav); }
        else if (!strcmp(a, "key:enter")) r = web_page_key(pg, WEB_KEY_ENTER, nav, sizeof nav);
        else if (!strcmp(a, "key:tab")) r = web_page_key(pg, WEB_KEY_TAB, nav, sizeof nav);
        else if (!strcmp(a, "key:esc")) r = web_page_key(pg, WEB_KEY_ESCAPE, nav, sizeof nav);
        else if (!strcmp(a, "key:bs")) r = web_page_key(pg, WEB_KEY_BACKSPACE, nav, sizeof nav);
        else if (!strncmp(a, "wait:", 5)) {
            int ms = atoi(a + 5);
            uint64_t end_t = h_now(NULL) + (uint64_t)ms;
            while (h_now(NULL) < end_t) {
                struct timespec ts = { 0, 10000000 };
                nanosleep(&ts, NULL);
                if (web_page_step(pg)) r = WEB_ACT_REPAINT;
            }
        }
        else if (!strcmp(a, "step")) {
            if (web_page_step(pg)) r = WEB_ACT_REPAINT;
        }
        fprintf(stderr, "action %s -> %s%s%s\n", a, r == WEB_ACT_NAVIGATE ? "NAVIGATE " : r == WEB_ACT_REPAINT ? "repaint" : "none",
                r == WEB_ACT_NAVIGATE ? nav : "", web_page_focused(pg) ? " [focused]" : "");
        acts = end ? end + 1 : NULL;
    }
    for (int k = 0; k < 8; k++) {           /* WEB_EVAL, WEB_EVAL1..7: print what a script expression gives */
        char name[16]; snprintf(name, sizeof name, k ? "WEB_EVAL%d" : "WEB_EVAL", k);
        const char *ev = getenv(name);
        if (!ev) continue;
        static char res[65536]; web_page_eval(pg, ev, res, sizeof res);
        printf("eval %s: %s\n", name, res);
    }
    fprintf(stderr, "js heap: %zu KB\n", web_page_js_bytes(pg) / 1024);
    if (getenv("WEB_DUMP")) web_page_dump(pg, dump_line);
    int H = web_page_height(pg);
    int h = H < maxh ? H : maxh;
    if (h < 1) h = 1;
    uint32_t *px = malloc((size_t)w * h * 4);
    web_page_paint(pg, px, w, h, w, 0, 0);
    double t5 = now();
    /* ARGB -> RGBA bytes */
    unsigned char *rgb = malloc((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t c = px[i]; rgb[i*3] = c >> 16; rgb[i*3+1] = c >> 8; rgb[i*3+2] = c; }
    stbi_write_png(out, w, h, 3, rgb, w * 3);
    fprintf(stderr, "blocked: %d tracker/ad requests\n", web_page_blocked(pg));
    fprintf(stderr, "title: %s\ndoc %dx%d  fetch %.0fms  load+layout %.0fms  images %.0fms (%d pending)  relayout %.0fms  paint %.0fms\n",
            web_page_title(pg), web_page_width(pg), H, (t1-t0)*1e3, (t2-t1)*1e3, (t3-t2)*1e3, pending, (t4-t3)*1e3, (t5-t4)*1e3);
    web_page_free(pg);
    free(px); free(rgb); free(html);
    return 0;
}
