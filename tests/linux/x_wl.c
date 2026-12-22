/* A Wayland client without libraries, for qa/linux: every byte it sends is
 * written here, so it can also misbehave.
 *   x_wl pattern   a 300x200 window in four colours; prints what it is told; ends when closed (exit 0)
 *   x_wl die       a window with a menu open and a cursor, then gone without a word
 *   x_wl shrink    its picture's file is cut short after the pool was made
 *   x_wl flood     asks and asks and never reads
 *   x_wl hang      a window that stops listening
 *   x_wl many      thirty windows, then they go one by one
 *   x_wl commits   shows a new picture again and again without waiting
 *   x_wl badfd     a pipe where a file should be */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
typedef uint32_t u32;
static int s; static u32 next_id = 3;
static u32 comp, shm, wm, seat;
static const char *mode;
static void fail(const char *w) { printf("FAIL %s: %s\n", w, strerror(errno)); fflush(stdout); _exit(1); }
static void sendn(const u32 *m, u32 words, int fd) {
    struct iovec v = { (void *)m, words * 4 }; char cb[CMSG_SPACE(4)]; struct msghdr h = { .msg_iov = &v, .msg_iovlen = 1 };
    if (fd >= 0) { h.msg_control = cb; h.msg_controllen = sizeof cb; struct cmsghdr *c = CMSG_FIRSTHDR(&h); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(4); memcpy(CMSG_DATA(c), &fd, 4); }
    if (sendmsg(s, &h, MSG_NOSIGNAL) != (ssize_t)words * 4) { if (!strcmp(mode, "flood")) { printf("cut off\n"); fflush(stdout); _exit(0); } fail("send"); }
}
#define REQ(id, op, ...) do { u32 a_[] = { id, 0, ##__VA_ARGS__ }; a_[1] = (u32)sizeof a_ << 16 | (op); sendn(a_, sizeof a_ / 4, -1); } while (0)
static u32 bind_(u32 name, const char *iface, u32 ver) {
    u32 m[32] = { 2, 0, name, (u32)strlen(iface) + 1 }, n = 4 + (m[3] + 3) / 4; strcpy((char *)&m[4], iface);
    m[n++] = ver; m[n++] = next_id; m[1] = n * 4 << 16; sendn(m, n, -1); return next_id++;
}
typedef struct { u32 surf, xs, top, w, h, buf, ack; bool up; } win_t;
static win_t W[32]; static u32 nw, pool; static int pfd; static u32 *px; static u32 psize = 16u << 20;
static u32 kbd, ptr, serial; static bool closed; static int frames, keys, buttons;
static void draw(win_t *w) {
    if (w->up && !strcmp(mode, "shrink")) return;          /* its memory is gone */
    u32 at = 0, W_ = w->w, H = w->h; if (W_ * H * 4 > psize) return;
    for (u32 y = 0; y < H; y++) for (u32 x = 0; x < W_; x++) px[at + y * W_ + x] = 0xFF000000u | (y < H / 2 ? x < W_ / 2 ? 0xE01020 : 0x10C040 : x < W_ / 2 ? 0x2040E0 : 0xE0C020);
    if (w->buf) REQ(w->buf, 0);
    w->buf = next_id++; REQ(pool, 0, w->buf, 0, W_, H, W_ * 4, 0);
    REQ(w->surf, 1, w->buf, 0, 0); REQ(w->surf, 2, 0, 0, W_, H); REQ(w->surf, 3, next_id); next_id++; REQ(w->surf, 6);
}
static win_t *open_(u32 w, u32 h) {
    win_t *q = &W[nw++]; q->w = w; q->h = h; q->surf = next_id++; REQ(comp, 0, q->surf);
    q->xs = next_id++; REQ(wm, 2, q->xs, q->surf); q->top = next_id++; REQ(q->xs, 1, q->top);
    u32 t[6] = { q->top, 0, 5 }; strcpy((char *)&t[3], "x_wl"); t[1] = 20u << 16 | 2; sendn(t, 5, -1); t[1] = 20u << 16 | 3; sendn(t, 5, -1);
    REQ(q->surf, 6); return q;
}
static void hand(u32 ser) {                  /* a pointer of its own: a 24x24 square, its point in the middle */
    static u32 cs; u32 at = psize / 4 - 24 * 24, b = next_id++;
    for (u32 i = 0; i < 24 * 24; i++) px[at + i] = 0xFFF010F0u;
    if (!cs) { cs = b; REQ(comp, 0, cs); b = next_id++; }
    REQ(pool, 0, b, at * 4, 24, 24, 96, 0); REQ(ptr, 0, ser, cs, 12, 12); REQ(cs, 1, b, 0, 0); REQ(cs, 2, 0, 0, 24, 24); REQ(cs, 6);
}
static void event(u32 id, u32 op, u32 *a, u32 n) {
    static u32 cw, ch;
    if (id == 1 && op == 0) { printf("error on %u code %u: %s\n", a[0], a[1], (char *)&a[3]); fflush(stdout); _exit(strcmp(mode, "badfd") ? 2 : 0); }
    if (id == 2 && op == 0) {
        const char *i = (char *)&a[2];
        if (!strcmp(i, "wl_compositor")) comp = bind_(a[0], i, 4); else if (!strcmp(i, "wl_shm")) shm = bind_(a[0], i, 1);
        else if (!strcmp(i, "xdg_wm_base")) wm = bind_(a[0], i, 2); else if (!strcmp(i, "wl_seat")) seat = bind_(a[0], i, 5);
    }
    if (id == wm && op == 0) REQ(wm, 3, a[0]);
    if (ptr && id == ptr) { if (op == 0) { serial = a[0]; printf("pointer in %d,%d\n", (int)a[2] >> 8, (int)a[3] >> 8); } if (op == 0 && !strcmp(mode, "cursor")) hand(a[0]); if (op == 1) printf("pointer out\n"); if (op == 3) { buttons++; serial = a[0]; printf("button %x %s\n", a[2], a[3] ? "down" : "up"); } if (op == 4 && a[1] == 0) printf("wheel %d\n", (int)a[2] / 2560); }
    if (kbd && id == kbd) { if (op == 1) printf("keyboard in\n"); if (op == 2) printf("keyboard out\n"); if (op == 3) { keys++; printf("key %u %s\n", a[2], a[3] ? "down" : "up"); } if (op == 4 && a[1]) printf("mods %x\n", a[1]); }
    for (u32 i = 0; i < nw; i++) {
        if (id == W[i].top && op == 0) { cw = a[0]; ch = a[1]; u32 st = 0; for (u32 k = 0; k < a[2] / 4; k++) st |= 1u << a[3 + k]; printf("configure %ux%u%s%s%s\n", cw, ch, st & 2 ? " max" : "", st & 4 ? " full" : "", st & 16 ? " active" : ""); }
        if (id == W[i].top && op == 1) { printf("close\n"); closed = true; }
        if (id == W[i].xs && op == 0) { REQ(W[i].xs, 4, a[0]); if (cw && ch) { W[i].w = cw; W[i].h = ch; } draw(&W[i]); W[i].up = true; }
    }
    (void)n; fflush(stdout);
}
static bool pump(int ms) {                  /* false: nothing came for ms */
    static u32 b[16384]; static u32 have;
    struct pollfd p = { s, POLLIN, 0 }; if (poll(&p, 1, ms) <= 0) return false;
    char cb[256]; struct iovec v = { (char *)b + have, sizeof b - have }; struct msghdr h = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
    ssize_t r = recvmsg(s, &h, MSG_CMSG_CLOEXEC); if (r <= 0) { printf("connection over\n"); fflush(stdout); _exit(3); }
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&h); c; c = CMSG_NXTHDR(&h, c)) if (c->cmsg_type == SCM_RIGHTS) for (u32 i = 0; i < (c->cmsg_len - CMSG_LEN(0)) / 4; i++) close(((int *)CMSG_DATA(c))[i]);
    have += (u32)r; u32 at = 0;
    while (have - at >= 8) { u32 *m = b + at / 4, len = m[1] >> 16; if (len < 8 || have - at < len) break; if (m[0] < next_id || m[0] >= 0xff000000u) event(m[0], m[1] & 0xffff, m + 2, len / 4 - 2); at += len; }
    memmove(b, (char *)b + at, have - at); have -= at; return true;
}
static void go(int ms) { struct timespec t0, t; clock_gettime(CLOCK_MONOTONIC, &t0); for (;;) { clock_gettime(CLOCK_MONOTONIC, &t); int left = ms - (int)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000); if (left <= 0 || closed) return; pump(left); } }
int main(int argc, char **argv) {
    mode = argc > 1 ? argv[1] : "pattern";
    const char *dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY"); struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s/%s", dir ? dir : "/run/user/0", disp ? disp : "wayland-0");
    s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (connect(s, (void *)&a, sizeof a)) fail("connect");
    REQ(1, 1, 2); while (!comp || !shm || !wm || !seat) if (!pump(3000)) fail("globals");
    pfd = memfd_create("pool", 0); if (pfd < 0 || ftruncate(pfd, psize)) fail("memfd");
    px = mmap(0, psize, PROT_READ | PROT_WRITE, MAP_SHARED, pfd, 0); if (px == MAP_FAILED) fail("mmap");
    ptr = next_id++; REQ(seat, 0, ptr); kbd = next_id++; REQ(seat, 1, kbd);
    { int f = pfd, pp[2]; if (!strcmp(mode, "badfd")) { if (pipe(pp)) fail("pipe"); f = pp[0]; } pool = next_id++; u32 m[4] = { shm, 16u << 16, pool, psize }; sendn(m, 4, f); }
    if (!strcmp(mode, "many")) { for (int i = 0; i < 30; i++) open_(300, 200); go(1500); for (u32 i = 0; i < nw && !closed; i++) { REQ(W[i].top, 0); REQ(W[i].xs, 0); REQ(W[i].surf, 0); go(20); } printf("many done\n"); return 0; }
    bool large = !strcmp(mode, "commits"); win_t *w = open_(large ? 1900 : 300, large ? 1000 : 200);
    if (!strcmp(mode, "shrink")) { while (!w->up) if (!pump(3000)) fail("configure"); for (int i = 0; i < 20; i++) { if (ftruncate(pfd, i & 1 ? 0 : 8192)) fail("cut"); REQ(w->surf, 1, w->buf, 0, 0); REQ(w->surf, 2, 0, 0, 300, 200); REQ(w->surf, 6); go(20); } printf("shrunk\n"); return 0; }
    if (!strcmp(mode, "flood")) { go(300); for (long i = 0; i < 20000000; i++) { REQ(1, 0, next_id); next_id++; } printf("FAIL never cut off\n"); return 1; }
    if (!strcmp(mode, "commits")) { while (!w->up) if (!pump(3000)) fail("configure"); for (long i = 0; i < 20000; i++) { REQ(w->surf, 1, w->buf, 0, 0); REQ(w->surf, 2, 0, 0, 1900, 1000); REQ(w->surf, 6); if (!(i % 16)) while (pump(0)) { } } printf("commits done\n"); return 0; }
    if (!strcmp(mode, "hang")) { go(400); printf("hanging\n"); fflush(stdout); for (;;) pause(); }
    if (!strcmp(mode, "die")) {
        go(300); u32 pos = next_id++; REQ(wm, 1, pos); REQ(pos, 1, 120, 90); REQ(pos, 2, 50, 50, 1, 1);
        u32 ps = next_id++; REQ(comp, 0, ps); u32 px_ = next_id++; REQ(wm, 2, px_, ps); u32 pp = next_id++; REQ(px_, 2, pp, w->xs, pos); REQ(pp, 1, seat, serial); REQ(ps, 6); go(100);
        printf("dying\n"); fflush(stdout); _exit(7);
    }
    go(60000); (void)frames;
    printf("%d keys, %d buttons\n", keys, buttons); return closed ? 0 : 4;
}
