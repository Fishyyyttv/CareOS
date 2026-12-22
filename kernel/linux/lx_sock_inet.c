/* CareOS kernel/linux/lx_sock_inet.c -- AF_INET: TCP and UDP over net/inet.c. */
#include "lx_sock.h"
#include "../../net/inet_glue.h"

#define EP(s) ((inet_ep_t *)(s)->ep)

static void on_wake(void *ctx, u32 what) {
    lx_waitq_t *q = &((lx_sock_t *)ctx)->wq;
    if (what == INET_IN) lx_waitq_wake_in(q); else if (what == INET_OUT) lx_waitq_wake_out(q); else lx_waitq_wake(q);
}
int lx_inet_init(lx_sock_t *s) {
    u64 f = lx_irq_save();
    s->ep = inet_new(s->proto, on_wake, s);
    lx_irq_restore(f);
    s->ipopt[2] = 64;                                      /* IP_TTL */
    s->ipopt[33] = s->ipopt[34] = 1;                       /* IP_MULTICAST_TTL, _LOOP */
    return s->ep ? 0 : -LX_ENOBUFS;
}
static void in_kick(lx_sock_t *s) {
    u32 rip = 0;
    u64 f = lx_irq_save();
    if (s->ep) inet_names(EP(s), 0, 0, &rip, 0);
    bool wire = s->type == LX_SOCK_DGRAM || !inet_is_local(rip);
    lx_irq_restore(f);
    inet_kick(wire);
}

/* struct sockaddr_in, both ways */
static int parse(const u8 *a, u32 len, u32 *ip, u16 *port) {
    if (len < 16) return -LX_EINVAL;
    u32 fam = a[0] | a[1] << 8;
    if (fam != LX_AF_INET && fam != 0) return -LX_EAFNOSUPPORT;
    *port = (u16)(a[2] << 8 | a[3]);
    *ip = (u32)a[4] << 24 | (u32)a[5] << 16 | (u32)a[6] << 8 | a[7];
    return 0;
}
static u32 put(u8 *a, u32 ip, u16 port) {
    kmemset(a, 0, 16);
    a[0] = LX_AF_INET; a[2] = (u8)(port >> 8); a[3] = (u8)port;
    a[4] = (u8)(ip >> 24); a[5] = (u8)(ip >> 16); a[6] = (u8)(ip >> 8); a[7] = (u8)ip;
    return 16;
}

static int in_bind(lx_sock_t *s, const u8 *a, u32 len) {
    u32 ip; u16 port; int rc = parse(a, len, &ip, &port);
    if (rc) return rc;
    if (port && port < 1024 && lx_sock_mycred().uid) return -LX_EACCES;
    u64 f = lx_irq_save();
    rc = s->ep ? inet_bind(EP(s), ip, port, s->opt[2] || s->opt[15]) : -LX_EBADF;      /* SO_REUSEADDR, SO_REUSEPORT */
    lx_irq_restore(f);
    return rc;
}
/* A connect that failed leaves the socket as new, to try again with. */
static bool renew(lx_sock_t *s) {
    inet_ep_t *n = inet_new(s->proto, on_wake, s);
    if (!n) return false;
    inet_close(EP(s));
    s->ep = n;
    return true;
}
static int in_connect(lx_sock_t *s, const u8 *a, u32 len, bool nonblock) {
    u32 ip = 0; u16 port = 0;
    if (len < 2) return -LX_EINVAL;
    u64 f;
    if (!(a[0] | a[1])) {                                  /* AF_UNSPEC: no peer any more */
        if (s->type == LX_SOCK_STREAM) return -LX_EOPNOTSUPP;
        f = lx_irq_save(); if (s->ep) inet_disconnect(EP(s)); lx_irq_restore(f);
        return 0;
    }
    int rc = parse(a, len, &ip, &port);
    if (rc) return rc;
    if (ip == 0xFFFFFFFFu && !s->opt[6]) return -LX_EACCES;                            /* SO_BROADCAST */
    f = lx_irq_save();
    if (!s->ep) { lx_irq_restore(f); return -LX_EBADF; }
    if (s->connecting && !inet_connecting(EP(s))) {        /* the one before has ended: say how, once */
        s->connecting = false;
        int e = inet_take_error(EP(s));
        bool up = inet_connected(EP(s));
        if (up || e) { if (!up && !renew(s)) e = LX_ENOBUFS; lx_irq_restore(f); return -e; }
        if (!renew(s)) { lx_irq_restore(f); return -LX_ENOBUFS; }
    }
    rc = inet_connect(EP(s), ip, port, timer_ms());
    lx_irq_restore(f);
    in_kick(s);
    if (rc == -LX_EINPROGRESS) s->connecting = true;
    else if (rc != -LX_EALREADY) return rc;
    if (nonblock) return rc;
    u32 deadline = lx_sock_deadline(s->sndtimeo);
    f = lx_irq_save();
    rc = 0;
    while (!rc && s->ep && inet_connecting(EP(s))) rc = lx_sock_block(s, deadline);
    if (rc == -LX_EAGAIN) rc = -LX_EINPROGRESS;            /* SO_SNDTIMEO ran out: it goes on by itself */
    else if (!s->ep) rc = -LX_EBADF;
    else if (!rc) {
        s->connecting = false;
        rc = -inet_take_error(EP(s));
        if (rc && !renew(s)) rc = -LX_ENOBUFS;
    }
    lx_irq_restore(f);
    return rc;
}
static int in_listen(lx_sock_t *s, u32 backlog) {
    if (s->type != LX_SOCK_STREAM) return -LX_EOPNOTSUPP;
    if (!s->ep) return -LX_EBADF;
    int rc = inet_listen(EP(s), backlog);
    if (!rc) s->listening = true;
    return rc;
}
static int in_accept(lx_sock_t *s, lx_sock_t **out) {
    if (s->type != LX_SOCK_STREAM) return -LX_EOPNOTSUPP;
    if (!s->listening || !s->ep) return -LX_EINVAL;
    if (!(inet_ready(EP(s)) & INET_IN)) return -LX_EAGAIN;
    lx_sock_t *n = lx_sock_new(LX_AF_INET, LX_SOCK_STREAM, s->proto, &lx_inet_ops);
    if (!n) return -LX_ENOBUFS;
    n->ep = inet_accept(EP(s), on_wake, n);
    n->ipopt[2] = 64;
    *out = n;
    return 0;
}
static i64 in_send(lx_sock_t *s, lx_skout_t *o) {
    if (!s->ep) return -LX_EBADF;
    if (s->type == LX_SOCK_STREAM) return inet_send(EP(s), o->buf, o->n);
    u32 ip = 0; u16 port = 0;
    if (o->to) {
        int rc = parse(o->to, o->tolen, &ip, &port);
        if (rc) return rc;
        if (!port) return -LX_EINVAL;
        if (ip == 0xFFFFFFFFu && !s->opt[6]) return -LX_EACCES;
    }
    return inet_sendto(EP(s), ip, port, o->buf, o->n);
}
static i64 in_recv(lx_sock_t *s, lx_skin_t *in) {
    if (!s->ep) return 0;
    if (s->type == LX_SOCK_STREAM) return inet_recv(EP(s), in->buf, in->n, in->peek);
    u32 ip = 0; u16 port = 0;
    i64 r = inet_recvfrom(EP(s), in->buf, in->n, &ip, &port, in->peek);
    if (r < 0) return r;
    in->trunc = r > in->n;
    in->fromlen = put(in->from, ip, port);
    return r;
}
static int in_shutdown(lx_sock_t *s, bool rd, bool wr) {
    if (!s->ep) return -LX_EBADF;
    int rc = inet_shutdown(EP(s), rd, wr);
    if (s->type == LX_SOCK_STREAM) s->listening = inet_listening(EP(s));       /* an accept() that waits ends */
    return rc;
}
static u32 in_poll(lx_sock_t *s) { return s->ep ? inet_ready(EP(s)) : LX_POLLHUP; }       /* the bits are poll's own */
static int in_name(lx_sock_t *s, bool peer, u8 *out) {
    if (!s->ep) return -LX_EBADF;
    u32 lip, rip; u16 lport, rport;
    inet_names(EP(s), &lip, &lport, &rip, &rport);
    if (peer && !inet_connected(EP(s))) return -LX_ENOTCONN;
    return (int)put(out, peer ? rip : lip, peer ? rport : lport);
}
static u32 in_unread(lx_sock_t *s) { return s->ep ? inet_unread(EP(s)) : 0; }
static int in_error(lx_sock_t *s) { return s->ep ? inet_take_error(EP(s)) : 0; }
/* Options of TCP (level 6) and IP (0) that programs set and that are only remembered. */
static int in_option(lx_sock_t *s, int level, int name, void *v, u32 *len, bool set) {
    static const u32 TCP_OK = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 8 | 1u << 9 | 1u << 10 | 1u << 12 | 1u << 18 | 1u << 25;
    static const u64 IP_OK = 1ull << 1 | 1ull << 2 | 1ull << 8 | 1ull << 10 | 1ull << 11 | 1ull << 12 | 1ull << 13 | 1ull << 15 | 1ull << 24 | 1ull << 33 | 1ull << 34;
    i32 *at = 0;
    if (level == 0 && s->type == LX_SOCK_DGRAM && (name == 32 || name == 35 || name == 36 || name == 42 || name == 45)) {
        const u8 *b = (const u8 *)v; u32 group, ip = 0, index = 0, i;
#define IP_AT(p) ((u32)(p)[0] << 24 | (u32)(p)[1] << 16 | (u32)(p)[2] << 8 | (p)[3])
        if (!set) {                                        /* IP_MULTICAST_IF: its address */
            if (name != 32) return -LX_ENOPROTOOPT;
            put((u8 *)v, (u32)s->ipopt[32], 0); kmemcpy(v, (u8 *)v + 4, 4); *len = 4;
            return 0;
        }
        if (name == 32) {
            if (*len < 4) return -LX_EINVAL;
            if (*len >= 8) { ip = IP_AT(b + 4); if (*len >= 12) kmemcpy(&index, b + 8, 4); } else ip = IP_AT(b);
            if (!ip && !index) { s->ipopt[32] = 0; return 0; }
            if (!(i = lx_netif_find(index, ip))) return -LX_EADDRNOTAVAIL;
            s->ipopt[32] = (i32)lx_netif_ip(i);
            return 0;
        }
        if (name >= 42) {                                  /* MCAST_JOIN_GROUP, _LEAVE_GROUP: struct group_req */
            if (*len < 16) return -LX_EINVAL;
            kmemcpy(&index, b, 4); if ((b[8] | b[9] << 8) != LX_AF_INET) return -LX_EADDRNOTAVAIL;
            group = IP_AT(b + 12);
        } else {
            if (*len < 8) return -LX_EINVAL;
            group = IP_AT(b); ip = IP_AT(b + 4); if (*len >= 12) kmemcpy(&index, b + 8, 4);
        }
        if (!inet_is_multicast(group)) return -LX_EINVAL;
        if (!lx_netif_find(index, ip)) return -LX_ENODEV;
        u64 f = lx_irq_save();
        int rc = !s->ep ? -LX_EBADF : name == 35 || name == 42 ? inet_join(EP(s), group) : inet_leave(EP(s), group);
        lx_irq_restore(f);
        return rc;
    }
    if (level == 6 && s->type == LX_SOCK_STREAM && name > 0 && name < 32 && (TCP_OK >> name & 1)) at = &s->tcpopt[name];
    else if (level == 0 && name > 0 && name < 40 && (IP_OK >> name & 1)) at = &s->ipopt[name];
    if (!at) return level == 6 || level == 0 || level == 17 ? -LX_ENOPROTOOPT : -LX_EOPNOTSUPP;
    if (!set) {
        i32 r = level == 6 && name == 2 ? 1460 : *at;      /* TCP_MAXSEG */
        kmemcpy(v, &r, 4); *len = 4;
        return 0;
    }
    if (*len < 1 || (level == 6 && *len < 4)) return -LX_EINVAL;
    kmemcpy(at, v, 4);
    if (level == 0 && name == 34) { *at = *at != 0; u64 f = lx_irq_save(); if (s->ep) inet_multicast_loop(EP(s), *at); lx_irq_restore(f); }
    return 0;
}
static void in_end(lx_sock_t *s) {
    u64 f = lx_irq_save();
    inet_ep_t *e = EP(s);
    s->ep = 0;
    if (e) inet_close(e);
    lx_irq_restore(f);
    /* A process that ends comes here with interrupts off: the adapter is not for
     * now. The network task sends the FIN or the reset within milliseconds. */
    inet_kick(false);
}

const lx_sock_ops_t lx_inet_ops = {
    .bind = in_bind, .connect = in_connect, .listen = in_listen, .accept = in_accept,
    .send = in_send, .recv = in_recv, .shutdown = in_shutdown, .poll = in_poll, .name = in_name,
    .unread = in_unread, .error = in_error, .option = in_option, .kick = in_kick, .end = in_end,
};
