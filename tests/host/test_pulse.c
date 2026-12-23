/* The sound server's own arithmetic, a hand-made client, and nonsense (kernel/linux/pulse.c).
 * Real programs against it: qa/linux/pulsehost.sh. */
#include <stdlib.h>
#include "../../kernel/linux/pulse.h"
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static u8 got[1 << 20]; static u32 ngot; static i16 heard[1 << 20]; static u32 nheard, wait_ms; static int opened, closed; static bool full;
static i64 o_send(void *io, const u8 *b, u32 n) { (void)io; if (full) return 0; if (n > 100) n = 100; if (ngot + n > sizeof got) ngot = 0; memcpy(got + ngot, b, n); ngot += n; return n; }
static int o_open(const char *n, u32 r, u32 c) { (void)n; (void)r; (void)c; opened++; return 1; }
static u32 o_write(int v, const i16 *p, u32 f) { (void)v; if (nheard + f > 1 << 20) nheard = 0; memcpy(heard + nheard, p, f * 2); nheard += f; wait_ms += f * 1000 / 8000; return f; }
static u32 o_q(int v) { (void)v; return wait_ms; }
static void o_stop(int v) { (void)v; wait_ms = 0; }
static void o_close(int v) { (void)v; closed++; }
static void o_level(int v, u32 p, bool m) { (void)v; (void)m; CHECK(p <= 100); }
static u32 o_master(bool *m) { *m = false; return 70; }
static u64 clock_us = 1234567;
static u64 o_now(void) { return clock_us; }
static const pl_ops_t OPS = { o_send, o_open, o_write, o_q, o_q, o_stop, o_close, o_level, o_master, o_now };

static u8 pk[4096]; static u32 np;
static void p1(u32 v) { pk[np++] = (u8)v; }
static void p4(u32 v) { p1(v >> 24); p1(v >> 16); p1(v >> 8); p1(v); }
static void L(u32 v) { p1('L'); p4(v); }
static void begin(u32 cmd, u32 tag) { np = 20; L(cmd); L(tag); }
static void send_on(pl_client_t *c, u32 ch) { u32 n = np; np = 0; p4(n - 20); p4(ch); p4(0); p4(0); p4(0); for (u32 i = 0; i < n; i += 7) pl_client_input(c, pk + i, n - i < 7 ? n - i : 7); }
static u32 find(u32 cmd) {                                  /* the next packet with that command, taken out; its body in pk */
    for (u32 at = 0; at + 20 <= ngot;) {
        u32 n = (u32)got[at] << 24 | got[at + 1] << 16 | got[at + 2] << 8 | got[at + 3];
        if (((u32)got[at + 23] << 8 | got[at + 24]) == cmd) { memcpy(pk, got + at + 20, n); memmove(got + at, got + at + 20 + n, ngot - at - 20 - n); ngot -= 20 + n; return n; }
        at += 20 + n;
    }
    return 0;
}
static u32 arg(u32 i) { u8 *p = pk + i * 5 + 1; return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static pl_client_t *hello(void) { pl_client_t *c = pl_client_new(0); begin(8, 1); L(0xC0000023); p1('x'); p4(256); for (int i = 0; i < 256; i++) p1(0); send_on(c, ~0u); pl_client_run(c); CHECK(find(2) && arg(2) == 22); return c; }
static void play(pl_client_t *c, u32 rate, u32 fmt, u32 ch, u32 tl, u32 pre) {
    begin(3, 7); p1('a'); p1(fmt); p1(ch); p4(rate); p1('m'); p1(ch); for (u32 i = 0; i < ch; i++) p1(i + 1);
    L(~0u); p1('N'); L(~0u); p1('0'); L(tl); L(pre); L(~0u); L(0); p1('v'); p1(ch); for (u32 i = 0; i < ch; i++) p4(0x10000);
    for (int i = 0; i < 9; i++) p1('0');
    p1('P'); p1('N'); for (int i = 0; i < 7; i++) p1('0');
    p1('B'); p1(0); send_on(c, ~0u);
}
static void data(pl_client_t *c, u32 n) { np = 20; for (u32 i = 0; i < n; i++) p1(i % 2 ? 1 : i / 2); send_on(c, 0); }

int main(void) {
    i16 o[2]; float f;
    #define FL(x) (f = (x), pl_frame(5, 1, (u8 *)&f, o), o[0])
    CHECK(FL(0.0f) == 0 && FL(0.5f) == 16384 && FL(-0.5f) == -16384 && FL(1.0f) == 32767 && FL(-3.0f) == -32767 && FL(0.25f) == 8192);
    CHECK(FL(1.0f / 32768) == 1 && FL(1e-9f) == 0 && FL(0.999999f) == 32767 && FL(0.0f / 0.0f * 0 + __builtin_nanf("")) == 0 && FL(-0.1f) == -3277);
    for (int i = -40000; i <= 40000; i += 7) { int w = i > 32767 ? 32767 : i < -32767 ? -32767 : i, g = FL(i / 32768.0f); if (g - w > 1 || w - g > 1) { CHECK(!"float"); break; } }
    u8 a[] = { 0x12, 0x34, 0x56, 0x78 };
    #define FM(k) (pl_frame(k, 1, a, o), (u16)o[0])
    CHECK(FM(3) == 0x3412 && FM(4) == 0x1234 && FM(7) == 0x7856 && FM(8) == 0x1234 && FM(9) == 0x5634 && FM(10) == 0x1234 && FM(11) == 0x5634 && FM(12) == 0x3456);
    CHECK(FM(0) == (u16)((0x12 - 128) * 256));
    i16 six[6] = { 8000, 0, 0, 30000, 0, 0 }; pl_frame(3, 6, (u8 *)six, o); CHECK(o[0] == 5000 && o[1] == 0);      /* front left; the low channel is left out */
    i16 mid[6] = { 0, 0, 8000, 0, 0, 0 }; pl_frame(3, 6, (u8 *)mid, o); CHECK(o[0] == o[1] && o[0] > 3000);
    CHECK(pl_volume_pct(0) == 0 && pl_volume_pct(0x10000) == 100 && pl_volume_pct(0x20000) == 100 && pl_volume_pct(0x8000) == 35 && pl_volume_pct(0xF000) > 85);

    pl_init(&OPS);
    pl_client_t *c = hello();
    play(c, 8000, 3, 1, 1600, ~0u); pl_client_run(c); CHECK(find(2) && arg(7) + arg(8) == arg(6) + 2);      /* starts before the very last piece */
    begin(4, 8); L(0); send_on(c, ~0u); pl_client_run(c); CHECK(find(2));
    play(c, 8000, 3, 1, 1600, 800); pl_client_run(c);
    CHECK(find(2) && arg(2) == 0 && arg(4) == 1600 && arg(6) == 1600 && arg(7) == 800);       /* stream 0, asked for a full buffer */
    data(c, 400); pl_client_run(c); CHECK(!opened && !find(86));                              /* less than it wants before it starts */
    data(c, 401); pl_client_run(c); CHECK(opened == 1 && find(86) && nheard == 400);          /* the odd byte waits for its other half */
    data(c, 1); CHECK(heard[0] == 0x100 && heard[3] == 0x103);
    wait_ms = 0; pl_client_run(c); CHECK(nheard == 401 && find(61));                          /* asks for what was played */
    wait_ms = 0; pl_client_run(c); CHECK(!find(63));                                          /* empty, but the card still plays: not late yet */
    clock_us += 39000; pl_client_run(c); CHECK(!find(63));
    clock_us += 1000; pl_client_run(c); CHECK(find(63)); clock_us += 90000; pl_client_run(c); CHECK(!find(63));       /* ran dry: said once */
    begin(12, 9); L(0); send_on(c, ~0u); pl_client_run(c); CHECK(find(2) && arg(1) == 9);     /* nothing left: drained at once */
    data(c, 100); begin(12, 10); L(0); send_on(c, ~0u); wait_ms = 50; pl_client_run(c); CHECK(!find(2)); wait_ms = 0; pl_client_run(c); CHECK(find(2) && arg(1) == 10);
    begin(41, 11); L(0); p1('1'); send_on(c, ~0u); data(c, 1600); u32 h = nheard; pl_client_run(c); CHECK(nheard == h && closed == 1);      /* paused */
    begin(41, 12); L(0); p1('0'); send_on(c, ~0u); pl_client_run(c); CHECK(nheard > h);
    for (int i = 0; i < 400; i++) data(c, 4000);
    pl_client_run(c); CHECK(!pl_client_dead(c) && find(62));                                  /* too much: some is lost, nothing else */
    begin(36, 13); L(0); p1('N'); p1('v'); p1(1); p4(0); send_on(c, ~0u); pl_client_run(c); ngot = ngot; CHECK(find(0) && arg(2) == 1);     /* CareOS's volume is not theirs */
    full = true; for (int i = 0; i < 40000 && !pl_client_dead(c); i++) { begin(22, 1); send_on(c, ~0u); pl_client_run(c); } CHECK(pl_client_dead(c)); full = false;      /* never reads */
    pl_client_free(c);

    /* Spotify: "you choose" is two seconds, as PulseAudio has it; and it writes whole blocks, more than was asked for. */
    ngot = 0; wait_ms = 0; c = hello();
    play(c, 8000, 3, 1, ~0u, 0); pl_client_run(c); CHECK(find(2) && arg(4) == 32000 && arg(7) == 0);
    begin(4, 8); L(0); send_on(c, ~0u); pl_client_run(c); CHECK(find(2));
    play(c, 8000, 3, 1, ~0u, ~0u); pl_client_run(c); CHECK(find(2) && arg(4) == 32000 && arg(7) == 7680);     /* but it starts after half a second's worth */
    begin(4, 8); L(0); send_on(c, ~0u); pl_client_run(c); CHECK(find(2));
    play(c, 8000, 3, 1, 1600, 0); pl_client_run(c); CHECK(find(2) && arg(4) == 1600);
    u32 asks = 0;
    for (int i = 0; i < 3; i++) { data(c, 2600); for (int k = 0; k < 40; k++) { wait_ms = 0; pl_client_run(c); while (find(61)) asks += arg(3); } }
    CHECK(asks == 3 * 2600);                                       /* all of it played: there is room for the full length again */
    pl_client_free(c);

    /* At the start the card takes piece after piece at once: that is not running dry. */
    ngot = 0; wait_ms = 0; c = hello(); play(c, 8000, 3, 1, ~0u, 0); pl_client_run(c);
    for (int i = 0; i < 50; i++) { data(c, 160); pl_client_run(c); wait_ms = 0; clock_us += 5000; pl_client_run(c); clock_us += 5000; pl_client_run(c); }
    CHECK(!find(63));
    pl_client_free(c);

    ngot = 0; srand(1);                                            /* nonsense */
    for (int k = 0; k < 4000; k++) {
        c = hello(); play(c, 8000, (u32)rand() % 14, 1 + (u32)rand() % 9, (u32)rand() % 3 ? (u32)rand() : ~0u, (u32)rand() % 2 ? (u32)rand() : 0);
        for (int j = 0; j < 6; j++) {
            begin((u32)rand() % 100, 5); u32 n = (u32)rand() % 40; for (u32 i = 0; i < n; i++) p1("LLt0N1avmPxBTU\0\1\2\377"[rand() % 18]);
            send_on(c, rand() % 4 ? ~0u : (u32)rand() % 20); wait_ms = (u32)rand() % 120; pl_client_run(c);
        }
        ngot = 0; pl_client_free(c);
    }
    printf(fails ? "test_pulse: %d failed\n" : "test_pulse: ok\n", fails);
    return fails != 0;
}
