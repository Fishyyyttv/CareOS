/* CareOS kernel/linux/lx_netif.c -- the network's interfaces as Linux programs
 * ask for them: interface ioctls, AF_NETLINK sockets (getifaddrs, routes), and
 * the text of /proc/net and /sys/class/net. There are two: lo, and eth0 when
 * the machine has a network card. Programs may look, not change. */
#include "lx_sock.h"

#define UP(x) ((void *)(uintptr_t)(x))
extern bool e1000_is_up(void);
extern u32  e1000_link_mbps(void);
extern void net_get_mac(u8 mac[6]);
extern void net_get_counters(u32 *rx, u32 *tx);

typedef struct { const char *name; u32 index, flags, mtu, ip, mask, gw, bcast; u16 type; u8 mac[6]; } netif_t;
#define IF_UP 1u
#define IF_BROADCAST 2u
#define IF_LOOPBACK 8u
#define IF_RUNNING 0x40u
#define IF_MULTICAST 0x1000u
#define IF_LOWER_UP 0x10000u

static bool netif(u32 index, netif_t *o) {
    kmemset(o, 0, sizeof *o);
    o->index = index;
    if (index == 1) {
        o->name = "lo"; o->flags = IF_UP | IF_LOOPBACK | IF_RUNNING | IF_LOWER_UP; o->mtu = 65536; o->type = 772;
        o->ip = 0x7F000001u; o->mask = 0xFF000000u;
        return true;
    }
    if (index != 2 || !e1000_is_up()) return false;
    net_status_t s; net_status(&s);
    o->name = "eth0"; o->mtu = 1500; o->type = 1; net_get_mac(o->mac);
    o->flags = IF_UP | IF_BROADCAST | IF_MULTICAST;
    if (s.ip && s.ip >> 24 != 127) {
        o->flags |= IF_RUNNING | IF_LOWER_UP;
        o->ip = s.ip; o->mask = s.mask ? s.mask : 0xFFFFFF00u; o->gw = s.gateway; o->bcast = o->ip | ~o->mask;
    }
    return true;
}
static u32 bits(u32 mask) { u32 n = 0; while (mask & 0x80000000u) { n++; mask <<= 1; } return n; }
static void be(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

/* Which interface a multicast option means: by index, by address, or any. 0: none such. */
u32 lx_netif_find(u32 index, u32 ip) {
    netif_t n;
    if (index) return netif(index, &n) ? index : 0;
    for (u32 i = 2; i; i--) if (netif(i, &n) && (ip ? n.ip == ip : i == 2 || !netif(2, &n))) return i;
    return 0;
}
u32 lx_netif_ip(u32 index) { netif_t n; return netif(index, &n) ? n.ip : 0; }

/* ── ioctls ───────────────────────────────────────────────────────────────── */
static void sockaddr(u8 *a, u32 ip) { kmemset(a, 0, 16); a[0] = LX_AF_INET; be(a + 4, ip); }
/* -ENOTTY: not one about interfaces. */
i64 lx_netif_ioctl(u64 req, u64 arg) {
    if (req >> 8 == 0x8B) return -LX_EOPNOTSUPP;           /* wireless: these are wired */
    if (req >> 8 != 0x89) return -LX_ENOTTY;
    netif_t n; u8 r[40];
    if (req == 0x8912) {                                   /* SIOCGIFCONF: struct ifconf */
        struct { i32 len, pad; u64 buf; } c;
        if (copy_from_user(&c, UP(arg), sizeof c)) return -LX_EFAULT;
        i32 at = 0;
        for (u32 i = 1; i <= 2; i++) {
            if (!netif(i, &n) || !n.ip) continue;
            if (c.buf) {
                if (at + (i32)sizeof r > c.len) break;
                kmemset(r, 0, sizeof r); kstrcpy((char *)r, n.name); sockaddr(r + 16, n.ip);
                if (copy_to_user(UP(c.buf + (u64)at), r, sizeof r)) return -LX_EFAULT;
            }
            at += (i32)sizeof r;
        }
        return copy_to_user(UP(arg), &at, 4) ? -LX_EFAULT : 0;
    }
    if (copy_from_user(r, UP(arg), sizeof r)) return -LX_EFAULT;
    r[15] = 0;
    i32 v; kmemcpy(&v, r + 16, 4);
    if (req == 0x8910) {                                   /* SIOCGIFNAME */
        if (!netif((u32)v, &n)) return -LX_ENODEV;
        kmemset(r, 0, 16); kstrcpy((char *)r, n.name);
        return copy_to_user(UP(arg), r, 16) ? -LX_EFAULT : 0;
    }
    u32 i = 1;
    while (i <= 2 && !(netif(i, &n) && !kstrcmp((char *)r, n.name))) i++;
    if (i > 2) return -LX_ENODEV;
    kmemset(r + 16, 0, 24);
    switch (req) {
    case 0x8913: r[16] = (u8)n.flags; r[17] = (u8)(n.flags >> 8); break;
    case 0x8915: if (!n.ip) return -LX_EADDRNOTAVAIL; sockaddr(r + 16, n.ip); break;
    case 0x8919: if (!n.ip) return -LX_EADDRNOTAVAIL; sockaddr(r + 16, n.bcast); break;
    case 0x891B: if (!n.ip) return -LX_EADDRNOTAVAIL; sockaddr(r + 16, n.mask); break;
    case 0x891D: break;                                                                 /* the metric */
    case 0x8921: kmemcpy(r + 16, &n.mtu, 4); break;
    case 0x8927: r[16] = (u8)n.type; r[17] = (u8)(n.type >> 8); kmemcpy(r + 18, n.mac, 6); break;
    case 0x8933: kmemcpy(r + 16, &n.index, 4); break;
    case 0x8942: v = 1000; kmemcpy(r + 16, &v, 4); break;
    case 0x8914: case 0x8916: case 0x891A: case 0x891C: case 0x8922: case 0x8924: return -LX_EPERM;   /* setting them */
    default: return -LX_EOPNOTSUPP;
    }
    return copy_to_user(UP(arg), r, sizeof r) ? -LX_EFAULT : 0;
}

/* ── files ────────────────────────────────────────────────────────────────── */
/* /proc/net/<what> into b (2 KiB); its length. */
u32 lx_netif_proc(const char *what, char *b) {
    netif_t n; char *p = b; *p = 0;
    if (!kstrcmp(what, "dev")) {
        p += ksprintf(p, "Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
        for (u32 i = 1; i <= 2; i++) if (netif(i, &n)) {
            u32 rx = 0, tx = 0; if (i == 2) net_get_counters(&rx, &tx);
            p += ksprintf(p, "%s: %u %u 0 0 0 0 0 0 %u %u 0 0 0 0 0 0\n", n.name, rx, rx / 1000, tx, tx / 1000);
        }
    } else if (!kstrcmp(what, "route")) {
        p += ksprintf(p, "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n");
        if (netif(2, &n) && n.ip) {
            u32 g = __builtin_bswap32(n.gw), d = __builtin_bswap32(n.ip & n.mask), m = __builtin_bswap32(n.mask);
            if (g) p += ksprintf(p, "eth0\t00000000\t%08X\t0003\t0\t0\t100\t00000000\t0\t0\t0\n", g);
            p += ksprintf(p, "eth0\t%08X\t00000000\t0001\t0\t0\t100\t%08X\t0\t0\t0\n", d, m);
        }
    }
    return (u32)(p - b);
}
/* /sys/class/net/<interface>/<what>. false: no such interface. */
bool lx_netif_sys(u32 index, const char *what, char b[64]) {
    netif_t n; b[0] = 0;
    if (!netif(index, &n)) return false;
    bool on = (n.flags & IF_RUNNING) != 0;
    if (!kstrcmp(what, "address")) ksprintf(b, "%02x:%02x:%02x:%02x:%02x:%02x\n", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    else if (!kstrcmp(what, "operstate")) kstrcpy(b, index == 1 ? "unknown\n" : on ? "up\n" : "down\n");
    else if (!kstrcmp(what, "carrier")) kstrcpy(b, on ? "1\n" : "0\n");
    else if (!kstrcmp(what, "mtu")) ksprintf(b, "%u\n", n.mtu);
    else if (!kstrcmp(what, "type")) ksprintf(b, "%u\n", (u32)n.type);
    else if (!kstrcmp(what, "ifindex")) ksprintf(b, "%u\n", n.index);
    else if (!kstrcmp(what, "flags")) ksprintf(b, "0x%x\n", n.flags & 0xFFFFu);
    else if (!kstrcmp(what, "speed")) ksprintf(b, "%u\n", index == 2 ? e1000_link_mbps() : 0);
    return true;
}

/* ── AF_NETLINK ───────────────────────────────────────────────────────────── */
/* NETLINK_ROUTE answers questions about links, addresses and routes;
 * NETLINK_KOBJECT_UEVENT can be listened to and stays silent. An answer is
 * complete in one message, its end mark included. */
typedef struct nlmsg { struct nlmsg *next; u32 len; u8 b[]; } nlmsg_t;
typedef struct { u32 pid, groups; nlmsg_t *h, *t; u32 n; } nl_t;
#define NL(s) ((nl_t *)(s)->ep)
#define NL_WAIT_MAX 64u
enum { NLMSG_ERROR = 2, NLMSG_DONE = 3, F_REQUEST = 1, F_MULTI = 2, F_ACK = 4, F_DUMP = 0x300 };
typedef struct { u32 len; u16 type, flags; u32 seq, pid; } nlhdr_t;

typedef struct { u8 *b; u32 n, cap, msg; } out_t;
static void raw(out_t *o, const void *p, u32 n) {
    u32 pad = (4 - (n & 3)) & 3;
    if (o->n + n + pad > o->cap) return;                   /* cannot be: cap is made for all there is */
    kmemcpy(o->b + o->n, p, n); kmemset(o->b + o->n + n, 0, pad);
    o->n += n + pad;
}
static void attr(out_t *o, u16 type, const void *p, u32 n) { u16 h[2] = { (u16)(4 + n), type }; raw(o, h, 4); raw(o, p, n); }
static void attr32(out_t *o, u16 type, u32 v) { attr(o, type, &v, 4); }
static void attrip(out_t *o, u16 type, u32 ip) { u8 a[4]; be(a, ip); attr(o, type, a, 4); }
static void begin(out_t *o, u16 type, u16 flags, const nlhdr_t *q, u32 pid) { o->msg = o->n; nlhdr_t h = { 0, type, flags, q->seq, pid }; raw(o, &h, sizeof h); }
static void finish(out_t *o) { u32 n = o->n - o->msg; kmemcpy(o->b + o->msg, &n, 4); }

static void put_link(out_t *o, const netif_t *n, const nlhdr_t *q, u32 pid, u16 fl) {
    static const u8 all[6] = { 255, 255, 255, 255, 255, 255 }, none[6];
    struct { u8 fam, pad; u16 type; u32 index, flags, change; } m = { 0, 0, n->type, n->index, n->flags, 0 };
    begin(o, 16, fl, q, pid); raw(o, &m, sizeof m);
    attr(o, 3, n->name, (u32)kstrlen(n->name) + 1);
    attr32(o, 13, 1000); attr32(o, 4, n->mtu);
    u8 st = n->index == 1 ? 0 : n->flags & IF_RUNNING ? 6 : 2; attr(o, 16, &st, 1);
    attr(o, 1, n->mac, 6); attr(o, 2, n->index == 1 ? none : all, 6);
    finish(o);
}
static void put_address(out_t *o, const netif_t *n, const nlhdr_t *q, u32 pid) {
    struct { u8 fam, bits, flags, scope; u32 index; } m = { LX_AF_INET, (u8)bits(n->mask), 0x80, n->index == 1 ? 254 : 0, n->index };
    begin(o, 20, F_MULTI, q, pid); raw(o, &m, sizeof m);
    attrip(o, 1, n->ip); attrip(o, 2, n->ip);
    if (n->bcast) attrip(o, 4, n->bcast);
    attr(o, 3, n->name, (u32)kstrlen(n->name) + 1); attr32(o, 8, 0x80);
    finish(o);
}
static void put_route(out_t *o, const netif_t *n, bool gateway, const nlhdr_t *q, u32 pid) {
    struct { u8 fam, dst, src, tos, table, proto, scope, type; u32 flags; } m = { LX_AF_INET, gateway ? 0 : (u8)bits(n->mask), 0, 0, 254, gateway ? 16 : 2, gateway ? 0 : 253, 1, 0 };
    begin(o, 24, F_MULTI, q, pid); raw(o, &m, sizeof m);
    attr32(o, 15, 254);
    if (gateway) attrip(o, 5, n->gw); else attrip(o, 1, n->ip & n->mask);
    attrip(o, 7, n->ip); attr32(o, 4, n->index); attr32(o, 6, 100);
    finish(o);
}
static void put_error(out_t *o, i32 e, const nlhdr_t *q, u32 pid) { begin(o, NLMSG_ERROR, 0, q, pid); raw(o, &e, 4); raw(o, q, sizeof *q); finish(o); }

/* One question; the answer into o. */
static void ask(out_t *o, const u8 *b, const nlhdr_t *q, u32 pid) {
    netif_t n; u8 fam = q->len > sizeof *q ? b[sizeof *q] : 0; bool dump = (q->flags & F_DUMP) != 0;
    if (q->type == 18 && !dump) {                          /* one link, by number or by name */
        u32 index = 0; char name[16] = "";
        if (q->len >= sizeof *q + 16) kmemcpy(&index, b + sizeof *q + 4, 4);
        for (u32 at = sizeof *q + 16; at + 4 <= q->len;) {
            u16 a[2]; kmemcpy(a, b + at, 4);
            if (a[0] < 4 || a[0] > q->len - at) break;
            if (a[1] == 3) { u32 l = a[0] - 4u; if (l > 15) l = 15; kmemcpy(name, b + at + 4, l); name[l] = 0; }
            at += (a[0] + 3u) & ~3u;
        }
        for (u32 i = 1; i <= 2; i++) if (netif(i, &n) && (index ? i == index : !kstrcmp(name, n.name))) { put_link(o, &n, q, pid, 0); return; }
        put_error(o, -LX_ENODEV, q, pid);
        return;
    }
    if (!dump || (q->type != 18 && q->type != 22 && q->type != 26)) {
        bool sets = q->type >= 16 && q->type < 112 && (q->type & 3) != 2;
        put_error(o, sets ? -LX_EPERM : -LX_EOPNOTSUPP, q, pid);
        return;
    }
    bool v4 = !fam || fam == LX_AF_INET;
    if (q->type == 18) { for (u32 i = 1; i <= 2; i++) if (netif(i, &n)) put_link(o, &n, q, pid, F_MULTI); }
    else if (q->type == 22) { for (u32 i = 1; v4 && i <= 2; i++) if (netif(i, &n) && n.ip) put_address(o, &n, q, pid); }
    else if (v4 && netif(2, &n) && n.ip) { if (n.gw) put_route(o, &n, true, q, pid); put_route(o, &n, false, q, pid); }
    i32 zero = 0;
    begin(o, NLMSG_DONE, F_MULTI, q, pid); raw(o, &zero, 4); finish(o);
}

static void autobind(lx_sock_t *s) {
    if (NL(s)->pid) return;
    u32 pid = lx_sock_mycred().pid;
    for (lx_sock_t *x = lx_sock_first(); x; x = x->next)
        if (x != s && x->family == LX_AF_NETLINK && x->proto == s->proto && x->ep && NL(x)->pid == pid) {      /* the program has one already: any other number */
            static u32 more; pid = 0x80000000u + ++more % 0x40000000u;
            break;
        }
    NL(s)->pid = pid;
}
int lx_netlink_init(lx_sock_t *s) {
    nl_t *n = (nl_t *)kmalloc(sizeof *n);
    if (!n) return -LX_ENOBUFS;
    kmemset(n, 0, sizeof *n);
    s->ep = n;
    return 0;
}
static int nl_bind(lx_sock_t *s, const u8 *a, u32 len) {
    if (len < 12) return -LX_EINVAL;
    if ((a[0] | a[1] << 8) != LX_AF_NETLINK) return -LX_EINVAL;
    u32 pid; int rc = 0; kmemcpy(&pid, a + 4, 4);
    u64 f = lx_irq_save();
    if (NL(s)->pid && pid && NL(s)->pid != pid) rc = -LX_EINVAL;
    for (lx_sock_t *x = lx_sock_first(); x && pid && !rc; x = x->next)
        if (x != s && x->family == LX_AF_NETLINK && x->proto == s->proto && x->ep && NL(x)->pid == pid) rc = -LX_EADDRINUSE;
    if (!rc) { if (pid) NL(s)->pid = pid; else autobind(s); kmemcpy(&NL(s)->groups, a + 8, 4); }
    lx_irq_restore(f);
    return rc;
}
static int nl_connect(lx_sock_t *s, const u8 *a, u32 len, bool nonblock) {
    (void)nonblock;
    if (len < 2) return -LX_EINVAL;
    if ((a[0] | a[1] << 8) != LX_AF_NETLINK) return (a[0] | a[1]) ? -LX_EINVAL : 0;
    u64 f = lx_irq_save(); autobind(s); lx_irq_restore(f);
    return 0;
}
static int nl_listen(lx_sock_t *s, u32 n) { (void)s; (void)n; return -LX_EOPNOTSUPP; }
static int nl_accept(lx_sock_t *s, lx_sock_t **out) { (void)s; (void)out; return -LX_EOPNOTSUPP; }
static i64 nl_send(lx_sock_t *s, lx_skout_t *o) {
    nl_t *nl = NL(s);
    u32 to = 0;
    if (o->to) { if (o->tolen < 12 || (o->to[0] | o->to[1] << 8) != LX_AF_NETLINK) return -LX_EINVAL; kmemcpy(&to, o->to + 4, 4); }
    if (to) return -LX_ECONNREFUSED;                       /* programs do not talk to each other this way here */
    if (s->proto) return -LX_EPERM;
    autobind(s);
    for (u32 at = 0; at + sizeof(nlhdr_t) <= o->n;) {
        nlhdr_t q; kmemcpy(&q, o->buf + at, sizeof q);
        if (q.len < sizeof q || q.len > o->n - at) break;
        if ((q.flags & F_REQUEST) && q.type >= 16) {
            if (nl->n >= NL_WAIT_MAX) return -LX_ENOBUFS;
            nlmsg_t *m = (nlmsg_t *)kmalloc(sizeof *m + 1024);
            if (!m) return -LX_ENOBUFS;
            out_t r = { m->b, 0, 1024, 0 };
            ask(&r, o->buf + at, &q, nl->pid);
            m->len = r.n; m->next = 0;
            if (nl->t) nl->t->next = m; else nl->h = m;
            nl->t = m; nl->n++;
            lx_waitq_wake_in(&s->wq);
        }
        u32 step = (q.len + 3) & ~3u;
        if (step >= o->n - at) break;
        at += step;
    }
    return o->n;
}
static i64 nl_recv(lx_sock_t *s, lx_skin_t *in) {
    nl_t *nl = NL(s); nlmsg_t *m = nl->h;
    if (!m) return s->rd_shut ? 0 : -LX_EAGAIN;
    i64 whole = m->len;
    kmemcpy(in->buf, m->b, m->len < in->n ? m->len : in->n);
    in->trunc = m->len > in->n;
    kmemset(in->from, 0, 12); in->from[0] = LX_AF_NETLINK; in->fromlen = 12;       /* from the kernel */
    if (!in->peek) { nl->h = m->next; if (!nl->h) nl->t = 0; nl->n--; kfree(m); }
    return whole;
}
static int nl_shutdown(lx_sock_t *s, bool rd, bool wr) { (void)s; (void)rd; (void)wr; return -LX_EOPNOTSUPP; }
static u32 nl_poll(lx_sock_t *s) { return LX_POLLOUT | (NL(s) && NL(s)->h ? LX_POLLIN : 0); }
static int nl_name(lx_sock_t *s, bool peer, u8 *out) {
    kmemset(out, 0, 12); out[0] = LX_AF_NETLINK;
    if (!peer) { kmemcpy(out + 4, &NL(s)->pid, 4); kmemcpy(out + 8, &NL(s)->groups, 4); }
    return 12;
}
static u32 nl_unread(lx_sock_t *s) { return NL(s) && NL(s)->h ? NL(s)->h->len : 0; }
static int nl_error(lx_sock_t *s) { (void)s; return 0; }
static int nl_option(lx_sock_t *s, int level, int name, void *v, u32 *len, bool set) {     /* SOL_NETLINK: taken, nothing depends on them */
    (void)s; (void)name;
    if (level != 270) return -LX_ENOPROTOOPT;
    if (!set) { kmemset(v, 0, 4); *len = 4; }
    return 0;
}
static void nl_end(lx_sock_t *s) {
    u64 f = lx_irq_save(); nl_t *n = NL(s); s->ep = 0; lx_irq_restore(f);
    if (!n) return;
    while (n->h) { nlmsg_t *m = n->h; n->h = m->next; kfree(m); }
    kfree(n);
}
const lx_sock_ops_t lx_netlink_ops = {
    .bind = nl_bind, .connect = nl_connect, .listen = nl_listen, .accept = nl_accept,
    .send = nl_send, .recv = nl_recv, .shutdown = nl_shutdown, .poll = nl_poll, .name = nl_name,
    .unread = nl_unread, .error = nl_error, .option = nl_option, .end = nl_end,
};
