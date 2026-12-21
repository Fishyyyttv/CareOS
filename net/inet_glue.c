/* net/inet_glue.c -- see inet_glue.h. */
#include "inet_glue.h"

extern void ip_send(u32 dst, u8 proto, const u8 *data, u32 dlen);
static inline u64 lock(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void unlock(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static u32 s_ip;
static bool s_sending;

void inet_glue_init(void) { u64 r; net_random((u8 *)&r, sizeof r); u64 f = lock(); inet_seed(r); unlock(f); }
void inet_address(u32 ip) { u64 f = lock(); s_ip = ip; inet_config(ip); unlock(f); }
bool inet_wire_busy(void) { u64 f = lock(); bool b = inet_count(INET_WIRE) != 0; unlock(f); return b; }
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
void inet_pump_wire(void) {
    static u8 seg[INET_SEG_MAX];
    if (s_sending) return;                                              /* ip_send() polls while it waits for ARP */
    s_sending = true;
    for (u32 k = 0; k < 128; k++) {
        u32 src, dst; u8 proto;
        u64 f = lock();
        u32 n = inet_output(timer_ms(), INET_WIRE, seg, &src, &dst, &proto);
        u32 ip = s_ip;
        unlock(f);
        if (!n) break;
        if (src == ip) ip_send(dst, proto, seg, n);                     /* else: from an address we no longer have */
    }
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
