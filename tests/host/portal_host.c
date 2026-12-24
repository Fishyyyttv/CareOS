/* The file portal on a real message bus, for real programs to ask: qa/linux/portalhost.sh.
 * portal_host SOCKET: answers every question with two files, "cancel" in the title with no. */
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "../../kernel/linux/portal.h"
static int s_fd; static u32 s_id; static bool s_no, s_never;
static i64 o_send(const u8 *b, u32 n) { ssize_t r = send(s_fd, b, n > 7 ? 7 : n, MSG_NOSIGNAL); return r < 0 ? -1 : r; }
static void o_ask(const po_ask_t *a) {
    printf("ask save=%d many=%d folder=%d title=%s accept=%s name=%s kind=%s at=%s pats=", a->save, a->many, a->folder, a->title, a->accept, a->name, a->kind, a->at);
    for (const char *p = a->pats; *p; p++) putchar(*p == '\n' ? '|' : *p);
    putchar('\n'); fflush(stdout);
    s_id = a->id; s_no = !strcmp(a->title, "cancel"); s_never = !strcmp(a->title, "never");
}
static void o_gone(u32 id) { printf("withdrawn %s\n", id == s_id ? "that" : "another"); fflush(stdout); s_id = 0; }
static const po_ops_t OPS = { o_send, o_ask, o_gone };
int main(int argc, char **argv) {
    struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", argc > 1 ? argv[1] : "bus");
    s_fd = socket(AF_UNIX, SOCK_STREAM, 0); if (connect(s_fd, (void *)&a, sizeof a)) { perror(a.sun_path); return 1; }
    po_start(&OPS, getuid()); bool up = false;
    for (;;) {
        struct pollfd p = { .fd = s_fd, .events = POLLIN }; poll(&p, 1, 50);
        if (p.revents) { u8 b[37]; ssize_t r = recv(s_fd, b, sizeof b, 0); if (r <= 0) { printf("bus gone\n"); return 0; } po_input(b, (u32)r); }
        if (po_dead()) { printf("dead\n"); return 2; }
        if (po_ready() && !up) { up = true; printf("ready\n"); fflush(stdout); }
        if (s_id && !s_never) { u32 id = s_id; s_id = 0; po_answer(id, s_no ? 0 : "/careos/home/u/Pictures/a b\xc3\xa9.png\n/careos/x#1.txt"); }
    }
}
