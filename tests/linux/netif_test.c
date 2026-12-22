/* What programs ask about the network's interfaces, and multicast: what a
 * program needs to find other devices at home (mDNS, SSDP). */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
#define SA(a) ((struct sockaddr *)&(a)), sizeof(a)
static struct sockaddr_in at(const char *ip, int port) { struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((unsigned short)port) }; inet_pton(AF_INET, ip, &a.sin_addr); return a; }
static char eth[IFNAMSIZ]; static struct in_addr mine;

static void addresses(void) {
    struct ifaddrs *all = 0; int lo = 0, up = 0, hw = 0;
    CHECK(getifaddrs(&all) == 0);
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        CHECK(i->ifa_name && i->ifa_name[0]); if (!i->ifa_addr) continue;
        if (i->ifa_addr->sa_family == AF_PACKET) hw++;
        if (i->ifa_addr->sa_family != AF_INET) continue;
        struct sockaddr_in *a = (void *)i->ifa_addr, *m = (void *)i->ifa_netmask;
        if (i->ifa_flags & IFF_LOOPBACK) { if (ntohl(a->sin_addr.s_addr) >> 24 != 127) continue; lo++; CHECK(!strcmp(i->ifa_name, "lo") && ntohl(a->sin_addr.s_addr) == 0x7F000001 && m && ntohl(m->sin_addr.s_addr) == 0xFF000000); }
        else { up++; CHECK((i->ifa_flags & (IFF_UP | IFF_RUNNING | IFF_MULTICAST)) == (IFF_UP | IFF_RUNNING | IFF_MULTICAST)); CHECK(m && m->sin_addr.s_addr); snprintf(eth, sizeof eth, "%s", i->ifa_name); mine = a->sin_addr; }
    }
    CHECK(lo == 1); CHECK(up >= 1); CHECK(hw >= 2);
    if (all) freeifaddrs(all);
}
static void names(void) {
    char n[IFNAMSIZ]; unsigned x = if_nametoindex(eth);
    CHECK(x > 1); CHECK(if_indextoname(x, n) && !strcmp(n, eth)); CHECK(if_nametoindex("lo") == 1); CHECK(if_nametoindex("nosuch0") == 0 && errno == ENODEV);
    struct if_nameindex *l = if_nameindex(); int c = 0; CHECK(l); for (struct if_nameindex *i = l; i && i->if_index; i++) c++; CHECK(c >= 2); if (l) if_freenameindex(l);
}
static void ioctls(void) {
    int s = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq q[16], r; struct ifconf c = { .ifc_len = sizeof q, .ifc_req = q };
    CHECK(ioctl(s, SIOCGIFCONF, &c) == 0 && c.ifc_len >= (int)(2 * sizeof r)); int seen = 0;
    for (int i = 0; i < c.ifc_len / (int)sizeof r && i < 16; i++) if (!strcmp(q[i].ifr_name, eth)) { seen++; CHECK(((struct sockaddr_in *)&q[i].ifr_addr)->sin_addr.s_addr == mine.s_addr); }
    CHECK(seen >= 1);
    memset(&r, 0, sizeof r); strcpy(r.ifr_name, eth);
    CHECK(ioctl(s, SIOCGIFADDR, &r) == 0 && ((struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr == mine.s_addr);
    CHECK(ioctl(s, SIOCGIFFLAGS, &r) == 0 && (r.ifr_flags & IFF_UP)); CHECK(ioctl(s, SIOCGIFNETMASK, &r) == 0);
    CHECK(ioctl(s, SIOCGIFMTU, &r) == 0 && r.ifr_mtu >= 1280); CHECK(ioctl(s, SIOCGIFHWADDR, &r) == 0 && r.ifr_hwaddr.sa_family == 1);
    strcpy(r.ifr_name, "nosuch0"); CHECK(ioctl(s, SIOCGIFFLAGS, &r) == -1 && errno == ENODEV);
    char p[128], b[64] = ""; snprintf(p, sizeof p, "/sys/class/net/%s/address", eth); int f = open(p, O_RDONLY); CHECK(f >= 0 && read(f, b, 63) == 18 && b[2] == ':'); close(f);
    CHECK((f = open("/proc/net/route", O_RDONLY)) >= 0); close(f); CHECK((f = open("/proc/net/dev", O_RDONLY)) >= 0); close(f);
    close(s);
}
static void routes(void) {
    int s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE); CHECK(s >= 0);
    struct sockaddr_nl a = { .nl_family = AF_NETLINK }; CHECK(bind(s, SA(a)) == 0); socklen_t n = sizeof a; CHECK(getsockname(s, (void *)&a, &n) == 0 && n == sizeof a && a.nl_pid);
    struct { struct nlmsghdr h; struct rtmsg r; } q = { { sizeof q, RTM_GETROUTE, NLM_F_REQUEST | NLM_F_DUMP, 77, 0 }, { .rtm_family = AF_INET } };
    CHECK(send(s, &q, sizeof q, 0) == sizeof q);
    static char b[32768]; int done = 0, gw = 0;
    while (!done) {
        ssize_t r = recv(s, b, sizeof b, 0); if (r <= 0) { CHECK(!"no answer"); break; }
        int left = (int)r;
        for (struct nlmsghdr *h = (void *)b; NLMSG_OK(h, left); h = NLMSG_NEXT(h, left)) {
            CHECK(h->nlmsg_seq == 77 && h->nlmsg_pid == a.nl_pid);
            if (h->nlmsg_type == NLMSG_DONE) { done = 1; break; }
            if (h->nlmsg_type != RTM_NEWROUTE) { CHECK(!"another message"); done = 1; break; }
            struct rtmsg *m = NLMSG_DATA(h); int l = (int)RTM_PAYLOAD(h);
            if (!m->rtm_dst_len) for (struct rtattr *t = RTM_RTA(m); RTA_OK(t, l); t = RTA_NEXT(t, l)) if (t->rta_type == RTA_GATEWAY) gw++;
        }
    }
    CHECK(gw >= 1);
    q.h.nlmsg_type = 4000; q.h.nlmsg_flags = NLM_F_REQUEST; CHECK(send(s, &q, sizeof q, 0) == sizeof q); CHECK(recv(s, b, sizeof b, 0) >= 36 && ((struct nlmsghdr *)b)->nlmsg_type == NLMSG_ERROR);
    CHECK(recv(s, b, sizeof b, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    close(s);
    s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT); struct sockaddr_nl u = { .nl_family = AF_NETLINK, .nl_groups = 2 };
    CHECK(s >= 0 && bind(s, SA(u)) == 0); struct pollfd p = { s, POLLIN, 0 }; CHECK(poll(&p, 1, 20) == 0); close(s);
    s = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE); struct sockaddr_nl w = { .nl_family = AF_NETLINK, .nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR }; CHECK(bind(s, SA(w)) == 0); close(s);
}
static int heard(int s, const char *what) { char b[64]; struct pollfd p = { s, POLLIN, 0 }; if (poll(&p, 1, 500) != 1) return 0; ssize_t r = recv(s, b, sizeof b, 0); return r == (ssize_t)strlen(what) && !memcmp(b, what, (size_t)r); }
static void multicast(void) {
    int s[3], one = 1; struct sockaddr_in any = at("0.0.0.0", 45353), grp = at("224.0.0.251", 45353), g2 = at("239.255.255.250", 45353);
    struct ip_mreq m = { grp.sin_addr, mine }; struct ip_mreqn mn = { grp.sin_addr, { 0 }, (int)if_nametoindex(eth) };
    for (int i = 0; i < 3; i++) { s[i] = socket(AF_INET, SOCK_DGRAM, 0); setsockopt(s[i], SOL_SOCKET, SO_REUSEADDR, &one, 4); CHECK(bind(s[i], i == 2 ? (struct sockaddr *)&grp : (struct sockaddr *)&any, sizeof any) == 0); }
    CHECK(setsockopt(s[0], IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == 0); CHECK(setsockopt(s[0], IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == -1 && errno == EADDRINUSE);
    CHECK(setsockopt(s[1], IPPROTO_IP, IP_ADD_MEMBERSHIP, &mn, sizeof mn) == 0); CHECK(setsockopt(s[2], IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == 0);
    struct ip_mreq bad = { mine, mine }; CHECK(setsockopt(s[0], IPPROTO_IP, IP_ADD_MEMBERSHIP, &bad, sizeof bad) == -1 && errno == EINVAL);
    int t = socket(AF_INET, SOCK_DGRAM, 0); CHECK(setsockopt(t, IPPROTO_IP, IP_MULTICAST_IF, &mine, sizeof mine) == 0); CHECK(setsockopt(t, IPPROTO_IP, IP_MULTICAST_IF, &mn, sizeof mn) == 0);
    unsigned char ttl = 4, got = 0; socklen_t n = 1; CHECK(setsockopt(t, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, 1) == 0 && getsockopt(t, IPPROTO_IP, IP_MULTICAST_TTL, &got, &n) == 0 && got == 4 && n == 1);
    int loop = 0; n = 4; CHECK(getsockopt(t, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, &n) == 0 && loop == 1);
    CHECK(sendto(t, "hello", 5, 0, SA(grp)) == 5); CHECK(heard(s[0], "hello")); CHECK(heard(s[1], "hello")); CHECK(heard(s[2], "hello"));
    CHECK(sendto(t, "other", 5, 0, SA(g2)) == 5); CHECK(!heard(s[0], "other"));                  /* nobody joined that one */
    loop = 0; CHECK(setsockopt(t, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, 4) == 0); CHECK(sendto(t, "quiet", 5, 0, SA(grp)) == 5); CHECK(!heard(s[0], "quiet"));
    CHECK(setsockopt(s[0], IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof m) == 0); CHECK(setsockopt(s[0], IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof m) == -1 && errno == EADDRNOTAVAIL);
    for (int i = 0; i < 3; i++) close(s[i]); close(t);
}
int main(void) {
    addresses(); names(); ioctls(); routes(); multicast();
    printf("[netif] %s\n", fails ? "FAILED" : "good"); return fails != 0;
}
