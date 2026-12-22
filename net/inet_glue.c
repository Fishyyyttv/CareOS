/* net/inet_glue.c -- see inet_glue.h. */
#include "inet_glue.h"

extern bool ip_try_send(u32 dst, u8 proto, const u8 *data, u32 dlen, bool ask);     /* net.c: never waits */
static inline u64 lock(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void unlock(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static u32 s_ip;
static bool s_sending;
static u32 s_held;                      /* packets that wait for a hardware address, below */

void inet_glue_init(void) { u64 r; net_random((u8 *)&r, sizeof r); u64 f = lock(); inet_seed(r); unlock(f); }
void inet_address(u32 ip) { u64 f = lock(); if (ip != s_ip) s_held = 0; s_ip = ip; inet_config(ip); unlock(f); }
bool inet_wire_busy(void) { u64 f = lock(); bool b = inet_count(INET_WIRE) != 0 || s_held; unlock(f); return b; }
bool inet_from_wire(u32 src, u32 dst, u8 proto, const u8 *seg, u32 len) {
    if (proto != INET_TCP && proto != INET_UDP) return false;
    if (proto == INET_TCP && dst != s_ip) return false;                 /* no connections with a broadcast address */
    if (src >> 24 == 127 || src == s_ip) return true;                   /* not from out there */
    u64 f = lock();
    bool ours = inet_input(timer_ms(), src, dst, proto, seg, len);
    unlock(f);
    return ours;
}
void inet_pump_loop(void) {
    static u8 seg[INET_SEG_MAX];                                        /* used inside the lock only */
    for (u32 n = 1, laps = 0; n && laps < 4096; laps++) {
        u32 src, dst; u8 proto;
        u64 f = lock();
        n = inet_output(timer_ms(), INET_LOOP, seg, &src, &dst, &proto);
        if (n) inet_input(timer_ms(), src, dst, proto, seg, n);
        unlock(f);
    }
}
void inet_pump_reset(void) { s_sending = false; }

/* Packets for a neighbour whose hardware address is not known yet. They wait
 * here, a second at most, and nobody waits for them: a machine that is not
 * there must not hold up the ones that are. */
#define HOLD      64
#define HOLD_DST  8
#define HOLD_MS   1000u
#define ASK_MS    100u
static struct { u32 dst, at, asked; u16 n; u8 proto; u8 b[INET_SEG_MAX]; } s_hold[HOLD];      /* in order of arrival, [0, s_held) */
static void held_out(void) {
    u32 now = timer_ms(), keep = 0;
    for (u32 i = 0; i < s_held; i++) {
        bool ask = now - s_hold[i].asked >= ASK_MS;
        for (u32 k = 0; ask && k < keep; k++) if (s_hold[k].dst == s_hold[i].dst) ask = false;      /* once for all of them */
        if (ask) s_hold[i].asked = now;
        if (ip_try_send(s_hold[i].dst, s_hold[i].proto, s_hold[i].b, s_hold[i].n, ask) || now - s_hold[i].at >= HOLD_MS) continue;
        if (keep != i) s_hold[keep] = s_hold[i];
        keep++;
    }
    s_held = keep;
}
static void send_or_hold(u32 dst, u8 proto, const u8 *seg, u32 n) {
    u32 same = 0;
    for (u32 i = 0; i < s_held; i++) if (s_hold[i].dst == dst) same++;
    if (ip_try_send(dst, proto, seg, n, !same) || same >= HOLD_DST || s_held == HOLD) return;       /* TCP sends it again */
    s_hold[s_held].dst = dst; s_hold[s_held].proto = proto; s_hold[s_held].n = (u16)n;
    s_hold[s_held].at = s_hold[s_held].asked = timer_ms();
    kmemcpy(s_hold[s_held].b, seg, n);
    s_held++;
}
void net_send_hold(bool on);                                             /* drivers/net/e1000.c */
void inet_pump_wire(void) {
    static u8 seg[INET_SEG_MAX];
    if (s_sending) return;                                              /* the network lock is not held by everyone who polls */
    s_sending = true;
    net_send_hold(true);
    held_out();
    for (u32 k = 0; k < 128; k++) {
        u32 src, dst; u8 proto;
        u64 f = lock();
        u32 n = inet_output(timer_ms(), INET_WIRE, seg, &src, &dst, &proto);
        u32 ip = s_ip;
        unlock(f);
        if (!n) break;
        if (src == ip) send_or_hold(dst, proto, seg, n);                     /* else: from an address we no longer have */
    }
    net_send_hold(false);
    s_sending = false;
}
#ifdef CAREOS_LINUX_SELFTEST
u32 inet_settle(void) {
    static u8 seg[INET_SEG_MAX];
    u32 src, dst; u8 proto;
    u64 f = lock();
    for (int where = INET_LOOP; where <= INET_WIRE; where++)
        for (int k = 0; k < 64 && inet_output(timer_ms() + 11000, where, seg, &src, &dst, &proto); k++) { }
    u32 left = inet_count(INET_LOOP) + inet_count(INET_WIRE);
    unlock(f);
    return left;
}
#endif
void inet_kick(bool wire) {
    inet_pump_loop();
    if (!wire || !net_trylock()) return;                                /* whoever has the network sends it for us */
    net_poll();
    net_unlock();
}
