/* tests/host/pulse_host.c -- the sound server on a real socket, for real programs on a PC
 * (qa/linux/pulsehost.sh). A voice plays in real time into nowhere; what it was given
 * goes to OUT.N.raw (i16). On stderr: open/close/stop with times. */
#define _GNU_SOURCE
#include "../../kernel/linux/pulse.h"
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
static struct { bool used; u32 rate, ch; double end; FILE *f; } v[32]; static int nv; static const char *out;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double t0;
static i64 o_send(void *io, const u8 *b, u32 n) { ssize_t k = send(*(int *)io, b, n, MSG_DONTWAIT | MSG_NOSIGNAL); return k >= 0 ? k : errno == EAGAIN ? 0 : -1; }
static int o_open(const char *n, u32 r, u32 c) { int i = nv++; if (i >= 32) return -1; char p[256]; snprintf(p, sizeof p, "%s.%d.raw", out, i); v[i].f = fopen(p, "wb"); v[i].rate = r; v[i].ch = c; v[i].end = now(); fprintf(stderr, "%6.0f open %d \"%s\" %u Hz %u ch\n", now() - t0, i, n, r, c); return i; }
static u32 o_write(int i, const i16 *p, u32 f) { double t = now(); if (v[i].end < t) { if (v[i].used) fprintf(stderr, "%6.0f gap %.0f ms\n", t - t0, t - v[i].end); v[i].end = t; } v[i].used = true; v[i].end += f * 1000.0 / v[i].rate; fwrite(p, 2 * v[i].ch, f, v[i].f); return f; }
static u32 o_q(int i) { double d = v[i].end - now(); return d > 0 ? (u32)d : 0; }
static void o_stop(int i) { fprintf(stderr, "%6.0f stop %d\n", now() - t0, i); v[i].end = now(); }
static void o_close(int i) { fprintf(stderr, "%6.0f close %d\n", now() - t0, i); fclose(v[i].f); v[i].f = 0; }
static void o_level(int i, u32 p, bool m) { fprintf(stderr, "%6.0f level %d %u%s\n", now() - t0, i, p, m ? " muted" : ""); }
static u32 o_master(bool *m) { *m = false; return 70; }
static u64 o_now(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (u64)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
static const pl_ops_t OPS = { o_send, o_open, o_write, o_q, o_q, o_stop, o_close, o_level, o_master, o_now };
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    out = argv[2]; t0 = now(); pl_init(&OPS); setvbuf(stderr, 0, _IOLBF, 0);
    int l = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; strcpy(a.sun_path, argv[1]); unlink(argv[1]);
    if (bind(l, (void *)&a, sizeof a) || listen(l, 8)) return 3;
    static int fd[16]; static pl_client_t *c[16]; static u8 b[32768];
    for (;;) {
        usleep(4000);
        for (int i = 0; i < 16; i++) {
            if (!c[i]) { if ((fd[i] = accept4(l, 0, 0, SOCK_NONBLOCK)) < 0) continue; c[i] = pl_client_new(&fd[i]); }
            ssize_t n; while ((n = read(fd[i], b, sizeof b)) > 0) pl_client_input(c[i], b, (u32)n);
            pl_client_run(c[i]);
            if (!n || pl_client_dead(c[i])) { if (pl_client_dead(c[i]) && n) fprintf(stderr, "THROWN OUT\n"); pl_client_free(c[i]); c[i] = 0; close(fd[i]); }
        }
    }
}
