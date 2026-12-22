/* tests/host/wl_host.c -- the compositor core on a real Unix socket, so that
 * real programs can try it on a PC: qa/linux/wlhost.sh. Windows are put on a
 * 1024x768 picture, a script (stdin) moves the mouse, types, takes pictures.
 *
 *   wait MS | move X Y | down [B] | up [B] | click X Y [B] | wheel N | key CODE | chord MODS CODE
 *   type TEXT | size W H | close | clip TEXT | clipis TEXT | shot FILE | windows N | popups N | title TEXT
 *   sized W H | cursor KIND | alive
 * The last ones are checks: the exit code is the number that failed. */
#define _GNU_SOURCE
#include "wl_core.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { W = 1024, H = 768, MAXW = 16 };
static u32 s_px[W * H];
static struct { wl_top_t *t; i32 x, y; bool full; } s_win[MAXW]; static int s_nwin;
static struct { int fd; wl_client_t *c; bool left; } s_cl[16]; static int s_ncl;
static char s_clip[65536]; static int s_take = -1; static u32 s_taken; static char s_got[65536];
static i32 s_mx, s_my; static int s_failed, s_frames; static u32 s_buttons;
#define FD(p) ((int)(intptr_t)(p)-1)
#define PT(f) ((void *)(intptr_t)((f) + 1))
static u32 now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u32)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }

static i64 o_send(void *io, const u8 *b, u32 n, void **fds, u32 nfds) {
    struct iovec v = { (void *)b, n }; char cb[CMSG_SPACE(64 * sizeof(int))];
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
    if (nfds) { m.msg_control = cb; m.msg_controllen = CMSG_SPACE(nfds * sizeof(int)); struct cmsghdr *c = CMSG_FIRSTHDR(&m); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(nfds * sizeof(int)); for (u32 i = 0; i < nfds; i++) ((int *)CMSG_DATA(c))[i] = FD(fds[i]); }
    ssize_t r = sendmsg((int)(intptr_t)io, &m, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (r < 0 && errno != EAGAIN) for (int i = 0; i < s_ncl; i++) if (s_cl[i].fd == (int)(intptr_t)io) s_cl[i].left = true;
    return r >= 0 ? r : errno == EAGAIN ? 0 : -1;
}
static void o_drop(void *fd) { close(FD(fd)); }
static i64 o_size(void *fd) { struct stat s; return fstat(FD(fd), &s) || !S_ISREG(s.st_mode) ? -1 : s.st_size; }
static bool o_read(void *fd, u64 off, void *to, u32 n) { return pread(FD(fd), to, n, (off_t)off) == (ssize_t)n; }
static void *o_text(const char *s, u32 n) { int f = memfd_create("text", 0); if (write(f, s, n) != (ssize_t)n) return 0; return PT(f); }
static void *o_take(void) { int p[2]; if (pipe2(p, O_CLOEXEC)) return 0; if (s_take >= 0) close(s_take); s_take = p[0]; s_taken = 0; fcntl(p[0], F_SETFL, O_NONBLOCK); return PT(p[1]); }
static void o_give(void *fd) { if (write(FD(fd), s_clip, strlen(s_clip)) < 0) perror("give"); close(FD(fd)); }
static void o_say(void *fd, const char *s, u32 n) { if (write(FD(fd), s, n) < 0) perror("say"); close(FD(fd)); }
static int win_of(const wl_top_t *t) { for (int i = 0; i < s_nwin; i++) if (s_win[i].t == t) return i; return -1; }
static u32 states(int i) { return (i == s_nwin - 1 ? WL_ST_ACTIVE : 0) | (s_win[i].full ? WL_ST_MAX : 0); }
static void place(int i) { wl_view_t v; wl_top_view(s_win[i].t, &v); s_win[i].x = s_win[i].full ? 0 : (W - v.w) / 2; s_win[i].y = s_win[i].full ? 0 : (H - v.h) / 2; }
static void focus(void) { for (int i = 0; i < s_nwin; i++) { wl_view_t v; wl_top_view(s_win[i].t, &v); wl_top_configure(s_win[i].t, s_win[i].full ? W : v.w, s_win[i].full ? H : v.h, states(i)); } wl_kbd_focus(s_nwin ? s_win[s_nwin - 1].t : 0); }
static void o_new(wl_top_t *t) { wl_view_t v; wl_top_view(t, &v); printf("window \"%s\" (%s) %dx%d min %dx%d\n", t->title, t->app_id, v.w, v.h, t->min_w, t->min_h); if (s_nwin == MAXW) return; s_win[s_nwin].t = t; s_win[s_nwin].full = false; place(s_nwin++); focus(); }
static void o_gone(wl_top_t *t) { printf("window gone \"%s\"\n", t->title); int i = win_of(t); if (i < 0) return; for (s_nwin--; i < s_nwin; i++) s_win[i] = s_win[i + 1]; focus(); }
static void o_changed(wl_top_t *t, u32 ch) {
    int i = win_of(t); if (i < 0) return;
    if (ch & ~(WL_CH_PICTURE | WL_CH_SIZE)) printf("window asks %x\n", ch);
    if (ch & WL_CH_MAX) { s_win[i].full = true; focus(); }
    if (ch & WL_CH_UNMAX) { s_win[i].full = false; wl_top_configure(t, 0, 0, states(i)); }
    if (ch & WL_CH_SIZE) place(i);
}
static void o_bounds(wl_top_t *t, wl_rect_t *r) { int i = win_of(t); *r = (wl_rect_t){ i < 0 ? 0 : -s_win[i].x, i < 0 ? 0 : -s_win[i].y, W, H }; }
static void o_pops(void) {}
static const wl_ops_t OPS = { o_send, o_drop, o_size, o_read, o_text, o_take, o_give, o_new, o_gone, o_changed, o_bounds, o_pops, 0, o_say };

static void blit(const wl_view_t *v, i32 x, i32 y) {
    for (i32 r = 0; r < v->h; r++) for (i32 c = 0; c < v->w; c++) {
        i32 X = x + c, Y = y + r; if (X < 0 || Y < 0 || X >= W || Y >= H) continue;
        u32 s = v->px[(u64)r * v->stride + c], a = v->opaque ? 255 : s >> 24, d = s_px[Y * W + X], o = 0;
        for (int k = 0; k < 24; k += 8) { u32 q = (s >> k & 255) + (d >> k & 255) * (255 - a) / 255; o |= (q > 255 ? 255 : q) << k; }
        s_px[Y * W + X] = o;
    }
}
static void show(void) {
    for (int i = 0; i < W * H; i++) s_px[i] = 0x35607f;
    wl_view_t v; wl_rect_t r;
    for (int i = 0; i < s_nwin; i++) if (wl_top_view(s_win[i].t, &v)) blit(&v, s_win[i].x, s_win[i].y);
    for (u32 i = 0; i < wl_popup_count(); i++) { wl_top_t *t = wl_popup_get(i, &r, &v); int k = t ? win_of(t) : -1; if (k >= 0) blit(&v, s_win[k].x + r.x, s_win[k].y + r.y); }
    i32 hx, hy; u32 sh; if (wl_cursor(&v, &hx, &hy, &sh) == 2) blit(&v, s_mx - hx, s_my - hy);
    for (int i = 0; i < s_nwin; i++) wl_top_frame(s_win[i].t, now());
    s_frames++;
}
static void put32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *t, const u8 *d, u32 n) {
    u8 b[4]; put32(b, n); fwrite(b, 1, 4, f); fwrite(t, 1, 4, f); fwrite(d, 1, n, f);
    u32 c = ~0u; for (u32 i = 0; i < n + 4; i++) { c ^= i < 4 ? (u8)t[i] : d[i - 4]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); }
    put32(b, ~c); fwrite(b, 1, 4, f);
}
static void png(const char *path) {
    u32 row = 1 + W * 3, raw = row * H, n = 0; u8 *r = malloc(raw), *z = malloc(raw + raw / 60000 * 5 + 64), h[13] = { 0 };
    for (int y = 0; y < H; y++) { u8 *p = r + (u32)y * row; *p++ = 0; for (int x = 0; x < W; x++) { u32 v = s_px[y * W + x]; *p++ = v >> 16; *p++ = v >> 8; *p++ = v; } }
    z[n++] = 0x78; z[n++] = 1;
    for (u32 at = 0; at < raw;) { u32 k = raw - at < 60000 ? raw - at : 60000; z[n++] = at + k == raw; z[n++] = k; z[n++] = k >> 8; z[n++] = ~k; z[n++] = ~k >> 8; memcpy(z + n, r + at, k); n += k; at += k; }
    u32 a = 1, b = 0; for (u32 i = 0; i < raw; i++) { a = (a + r[i]) % 65521; b = (b + a) % 65521; }
    put32(z + n, b << 16 | a); n += 4; put32(h, W); put32(h + 4, H); h[8] = 8; h[9] = 2;
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); return; }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f); chunk(f, "IHDR", h, 13); chunk(f, "IDAT", z, n); chunk(f, "IEND", z, 0); fclose(f); free(r); free(z);
}

static void run(int ls, u32 ms) {
    u32 end = now() + ms, last = 0;
    do {
        struct pollfd p[17] = { { .fd = ls, .events = POLLIN } };
        for (int i = 0; i < s_ncl; i++) p[i + 1] = (struct pollfd){ .fd = s_cl[i].fd, .events = (short)(POLLIN | (wl_client_waiting(s_cl[i].c) ? POLLOUT : 0)) };
        int n = s_ncl; poll(p, (nfds_t)n + 1, 5);
        if (p[0].revents && s_ncl < 16) { int f = accept(ls, 0, 0); if (f >= 0) { s_cl[s_ncl].fd = f; s_cl[s_ncl].left = false; s_cl[s_ncl++].c = wl_client_new((void *)(intptr_t)f); printf("client\n"); } }
        for (int i = n - 1; i >= 0; i--) {
            bool end_ = false;
            if (p[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) {
                static u8 b[65536]; char cb[CMSG_SPACE(64 * sizeof(int))]; struct iovec v = { b, sizeof b }; void *fds[64]; u32 k = 0;
                struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
                ssize_t r = recvmsg(s_cl[i].fd, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
                if (r > 0) for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) for (u32 q = 0; q < (c->cmsg_len - CMSG_LEN(0)) / sizeof(int); q++) fds[k++] = PT(((int *)CMSG_DATA(c))[q]);
                if (r > 0) wl_client_input(s_cl[i].c, b, (u32)r, fds, k); else if (r == 0 || errno != EAGAIN) end_ = true;
            }
            bool out = wl_client_dead(s_cl[i].c) && !s_cl[i].left;   /* a failed write is only: it left */
            wl_client_flush(s_cl[i].c);
            if (end_ || wl_client_dead(s_cl[i].c)) { printf("client ends (%s)\n", !out ? "it left" : "thrown out"); if (out) s_failed++; wl_client_free(s_cl[i].c); close(s_cl[i].fd); s_cl[i] = s_cl[--s_ncl]; }
        }
        if (s_take >= 0) { ssize_t r = read(s_take, s_got + s_taken, sizeof s_got - 1 - s_taken); if (r > 0) s_taken += (u32)r; else if (r == 0) { s_got[s_taken] = 0; close(s_take); s_take = -1; } }
        if (now() - last >= 16) { last = now(); show(); }
        for (int i = 0; i < s_ncl; i++) wl_client_flush(s_cl[i].c);
        fflush(stdout);
    } while ((i32)(end - now()) > 0);
}
static void mouse(i32 x, i32 y) {
    s_mx = x; s_my = y; int k = -1;
    if (s_buttons) { wl_view_t v; (void)v; k = s_nwin - 1; }
    for (int i = s_nwin - 1; k < 0 && i >= 0; i--) { wl_view_t v; wl_top_view(s_win[i].t, &v); i32 a = x - s_win[i].x, b = y - s_win[i].y; if ((a >= 0 && b >= 0 && a < v.w && b < v.h) || wl_popup_hit(s_win[i].t, a, b)) k = i; }
    if (k >= 0) wl_pointer_move(s_win[k].t, x - s_win[k].x, y - s_win[k].y, now()); else wl_pointer_move(0, 0, 0, now());
}
static void button(u32 b, bool down) {
    if (down && wl_popup_grab()) { bool in = false; for (int i = 0; i < s_nwin; i++) in |= wl_popup_hit(s_win[i].t, s_mx - s_win[i].x, s_my - s_win[i].y); if (!in) { wl_popup_dismiss(); mouse(s_mx, s_my); } }
    if (down) s_buttons |= 1u << b; else s_buttons &= ~(1u << b);
    wl_pointer_button(0x110 + b, down, now());
}
static void key(u32 c) { wl_key(c, true, now()); wl_key(c, false, now()); }
static void typed(char ch) {
    static const char *const R[] = { "1234567890-=", "qwertyuiop[]", "asdfghjkl;'", "zxcvbnm,./" }; static const u8 at[] = { 2, 16, 30, 44 };
    bool up = ch >= 'A' && ch <= 'Z'; if (up) ch += 32;
    u32 code = ch == ' ' ? 57 : ch == '\n' ? 28 : 0; for (int r = 0; r < 4; r++) { const char *p = strchr(R[r], ch); if (p && ch) code = at[r] + (u32)(p - R[r]); }
    if (up) wl_mods(1, 0);
    key(code);
    if (up) wl_mods(0, 0);
}
static void check(bool ok, const char *what) { printf("%s: %s\n", ok ? "ok" : "FAIL", what); if (!ok) s_failed++; }

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "wayland-0";
    int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", path); unlink(path);
    if (bind(ls, (void *)&a, sizeof a) || listen(ls, 8)) { perror(path); return 99; }
    wl_init(&OPS, W, H);
    char line[1024], cmd[32];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0; int x = 0, y = 0, z = 0, off = 0; if (sscanf(line, "%31s %n", cmd, &off) < 1 || *cmd == '#') continue;
        char *arg = line + off; int n = sscanf(arg, "%d %d %d", &x, &y, &z); wl_top_t *t = s_nwin ? s_win[s_nwin - 1].t : 0; wl_view_t v = { 0 }; if (t) wl_top_view(t, &v);
#define IS(s) (!strcmp(cmd, s))
        if (IS("wait")) run(ls, (u32)x);
        else if (IS("until")) { for (int i = 0; i < 100 && s_nwin < x; i++) run(ls, 50); run(ls, 200); }
        else if (IS("move")) { mouse(x, y); run(ls, 60); }
        else if (IS("down")) { button((u32)x, true); run(ls, 40); } else if (IS("up")) { button((u32)x, false); run(ls, 80); }
        else if (IS("click")) { mouse(x, y); run(ls, 60); button(n > 2 ? (u32)z : 0, true); run(ls, 40); button(n > 2 ? (u32)z : 0, false); run(ls, 250); }
        else if (IS("wheel")) { wl_pointer_wheel(x, false, now()); run(ls, 150); }
        else if (IS("key")) { key((u32)x); run(ls, 120); } else if (IS("chord")) { wl_mods((u32)x, 0); key((u32)y); wl_mods(0, 0); run(ls, 200); }
        else if (IS("type")) { for (char *c = arg; *c; c++) { typed(*c); run(ls, 10); } run(ls, 150); }
        else if (IS("size")) { if (t) wl_top_configure(t, x, y, WL_ST_ACTIVE); run(ls, 400); }
        else if (IS("close")) { if (t) wl_top_close(t); run(ls, 500); }
        else if (IS("clip")) { snprintf(s_clip, sizeof s_clip, "%s", arg); wl_clip_changed(true); run(ls, 50); }
        else if (IS("dragin")) { snprintf(s_clip, sizeof s_clip, "file://%s\r\n", arg); wl_drag_begin(true, s_clip, (u32)strlen(s_clip)); }     /* dragin PATH | dragto X Y | dragwant 0/1 | dropit 0/1 */
        else if (IS("dragto")) { int k = -1; for (int i = 0; i < s_nwin; i++) { wl_view_t q; wl_top_view(s_win[i].t, &q); if (x >= s_win[i].x && y >= s_win[i].y && x < s_win[i].x + q.w && y < s_win[i].y + q.h) k = i; } wl_drag_move(k < 0 ? 0 : s_win[k].t, k < 0 ? 0 : x - s_win[k].x, k < 0 ? 0 : y - s_win[k].y, now()); run(ls, 150); }
        else if (IS("dragwant")) check(wl_drag_wanted() == (x != 0), line);
        else if (IS("dropit")) { wl_drag_end(x != 0); run(ls, 400); }
        else if (IS("shot")) { show(); png(arg); }
        else if (IS("clipis")) { check(!strcmp(s_got, arg), line); if (strcmp(s_got, arg)) printf("  it is \"%s\"\n", s_got); }
        else if (IS("windows")) check(s_nwin == x, line); else if (IS("popups")) check((int)wl_popup_count() == x, line);
        else if (IS("title")) check(t && !strcmp(t->title, arg), line); else if (IS("sized")) { check(v.w == x && v.h == y, line); if (v.w != x || v.h != y) printf("  it is %dx%d\n", v.w, v.h); }
        else if (IS("cursor")) { i32 hx, hy; u32 s, k = wl_cursor(&v, &hx, &hy, &s); check((int)k == x, line); if ((int)k != x) printf("  it is %u\n", k); }
        else if (IS("clients")) check(s_ncl == x, line);
        else check(false, line);
    }
    printf("%d frames, %d failed\n", s_frames, s_failed);
    return s_failed;
}
