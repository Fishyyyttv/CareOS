/* CareOS kernel/linux/lx_kio.h -- the kernel's own ends of Linux objects: a
 * listening socket in the guest's file system, its connections, memory files
 * and pipes. For gui/wl/wl_careos.c; nothing here waits. */
#ifndef CAREOS_LX_KIO_H
#define CAREOS_LX_KIO_H
#include "lx.h"
struct lx_sock;

struct lx_sock *lxk_listen(const char *path, u32 uid, u32 gid);        /* NULL: could not */
struct lx_sock *lxk_connect(const char *path, u32 uid, u32 gid);       /* to a guest's socket, as that person; NULL: nobody listens */
void lxk_unlisten(struct lx_sock *s, const char *path);
struct lx_sock *lxk_accept(struct lx_sock *s, u32 *session);           /* NULL: nobody; session of who connected (0: none) */
void lxk_wait(struct lx_sock *const *s, u32 n, u32 until);            /* sleep until one of them (NULLs are skipped) has something, or timer_ms() is until */
i64  lxk_send(struct lx_sock *s, const u8 *b, u32 n, const lx_fd_t *fds, u32 nfds);   /* bytes; 0: full; < 0: gone. fds are copied */
i64  lxk_recv(struct lx_sock *s, u8 *b, u32 n, lx_fd_t **fds, u32 *nfds);             /* bytes; 0: nothing now; < 0: gone. *fds: release with lx_fds_release */
void lxk_close(struct lx_sock *s);

i64  lxk_size(const lx_fd_t *f);                                       /* < 0: not a regular file */
bool lxk_read(const lx_fd_t *f, u64 off, void *to, u32 n);             /* all of it, or false */
bool lxk_text(lx_fd_t *f, const char *s, u32 n);                       /* a new read-only file holding s */
bool lxk_pipe(lx_fd_t *r, lx_fd_t *w);
i64  lxk_pipe_read(lx_fd_t *r, u8 *b, u32 n);                          /* 0: over; -LX_EAGAIN */
i64  lxk_pipe_write(lx_fd_t *w, const u8 *b, u32 n);                   /* -LX_EAGAIN, -LX_EPIPE */
/* The guest's files, as the user who is logged in. */
i64  lxk_file(const char *path, void *buf, u32 cap);                   /* a whole file: its length, or < 0 (also if it does not fit) */
bool lxk_dir(const char *path, u64 *at, char name[256]);               /* the next name (at: 0 to begin); false: no more */
#endif
