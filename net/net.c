/* CareOS v9 - net/net.c - TCP/IP networking stack */
#include "kernel.h"
#include "dhcp.h"
#include "inet_glue.h"
void *memmove(void *dest, const void *src, size_t n);   /* kernel/libc_shim.c */

/* Protocol numbers */
#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

typedef struct {
    u16 hw_type;
    u16 proto_type;
    u8  hw_size;
    u8  proto_size;
    u16 opcode;
    u8  sender_mac[6];
    u32 sender_ip;
    u8  target_mac[6];
    u32 target_ip;
} __attribute__((packed)) arp_packet_t;

typedef struct {
    u8  version_ihl;
    u8  dscp_ecn;
    u16 total_len;
    u16 id;
    u16 flags_frag;
    u8  ttl;
    u8  protocol;
    u16 checksum;
    u32 src_ip;
    u32 dst_ip;
} __attribute__((packed)) ip_header_t;

typedef struct {
    u16 src_port;
    u16 dst_port;
    u16 length;
    u16 checksum;
} __attribute__((packed)) udp_header_t;

typedef struct {
    u16 src_port;
    u16 dst_port;
    u32 seq;
    u32 ack;
    u8  data_offset;
    u8  flags;
    u16 window;
    u16 checksum;
    u16 urgent;
} __attribute__((packed)) tcp_header_t;

static void udp_send(u32 dst, u16 sp, u16 dp, const u8 *data, u32 dlen);
void arp_request(u32 tgt);
static u8   nic_mac[6] = {0x52,0x54,0x00,0x12,0x34,0x56};
static u32  nic_ip = 0;
static u32  nic_netmask = 0;
static u32  nic_gateway = 0;
static u32  dns_server = 0;
static bool nic_up = false;
static u8   tx_frame[2048];

/* ARP cache */
#define ARP_CACHE_SZ 32
typedef struct { u32 ip; u8 mac[6]; bool valid; } arp_entry_t;
static arp_entry_t arp_cache[ARP_CACHE_SZ];

/* Sockets */
static socket_t sockets[MAX_SOCKETS];
static u32 tcp_next_seq = 0xABCD1234;
static u16 next_port = 49152;
static u16 dns_next_id = 0x2300;
static char net_error_buf[96] = "";

/* Byte order and checksum helpers */
static u32 htonl32(u32 v){ return ((v&0xff)<<24)|((v>>8&0xff)<<16)|((v>>16&0xff)<<8)|(v>>24); }
static u16 htons16(u16 v){ return (u16)((v>>8)|(v<<8)); }
static u32 ntohl32(u32 v){ return htonl32(v); }
static u16 ntohs16(u16 v){ return htons16(v); }
static u16 be16(const u8 *p){ return (u16)((p[0]<<8)|p[1]); }
static void wr16(u8 *p, u16 v){ p[0] = (u8)(v >> 8); p[1] = (u8)(v & 0xff); }

void net_set_error(const char *prefix, const char *detail){
    kstrncpy(net_error_buf, prefix ? prefix : "Network error", sizeof(net_error_buf) - 1);
    net_error_buf[sizeof(net_error_buf) - 1] = '\0';
    if (detail && detail[0]) {
        u32 cur = (u32)kstrlen(net_error_buf);
        u32 room = sizeof(net_error_buf) - 1 - cur;
        if (room > 2) {
            kstrcat(net_error_buf, ": ");
            cur = (u32)kstrlen(net_error_buf);
            room = sizeof(net_error_buf) - 1 - cur;
            for (u32 i = 0; detail[i] && i < room; i++) {
                net_error_buf[cur + i] = detail[i];
                net_error_buf[cur + i + 1] = '\0';
            }
        }
    }
}

static u16 ip_csum(const void *buf, u32 len){
    const u16 *p = (const u16*)buf;
    u32 s = 0;
    while (len > 1) { s += *p++; len -= 2; }
    if (len) s += *(const u8*)p;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return (u16)~s;
}

static u16 pseudo_csum(u32 sip, u32 dip, u8 proto, const void *data, u16 dlen){
    /* Pseudo-header as an explicit 12-byte, network-order array. The previous
     * version used an anonymous struct summed as u16 words, which produced a
     * wrong checksum (packets silently dropped by the NAT). Byte-wise big-endian
     * summing is unambiguous and matches how the receiver validates. */
    u32 s = 0;
    u8 ph[12];
    ph[0]=(u8)(sip>>24); ph[1]=(u8)(sip>>16); ph[2]=(u8)(sip>>8); ph[3]=(u8)sip;
    ph[4]=(u8)(dip>>24); ph[5]=(u8)(dip>>16); ph[6]=(u8)(dip>>8); ph[7]=(u8)dip;
    ph[8]=0; ph[9]=proto; ph[10]=(u8)(dlen>>8); ph[11]=(u8)dlen;
    for (int i = 0; i < 12; i += 2) s += ((u32)ph[i] << 8) | ph[i+1];

    const u8 *b = (const u8*)data;
    u32 i = 0, n = dlen;
    while (n > 1) { s += ((u32)b[i] << 8) | b[i+1]; i += 2; n -= 2; }
    if (n) s += (u32)b[i] << 8;

    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return htons16((u16)~s);   /* stored network-order into the checksum field */
}

/* ---- The address: from DHCP (net/dhcp.c), asked for in the background ----------
 * Nothing waits for it. A task of its own asks, renews, and asks again whenever
 * the link comes up; everybody else sees the result through net_status(). Only
 * with the network lock held may s_dhcp and the address change. */
#define LOOPBACK   0x7F000001u
/* Used while the link is up and no DHCP server answers: what QEMU's user
 * network expects. The task goes on asking. */
#define FALL_IP    0x0A00020Fu                  /* 10.0.2.15 */
#define FALL_MASK  0xFFFFFF00u
#define FALL_GW    0x0A000202u
#define FALL_DNS   0x0A000203u
static dhcp_t     s_dhcp;
static net_how_t  s_how = NET_NO_ADAPTER;
static u32        s_dns_user;                   /* set by hand: goes before the one of the lease */
static volatile u32 s_changes;
static bool s_arp_wait;

static void net_use(net_how_t how, u32 ip, u32 mask, u32 gw, u32 dns) {
    if (s_dns_user) dns = s_dns_user;
    if (how == s_how && ip == nic_ip && mask == nic_netmask && gw == nic_gateway && dns == dns_server) return;
    if (ip != nic_ip || gw != nic_gateway) kmemset(arp_cache, 0, sizeof arp_cache);      /* maybe another network */
    s_how = how;
    nic_ip = ip; nic_netmask = mask; nic_gateway = gw; dns_server = dns;
    nic_up = ip >> 24 != 127;
    inet_address(nic_up ? ip : 0);
    s_changes++;
    static const char *const HOW[] = { "no adapter", "no link", "asking for an address", "DHCP", "no DHCP answer, default address", "set by hand" };
    char b[160];
    ksprintf(b, "[NET] %s: %u.%u.%u.%u gw %u.%u.%u.%u dns %u.%u.%u.%u at %u ms\n", HOW[how],
             ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, gw >> 24, gw >> 16 & 255, gw >> 8 & 255, gw & 255,
             dns >> 24, dns >> 16 & 255, dns >> 8 & 255, dns & 255, timer_ms());
    serial_write(b);
    if (nic_up && gw) arp_request(gw);          /* it will be needed; the start screen asks whether it is there */
}

/* One round, with the lock held: what came in, what is due, what it means. */
static void net_service(void) {
    net_poll();
    if (s_how == NET_MANUAL || !e1000_is_up()) return;
    static u8 msg[DHCP_MSG_MAX], frame[DHCP_FRAME_MAX];
    static u8 was;
    bool link = e1000_link_mbps() != 0;
    u32 dst = 0, now = timer_ms(), n = dhcp_poll(&s_dhcp, now, link, msg, &dst);
    /* The address first: one that has run out must not be used to send. */
    const dhcp_lease_t *l = &s_dhcp.lease;
    if (s_dhcp.have) net_use(NET_DHCP, l->ip, l->mask, l->router, l->dns);
    else if (!link) net_use(NET_NO_LINK, LOOPBACK, 0xFF000000u, 0, 0);
    else if (dhcp_silent(&s_dhcp, now)) net_use(NET_FALLBACK, FALL_IP, FALL_MASK, FALL_GW, FALL_DNS);
    else net_use(NET_ASKING, LOOPBACK, 0xFF000000u, 0, 0);
    if (n && dst == DHCP_BROADCAST) net_send_frame(frame, dhcp_frame(frame, nic_mac, s_dhcp.have ? nic_ip : 0, msg, n));
    else if (n) udp_send(dst, DHCP_CLIENT_PORT, DHCP_SERVER_PORT, msg, n);
    if (s_dhcp.state != was) {
        static const char *const ST[] = { "no link", "discover", "request", "bound", "renewing", "rebinding" };
        char b[96];
        was = s_dhcp.state;
        ksprintf(b, "[DHCP] %s at %u ms, %u s left\n", ST[was], now, dhcp_left_s(&s_dhcp, now));
        serial_write(b);
    }
}

/* DHCP is looked after a few times a second; while a Linux program has
 * connections this task is also what moves their packets and runs their timers,
 * ahead of programs that only compute. */
static void net_task(void) {
    int me = task_current_idx();
    u32 served = 0;
    for (u32 missed = 0;;) {
        bool settled = s_dhcp.state == DHCP_BOUND || s_dhcp.state == DHCP_NO_LINK, busy = inet_wire_busy();
        u32 every = settled ? 250u : 50u;
        task_set_high(me, busy);
        task_sleep_until(timer_ms() + (busy ? 4u : every));
        inet_pump_loop();
        /* Whoever has the network polls the adapter too, and lets go of it while
         * it waits. Only when that takes long, stand in line (never while ahead
         * of whoever has it). */
        if (!net_trylock()) { if (++missed < 20) continue; task_set_high(me, false); net_lock(); }
        missed = 0;
        if (timer_ms() - served >= every) { served = timer_ms(); net_service(); } else net_poll();
        net_unlock();
    }
}

void net_status(net_status_t *s) {
    s->how = s_how;
    s->ip = nic_up ? nic_ip : 0; s->mask = nic_netmask; s->gateway = nic_gateway; s->dns = dns_server;
    s->left_s = s_how == NET_DHCP ? dhcp_left_s(&s_dhcp, timer_ms()) : 0;
}
u32 net_changes(void) { return s_changes; }

/* By hand: DHCP keeps out of it until net_dhcp_renew(). */
void net_set_ip(u32 ip, u32 nm, u32 gw) { net_use(NET_MANUAL, ip, nm, gw, 0); }
void net_configure(u32 ip, u32 netmask, u32 gateway, const u8 *mac) {
    if (mac) kmemcpy(nic_mac, mac, 6);
    net_set_ip(ip ? ip : LOOPBACK, netmask, gateway);
}
u32 net_get_gateway(void) { return nic_gateway; }

/* Ask again now. 0: asked, the answer comes later (net_status); -1: no link. */
int net_dhcp_renew(void) {
    if (s_how == NET_MANUAL) s_how = NET_ASKING;
    if (!e1000_link_mbps()) return -1;
    dhcp_renew(&s_dhcp, timer_ms());
    return 0;
}

void net_set_dns_server(u32 ip) {
    s_dns_user = ip;
    dns_server = ip ? ip : s_dhcp.have && s_how == NET_DHCP ? s_dhcp.lease.dns : 0;
    s_changes++;
}
u32 net_get_dns_server(void){ return dns_server; }

void net_init(void){
    kmemset(arp_cache, 0, sizeof(arp_cache));
    kmemset(sockets, 0, sizeof(sockets));
    nic_up = false;
    nic_ip = LOOPBACK;
    nic_netmask = 0xFF000000u;
    inet_glue_init();
    if (!e1000_is_up()) { serial_write("[NET] No NIC, loopback only\n"); task_create("network", net_task); return; }
    kmemcpy(nic_mac, (void*)e1000_get_mac(), 6);
    s_how = NET_NO_LINK;
    u32 seed; net_random((u8 *)&seed, sizeof seed);
    dhcp_init(&s_dhcp, nic_mac, seed);
    if (task_create("network", net_task) < 0) serial_write("[NET] no task for DHCP\n");
}

void net_get_mac(u8 mac[6]){ kmemcpy(mac, nic_mac, 6); }
void net_poll(void){ if (e1000_is_up()) { e1000_poll(); inet_pump_wire(); } }      /* also without an address: DHCP is how one comes */

/* One network user at a time. The browser fetch worker holds this for a
 * whole request; GUI-thread callers use net_trylock() and back off rather
 * than block the desktop. */
static volatile int s_net_lock = 0;
static task_t *volatile s_net_owner;
static volatile u32 s_net_owner_id;
/* Interrupts off, so that the lock never goes without the name of its owner: one
 * that was killed while it had the network does not take it along. */
bool net_trylock(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (s_net_lock && s_net_owner) {
        task_t *t = task_get(s_net_owner_id);
        if (!t || t->state == TASK_DEAD) { s_arp_wait = false; inet_pump_reset(); s_net_lock = 0; serial_write("[NET] taken back from a task that ended\n"); }
    }
    bool got = !s_net_lock;
    if (got) { s_net_lock = 1; s_net_owner = task_current(); s_net_owner_id = s_net_owner->id; }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return got;
}
void net_lock(void)    { while (!net_trylock()) task_yield(); }
void net_unlock(void)  { s_net_owner = NULL; __sync_lock_release(&s_net_lock); }
/* This task was torn out of what it did (gui/hang.c): nobody else would ever let
 * go of the network for it, and DHCP could not renew. */
void net_lock_drop(void) { if (s_net_lock && s_net_owner == task_current()) { s_arp_wait = false; inet_pump_reset(); net_unlock(); } }

/* Inside a socket wait: if this task holds the lock, let others use the network
 * until it is our turn again (their packets for our socket are still filed by
 * whoever polls the NIC). Requests used to queue behind the whole of the one in
 * front, so one slow answer (a video stream, a server taking its time) made
 * every other request on the page time out. Callers keep no state across a
 * wait that another request could change. */
static void net_wait_relax(void) {
    if (s_net_lock && s_net_owner == task_current()) { net_unlock(); task_yield(); net_lock(); }
    else __asm__ volatile ("pause");
}

/* ARP */
u8 *arp_lookup(u32 ip){
    static u8 bcast[6] = {0xff,0xff,0xff,0xff,0xff,0xff};
    if (ip == 0xFFFFFFFFu) return bcast;
    for (int i = 0; i < ARP_CACHE_SZ; i++)
        if (arp_cache[i].valid && arp_cache[i].ip == ip) return arp_cache[i].mac;
    return NULL;
}

static void arp_set(u32 ip, const u8 mac[6]){
    for (int i = 0; i < ARP_CACHE_SZ; i++) {
        if (!arp_cache[i].valid || arp_cache[i].ip == ip) {
            arp_cache[i].ip = ip;
            kmemcpy(arp_cache[i].mac, mac, 6);
            arp_cache[i].valid = true;
            return;
        }
    }
    /* Full: the next in turn makes room, never the router. */
    static u32 turn;
    do turn = (turn + 1) % ARP_CACHE_SZ; while (arp_cache[turn].ip == nic_gateway);
    arp_cache[turn].ip = ip;
    kmemcpy(arp_cache[turn].mac, mac, 6);
}

#ifdef CAREOS_LINUX_SELFTEST
bool net_arp_lossy;                            /* every other answer is lost: QEMU's own come at once, a real network's do not */
void net_arp_flush(void) { kmemset(arp_cache, 0, sizeof arp_cache); }
#endif

void arp_request(u32 tgt){
    u8 *f = tx_frame;
    kmemset(f, 0xff, 6);
    kmemcpy(f + 6, nic_mac, 6);
    f[12] = 0x08;
    f[13] = 0x06;

    arp_packet_t *a = (arp_packet_t*)(f + 14);
    a->hw_type = htons16(1);
    a->proto_type = htons16(0x0800);
    a->hw_size = 6;
    a->proto_size = 4;
    a->opcode = htons16(1);
    kmemcpy(a->sender_mac, nic_mac, 6);
    a->sender_ip = htonl32(nic_ip);
    kmemset(a->target_mac, 0, 6);
    a->target_ip = htonl32(tgt);

    net_send_frame(f, 14 + sizeof(arp_packet_t));
}

static void arp_reply(const arp_packet_t *req){
    u32 sender_ip = ntohl32(req->sender_ip);
    u8 *f = tx_frame;
    kmemcpy(f, (void*)req->sender_mac, 6);
    kmemcpy(f + 6, nic_mac, 6);
    f[12] = 0x08;
    f[13] = 0x06;

    arp_packet_t *a = (arp_packet_t*)(f + 14);
    a->hw_type = htons16(1);
    a->proto_type = htons16(0x0800);
    a->hw_size = 6;
    a->proto_size = 4;
    a->opcode = htons16(2);
    kmemcpy(a->sender_mac, nic_mac, 6);
    a->sender_ip = htonl32(nic_ip);
    kmemcpy(a->target_mac, (void*)req->sender_mac, 6);
    a->target_ip = htonl32(sender_ip);

    net_send_frame(f, 14 + sizeof(arp_packet_t));
}

/* IPv4 */
static u16 ip_id = 0;
static u32 next_hop(u32 dst) { return nic_netmask && (dst & nic_netmask) != (nic_ip & nic_netmask) ? nic_gateway : dst; }
static void ip_frame(const u8 *dst_mac, u32 dst, u8 proto, const u8 *data, u32 dlen){
    if (34 + dlen > sizeof tx_frame || 20 + dlen > 1500) {   /* bigger than one Ethernet frame */
        serial_write("[net] ip_send: packet too big, dropped\n");
        return;
    }
    u8 *f = tx_frame;
    kmemcpy(f, dst_mac, 6);
    kmemcpy(f + 6, nic_mac, 6);
    f[12] = 0x08;
    f[13] = 0x00;

    ip_header_t *h = (ip_header_t*)(f + 14);
    u32 tot = 20 + dlen;
    h->version_ihl = 0x45;
    h->dscp_ecn = 0;
    h->total_len = htons16((u16)tot);
    h->id = htons16(ip_id++);
    h->flags_frag = 0;
    h->ttl = inet_is_multicast(dst) ? (dst >> 8 == 0xE00000u ? 255 : 4) : 64;     /* a group: this network's only, or near it */
    h->protocol = proto;
    h->checksum = 0;
    h->src_ip = htonl32(nic_ip);
    h->dst_ip = htonl32(dst);
    h->checksum = ip_csum(h, 20);

    kmemcpy(f + 34, data, dlen);
    net_send_frame(f, 14 + tot);
}
/* Without waiting: false when the neighbour is not known (asked for when `ask`). */
bool ip_try_send(u32 dst, u8 proto, const u8 *data, u32 dlen, bool ask){
    if (inet_is_multicast(dst) || (nic_netmask && dst == (nic_ip | ~nic_netmask))) {      /* no neighbour of its own */
        u8 group[6] = { 0x01, 0x00, 0x5E, (u8)(dst >> 16 & 0x7F), (u8)(dst >> 8), (u8)dst }, everyone[6] = { 255, 255, 255, 255, 255, 255 };
        ip_frame(inet_is_multicast(dst) ? group : everyone, dst, proto, data, dlen);
        return true;
    }
    u32 hop = next_hop(dst);
    const u8 *mac = arp_lookup(hop);
    if (!mac) { if (ask) arp_request(hop); return false; }
    ip_frame(mac, dst, proto, data, dlen);
    return true;
}
void ip_send(u32 dst, u8 proto, const u8 *data, u32 dlen){
    u32 nexthop = next_hop(dst);

    u8 *dst_mac = arp_lookup(nexthop);
    if (!dst_mac) {
        /* Resolve ARP synchronously. The reply only lands when the NIC is
         * polled, so pump it here (retrying the request) instead of a blind
         * wait -- otherwise the first packet to any next-hop, e.g. the gateway
         * for an outbound TCP SYN, is silently dropped. The guard avoids
         * re-entering net_poll if we were called from inside RX processing. */
        if (s_arp_wait) { arp_request(nexthop); return; }
        s_arp_wait = true;
        arp_request(nexthop);
        for (int t = 0; t < 40 && !dst_mac; t++) {
            net_poll();
            dst_mac = arp_lookup(nexthop);
            if (dst_mac) break;
            if ((t & 7) == 7) arp_request(nexthop);
            timer_wait(5);
        }
        s_arp_wait = false;
        if (!dst_mac) {
            return;   /* ARP unresolved, drop */
        }
    }
    ip_frame(dst_mac, dst, proto, data, dlen);
}

/* ICMP */
typedef struct { u8 type, code; u16 csum, id, seq; } __attribute__((packed)) icmp_t;

void icmp_ping(u32 dst, u32 seq){
    u8 buf[sizeof(icmp_t) + 32];
    icmp_t *ic = (icmp_t*)buf;
    ic->type = 8;
    ic->code = 0;
    ic->csum = 0;
    ic->id = htons16(0x1234);
    ic->seq = htons16((u16)seq);
    kmemset(buf + sizeof(icmp_t), 'A', 32);
    ic->csum = ip_csum(buf, sizeof(buf));
    ip_send(dst, IP_PROTO_ICMP, buf, sizeof(buf));
}

/* UDP */
static void udp_send(u32 dst, u16 sp, u16 dp, const u8 *data, u32 dlen){
    u32 tot = 8 + dlen;
    u8 *buf = (u8*)kmalloc(tot);
    if (!buf) return;

    udp_header_t *u = (udp_header_t*)buf;
    u->src_port = htons16(sp);
    u->dst_port = htons16(dp);
    u->length = htons16((u16)tot);
    u->checksum = 0;
    kmemcpy(buf + 8, data, dlen);
    u->checksum = pseudo_csum(nic_ip, dst, IP_PROTO_UDP, buf, (u16)tot);

    ip_send(dst, IP_PROTO_UDP, buf, tot);
    kfree(buf);
}

#define TCP_MSS 1460u

/* TCP helpers */
static void tcp_flags(socket_t *s, u8 flags, const u8 *data, u32 dlen){
    u32 tot = 20 + dlen;
    u8 *buf = (u8*)kmalloc(tot);
    if (!buf) return;

    tcp_header_t *t = (tcp_header_t*)buf;
    t->src_port = htons16(s->local_port);
    t->dst_port = htons16(s->remote_port);
    t->seq = htonl32(s->seq);
    t->ack = htonl32(s->ack);
    t->data_offset = (u8)((20/4) << 4);
    t->flags = flags;
    {   /* the room really left: a full buffer must stop the sender, not drop its data */
        u32 room = s->type == SOCK_TCP ? NET_BUF_SIZE - s->rx_len : NET_BUF_SIZE;
        if (room > 65535) room = 65535;
        t->window = htons16((u16)room);
        s->adv_win = room;
    }
    t->checksum = 0;
    t->urgent = 0;
    if (dlen) kmemcpy(buf + 20, data, dlen);

    t->checksum = pseudo_csum(nic_ip, s->remote_ip, IP_PROTO_TCP, buf, (u16)tot);
    ip_send(s->remote_ip, IP_PROTO_TCP, buf, tot);
    kfree(buf);

    s->seq += dlen;
    if (flags & 0x02) s->seq++;
    if (flags & 0x01) s->seq++;
}

/* Socket API */
int sock_create(sock_type_t type){
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (sockets[i].type == SOCK_UNUSED) {
            kmemset(&sockets[i], 0, sizeof(socket_t));
            sockets[i].type = type;
            sockets[i].state = SOCK_CLOSED;
            sockets[i].local_ip = nic_ip;
            sockets[i].local_port = next_port++;
            if (!next_port) next_port = 49152;
            return i;
        }
    }
    return -1;
}

int sock_connect(int fd, u32 dip, u16 dp){
    if (fd < 0 || fd >= MAX_SOCKETS) return -1;
    socket_t *s = &sockets[fd];

    if (s->type == SOCK_UDP) {
        s->remote_ip = dip;
        s->remote_port = dp;
        return 0;
    }

    s->remote_ip = dip;
    s->remote_port = dp;
    s->seq = tcp_next_seq;
    tcp_next_seq += 0x1000;
    u32 syn_seq = s->seq;          /* the SYN's sequence number */
    s->ack = 0;
    s->state = SOCK_SYN_SENT;

    /* Send the SYN, and retransmit it periodically until the handshake
     * completes. Reaching real servers through QEMU's NAT can round-trip well
     * past the old 500 ms budget, and a single dropped SYN/SYN-ACK would
     * otherwise fail the connect outright. tcp_flags() advances s->seq on a
     * SYN, so restore syn_seq before each resend or the retransmit carries the
     * wrong sequence number. Budget ~5 s. */
    tcp_flags(s, 0x02, NULL, 0);
    u32 start = timer_ms();
    u32 last  = start;
    while (timer_ms() - start < 5000) {
        net_poll();
        if (s->state == SOCK_ESTABLISHED) return 0;
        u32 now = timer_ms();
        if (now - last >= 600 && s->state == SOCK_SYN_SENT) {
            s->seq = syn_seq;
            tcp_flags(s, 0x02, NULL, 0);
            last = now;
        }
        net_wait_relax();
    }

    serial_write("[TCP] connect timeout\n");
    s->state = SOCK_CLOSED;
    return -1;
}

int sock_send(int fd, const u8 *data, u32 len){
    if (fd < 0 || fd >= MAX_SOCKETS) return -1;
    socket_t *s = &sockets[fd];

    if (s->type == SOCK_TCP) {
        if (s->state != SOCK_ESTABLISHED) return -1;
        /* One segment per Ethernet frame (1500 - IP 20 - TCP 20 = 1460 bytes).
         * It used to go out as a single segment of any size: past 1460 bytes
         * the frame could not be sent, and past ~2 KB it overran tx_frame.
         * TLS records (up to 8 KB) and POST bodies are bigger than that. */
        for (u32 o = 0; o < len; o += TCP_MSS) {
            u32 n = len - o > TCP_MSS ? TCP_MSS : len - o;
            tcp_flags(s, o + n >= len ? 0x18 : 0x10, data + o, n);   /* PSH on the last */
        }
        return (int)len;
    }

    if (s->type == SOCK_UDP) {
        if (s->remote_ip == 0 || s->remote_port == 0) return -1;
        udp_send(s->remote_ip, s->local_port, s->remote_port, data, len);
        return (int)len;
    }

    return -1;
}

int sock_recv(int fd, u8 *buf, u32 maxlen){
    if (fd < 0 || fd >= MAX_SOCKETS) return -1;
    socket_t *s = &sockets[fd];

    /* Poll the NIC continuously (no hlt-sleep) so the RX descriptor ring is
     * drained as fast as frames arrive. Sleeping between polls lets a burst of
     * server frames overflow the ring and drop a segment, which stalls TLS. */
    u32 deadline = timer_ms() + 2000;
    while (timer_ms() < deadline) {
        net_poll();
        if (s->type == SOCK_TCP && s->rx_len == 0 && (s->peer_closed || s->state != SOCK_ESTABLISHED)) return 0;   /* the other end hung up */
        if (s->rx_len > 0) {
            u32 n = s->rx_len < maxlen ? s->rx_len : maxlen;
            kmemcpy(buf, s->rx_buf, n);
            if (n < s->rx_len) {
                u32 remain = s->rx_len - n;
                memmove(s->rx_buf, s->rx_buf + n, remain);
                s->rx_len = remain;
            } else {
                s->rx_len = 0;
            }
            /* Reading made room the sender has not been told about: say so, or a
             * sender stopped by a closed window waits on its persist timer while
             * we time out waiting for it. */
            if (s->type == SOCK_TCP && s->state == SOCK_ESTABLISHED) {
                u32 room = NET_BUF_SIZE - s->rx_len; if (room > 65535) room = 65535;
                if (room >= s->adv_win + NET_BUF_SIZE / 4) tcp_flags(s, 0x10, NULL, 0);
            }
            return (int)n;
        }
        net_wait_relax();
    }
    return 0;
}

/* Is this TCP connection still open at both ends? */
bool sock_alive(int fd){
    if (fd < 0 || fd >= MAX_SOCKETS) return false;
    net_poll();
    socket_t *s = &sockets[fd];
    return s->type == SOCK_TCP && s->state == SOCK_ESTABLISHED && !s->peer_closed;
}

/* Wait up to ms for data: 1 there is some, 0 not yet, -1 the connection ended. */
int sock_wait(int fd, u32 ms){
    if (fd < 0 || fd >= MAX_SOCKETS) return -1;
    socket_t *s = &sockets[fd];
    u32 start = timer_ms();
    for (;;) {
        net_poll();
        if (s->rx_len > 0) return 1;
        if (s->peer_closed || s->state != SOCK_ESTABLISHED) return -1;
        if (timer_ms() - start >= ms) return 0;
        net_wait_relax();
    }
}

void sock_close(int fd){
    if (fd < 0 || fd >= MAX_SOCKETS) return;
    socket_t *s = &sockets[fd];
    if (s->type == SOCK_TCP && s->state == SOCK_ESTABLISHED) tcp_flags(s, 0x01, NULL, 0);
    kmemset(s, 0, sizeof(socket_t));
}

/* Byte counters for the Network Monitor (free-running; readers diff them). */
static volatile u32 s_rx_bytes, s_tx_bytes;
void net_count_tx(u32 len) { s_tx_bytes += len; }
void net_get_counters(u32 *rx, u32 *tx) { *rx = s_rx_bytes; *tx = s_tx_bytes; }

/* Incoming frame dispatch */
void net_handle_frame(const u8 *frame, u32 len){
    s_rx_bytes += len;
    if (len < 14) return;
    u16 et = (u16)((frame[12] << 8) | frame[13]);

    if (et == 0x0806 && len >= 14 + sizeof(arp_packet_t)) {
        const arp_packet_t *a = (const arp_packet_t*)(frame + 14);
        u16 op = ntohs16(a->opcode);
        u32 sender_ip = ntohl32(a->sender_ip);
        u32 target_ip = ntohl32(a->target_ip);
#ifdef CAREOS_LINUX_SELFTEST
        static u32 answers;
        if (net_arp_lossy && op == 2 && (++answers & 1)) return;
#endif
        if (sender_ip) arp_set(sender_ip, a->sender_mac);     /* 0: somebody only looks whether an address is free */
        if (op == 1 && target_ip == nic_ip) arp_reply(a);
        return;
    }

    if (et != 0x0800 || len < 34) return;

    const ip_header_t *iph = (const ip_header_t*)(frame + 14);
    u32 ihl = (iph->version_ihl & 0x0f) * 4;
    const u8 *pl = (const u8*)iph + ihl;
    u32 total_len = ntohs16(iph->total_len);
    u32 dst_ip = ntohl32(iph->dst_ip);
    if (ihl < 20 || total_len < ihl || len < 14 + total_len) return;
    u32 plen = total_len - ihl;
    /* DHCP: some servers send to the address they are about to give. */
    if (iph->protocol == IP_PROTO_UDP && plen >= 8 && be16(pl) == DHCP_SERVER_PORT && be16(pl + 2) == DHCP_CLIENT_PORT) {
        u32 n = be16(pl + 4);
        if (n >= 8 && n <= plen) dhcp_input(&s_dhcp, timer_ms(), pl + 8, n - 8);
        return;
    }
    if (inet_is_multicast(dst_ip)) { inet_from_wire(ntohl32(iph->src_ip), dst_ip, iph->protocol, pl, plen); return; }
    if (dst_ip != nic_ip && dst_ip != 0xffffffffu && !(nic_netmask && dst_ip == (nic_ip | ~nic_netmask))) return;
    if (inet_from_wire(ntohl32(iph->src_ip), dst_ip, iph->protocol, pl, plen)) return;      /* a Linux program's */

    if (iph->protocol == IP_PROTO_UDP && plen >= 8) {
        const udp_header_t *u = (const udp_header_t*)pl;
        u16 dp = ntohs16(u->dst_port);
        for (int i = 0; i < MAX_SOCKETS; i++) {
            if (sockets[i].type == SOCK_UDP && sockets[i].local_port == dp) {
                u32 n = plen - 8;
                if (n > NET_BUF_SIZE) n = NET_BUF_SIZE;
                kmemcpy(sockets[i].rx_buf, pl + 8, n);
                sockets[i].rx_len = n;
            }
        }
        return;
    }

    if (iph->protocol == IP_PROTO_TCP && plen >= 20) {
        const tcp_header_t *t = (const tcp_header_t*)pl;
        u16 sp = ntohs16(t->src_port);
        for (int i = 0; i < MAX_SOCKETS; i++) {
            socket_t *s = &sockets[i];
            if (s->type != SOCK_TCP || s->remote_port != sp || s->local_port != ntohs16(t->dst_port)) continue;
            if (t->flags & 0x04) { s->peer_closed = true; continue; }   /* reset */

            if (s->state == SOCK_SYN_SENT && (t->flags & 0x12) == 0x12) {
                s->ack = htonl32(t->seq) + 1;
                s->state = SOCK_ESTABLISHED;
                tcp_flags(s, 0x10, NULL, 0);
            } else if (s->state == SOCK_ESTABLISHED) {
                /* Accept payload on ANY in-order segment, not just PSH ones --
                 * servers frequently send TLS records without PSH set, and the
                 * old PSH requirement dropped them. Only in-order data (seq ==
                 * next expected) is taken; retransmits/out-of-order are ignored
                 * and the sender retransmits. */
                u32 doff    = (t->data_offset >> 4) * 4;
                u32 seg_seq = htonl32(t->seq);
                u32 tl      = (plen > doff) ? (plen - doff) : 0;
                u32 fin_seq = seg_seq + tl;                 /* where the FIN sits: after all of this segment's data */
                if (tl > 0) {
                    if (seg_seq == s->ack) {
                        u32 take = tl;
                        if (take > NET_BUF_SIZE - s->rx_len) take = NET_BUF_SIZE - s->rx_len;   /* the rest comes again */
                        kmemcpy(s->rx_buf + s->rx_len, pl + doff, take);
                        s->rx_len += take;
                        s->ack = seg_seq + take;
                    }
                    tcp_flags(s, 0x10, NULL, 0);   /* cumulative ACK */
                }
                /* Server FIN: only once every byte before it has arrived. A FIN
                 * past a gap (data dropped because the buffer was full, or lost)
                 * used to end the connection there, cutting the answer short at
                 * a multiple of the buffer; now it is left for the resend. */
                if ((t->flags & 0x01) && fin_seq == s->ack) {
                    s->ack = fin_seq + 1;
                    tcp_flags(s, 0x10, NULL, 0);
                    s->peer_closed = true;
                }
            }
        }
    }
}

/* DNS */
static int dns_encode_name(const char *host, u8 *out, u32 max);

static int dns_skip_name(const u8 *pkt, u32 len, u32 *off){
    u32 o = *off;
    if (o >= len) return -1;

    while (o < len) {
        u8 c = pkt[o++];
        if (c == 0) { *off = o; return 0; }
        if ((c & 0xC0) == 0xC0) {
            if (o >= len) return -1;
            o++;
            *off = o;
            return 0;
        }
        if (c > 63 || o + c > len) return -1;
        o += c;
    }
    return -1;
}

static int dns_encode_name(const char *host, u8 *out, u32 max){
    u32 o = 0;
    const char *seg = host;
    const char *p = host;

    while (1) {
        if (*p == '.' || *p == '\0') {
            u32 len = (u32)(p - seg);
            if (len == 0 || len > 63) return -1;
            if (o + 1 + len >= max) return -1;
            out[o++] = (u8)len;
            for (u32 i = 0; i < len; i++) out[o++] = (u8)seg[i];
            if (*p == '\0') break;
            seg = p + 1;
        }
        p++;
    }

    if (o + 1 > max) return -1;
    out[o++] = 0;
    return (int)o;
}

static int dns_query_a(const char *host, u32 *out){
    if (!host || !out || !nic_up || dns_server == 0) return -1;

    int fd = sock_create(SOCK_UDP);
    if (fd < 0) return -1;

    socket_t *s = &sockets[fd];
    s->remote_ip = dns_server;
    s->remote_port = 53;

    u8 req[256];
    kmemset(req, 0, sizeof(req));

    u16 txid = ++dns_next_id;
    wr16(req + 0, txid);
    wr16(req + 2, 0x0100);
    wr16(req + 4, 1);

    int qn = dns_encode_name(host, req + 12, sizeof(req) - 12 - 4);
    if (qn < 0) { sock_close(fd); return -1; }

    u32 qoff = 12u + (u32)qn;
    wr16(req + qoff + 0, 1);
    wr16(req + qoff + 2, 1);

    /* Send the query and retransmit it if no reply arrives. UDP is lossy, and
     * the very first packet after boot is frequently dropped while the DNS
     * server's ARP entry is still being resolved (ip_send silently drops on an
     * ARP miss). Without a resend the first lookup after boot always fails --
     * which surfaced as intermittent "DNS lookup failed" in the browser even
     * though the network was fine. TCP already survives this via its SYN
     * retransmit; give DNS the same resilience. ~700 ms per try, up to 5 tries,
     * fewer when each has to look for the server first: the desktop may be
     * waiting, and it gives up on an app after 6 s. */
    u32 t0 = timer_ms();
    if (sock_send(fd, req, qoff + 4) <= 0) { sock_close(fd); return -1; }

    u8 resp[512];
    int n = -1;
    for (int attempt = 0; attempt < 5 && timer_ms() - t0 < 3500; attempt++) {
        if (attempt > 0 && sock_send(fd, req, qoff + 4) <= 0) break;
        u32 deadline = timer_ms() + 700;
        while (timer_ms() < deadline) {
            net_poll();
            if (s->rx_len > 0) { n = sock_recv(fd, resp, sizeof(resp)); break; }
            timer_wait(5);
        }
        if (n >= 12) break;
    }
    sock_close(fd);
    if (n < 12) return -1;

    if (be16(resp + 0) != txid) return -1;
    u16 flags = be16(resp + 2);
    if ((flags & 0x8000) == 0) return -1;
    if ((flags & 0x000f) != 0) return -1;

    u16 qd = be16(resp + 4);
    u16 an = be16(resp + 6);
    if (an == 0) return -1;

    u32 off = 12;
    for (u16 i = 0; i < qd; i++) {
        if (dns_skip_name(resp, (u32)n, &off) != 0) return -1;
        if (off + 4 > (u32)n) return -1;
        off += 4;
    }

    for (u16 i = 0; i < an; i++) {
        if (dns_skip_name(resp, (u32)n, &off) != 0) return -1;
        if (off + 10 > (u32)n) return -1;

        u16 type = be16(resp + off + 0);
        u16 cls  = be16(resp + off + 2);
        u16 rdlen = be16(resp + off + 8);
        off += 10;

        if (off + rdlen > (u32)n) return -1;
        if (type == 1 && cls == 1 && rdlen == 4) {
            *out = ((u32)resp[off] << 24) | ((u32)resp[off+1] << 16) |
                   ((u32)resp[off+2] << 8) | (u32)resp[off+3];
            return 0;
        }
        off += rdlen;
    }

    return -1;
}

int dns_resolve(const char *host, u32 *out){
    if (!host || !out) return -1;

    /* Numeric IPv4 fast-path */
    u32 nums[4];
    int ni = 0;
    u32 cur = 0;
    bool in_num = false;
    const char *p = host;

    while (*p && ni < 4) {
        if (*p >= '0' && *p <= '9') {
            cur = cur * 10 + (u32)(*p - '0');
            in_num = true;
            if (cur > 255) break;
        } else if (*p == '.' && in_num) {
            nums[ni++] = cur;
            cur = 0;
            in_num = false;
        } else {
            break;
        }
        p++;
    }
    if (in_num && ni == 3) {
        nums[3] = cur;
        ni = 4;
    }
    if (ni == 4) {
        *out = (nums[0] << 24) | (nums[1] << 16) | (nums[2] << 8) | nums[3];
        return 0;
    }

    /* Real DNS first -- the NIC works now, so query the resolver rather than
     * trusting a static table. The old public entries (example.com, google.com)
     * were removed: they had become stale addresses that overrode live DNS and
     * pointed at dead servers. */
    if (dns_query_a(host, out) == 0) return 0;

    /* Fallback only for local / special names when DNS is unavailable. */
    struct { const char *n; u32 ip; } known[] = {
        {"localhost", 0x7f000001u},
        {"careos.dev", (192u<<24)|(168u<<16)|(1u<<8)|1u},
        {NULL, 0}
    };
    for (int i = 0; known[i].n; i++)
        if (kstrcmp(known[i].n, host) == 0) {
            *out = known[i].ip;
            return 0;
        }

    return -1;
}

/* HTTP request: method, extra header lines ("Name: value\r\n", or NULL) and an
 * optional body. Returns the bytes of the raw response or -1. The work is in
 * net/tls.c (http_exchange), shared with HTTPS. */
int http_request(const char *host, u16 port, const char *method, const char *path, const char *headers,
                 const u8 *body, u32 body_len, char *resp, u32 maxlen){
    return http_exchange(host, port, false, method, path, headers, body, body_len, resp, maxlen);
}

/* HTTP GET */
int http_get(const char *host, u16 port, const char *path, char *resp, u32 maxlen){
    return http_request(host, port, "GET", path, NULL, NULL, 0, resp, maxlen);
}

/* Accessors expected by shell.c / apps.c / wm.c */
bool net_is_up(void){ return nic_up; }
u32 net_get_ip(void){ return nic_ip; }
const char *net_last_error(void){ return net_error_buf; }

void http_decode_chunked(char *buf, u32 len, u32 *out_len) {
    char *src = buf, *dst = buf;
    char *end = buf + len;
    *out_len = 0;
    while (src < end) {
        while (src < end && (*src == '\r' || *src == '\n')) src++;
        u32 chunk_size = 0;
        while (src < end && *src != '\r' && *src != '\n') {
            char h = *src++;
            u32 v = 0;
            if (h>='0'&&h<='9') v=(u32)(h-'0');
            else if (h>='a'&&h<='f') v=(u32)(h-'a'+10);
            else if (h>='A'&&h<='F') v=(u32)(h-'A'+10);
            else break;
            chunk_size = chunk_size * 16 + v;
        }
        while (src < end && (*src == '\r' || *src == '\n')) src++;
        if (chunk_size == 0) break;
        u32 avail = (u32)(end - src);
        u32 to_copy = avail < chunk_size ? avail : chunk_size;
        if (dst != src) kmemcpy(dst, src, to_copy);
        dst += to_copy; src += chunk_size;
        *out_len += to_copy;
        while (src < end && (*src == '\r' || *src == '\n')) src++;
    }
    *dst = '\0';
}

#ifdef CAREOS_BLK_SELFTEST
/* Boot-time NIC self-test: wait for an address, ping the gateway (forces ARP +
 * ICMP through whichever NIC driver is active), report RX growth + ARP result. */
void net_selftest(void){
    u32 rx0 = s_rx_bytes;
    for (int i = 0; i < 600 && !nic_up; i++) { task_yield(); timer_wait(5); }
    net_lock();
    icmp_ping(nic_gateway, 1);
    for (int i = 0; i < 20; i++) { net_poll(); timer_wait(5); }
    bool there = arp_lookup(nic_gateway) != NULL;
    net_unlock();
    serial_write(there ? "[net-test] ARP resolved gateway\n" : "[net-test] ARP FAILED\n");
    serial_write(s_rx_bytes > rx0 ? "[net-test] RX frames received OK\n" : "[net-test] NO RX\n");
}
#endif

void net_error_clear(void){ net_error_buf[0] = 0; }
