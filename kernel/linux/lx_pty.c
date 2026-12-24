/* CareOS kernel/linux/lx_pty.c -- pseudo-terminals: /dev/ptmx, /dev/pts/<n>, /dev/tty.
 *
 * What a program that shows a terminal (VS Code) writes at one end is typed at
 * the other, where a shell and its programs are; what they write comes out at
 * the first. In between is what a terminal does: a line at a time with
 * corrections, showing what is typed, Ctrl+C for the group in front.
 * Not done: stopping (Ctrl+Z, Ctrl+S) and holding back groups that are not in
 * front (SIGTTIN, SIGTTOU).
 *
 * Interrupts off is the lock. */
#include "lx.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

#define PTYS 128u
#define OUT  (64u * 1024u)
#define IN   8192u                                        /* typed and not read yet */
#define LINE 4096u
#define O_NONBLOCK 0x800u
#define O_NOCTTY   0x100u

enum { I_INLCR = 0x40, I_IGNCR = 0x80, I_ICRNL = 0x100, I_IXON = 0x400, I_IUTF8 = 0x4000, O_OPOST = 1, O_ONLCR = 4, O_OCRNL = 8,
       L_ISIG = 1, L_ICANON = 2, L_ECHO = 8, L_ECHOE = 0x10, L_ECHOK = 0x20, L_ECHONL = 0x40, L_NOFLSH = 0x80, L_ECHOCTL = 0x200, L_IEXTEN = 0x8000 };
enum { V_INTR, V_QUIT, V_ERASE, V_KILL, V_EOF, V_TIME, V_MIN, V_SWTC, V_START, V_STOP, V_SUSP, V_EOL, V_REPRINT, V_DISCARD, V_WERASE, V_LNEXT, V_EOL2 };
typedef struct { u32 iflag, oflag, cflag, lflag; u8 line, cc[19]; u32 ispeed, ospeed; } termios_t;       /* termios2; the first 36 bytes: termios */
_Static_assert(sizeof(termios_t) == 44, "termios2");

struct lx_pty {
    u32 n, uid, masters, slaves, pins;                    /* pins: calls under way */
    bool opened, locked, packet;                          /* opened: somebody had the slave */
    termios_t t; u16 ws[4];
    u32 front, sid;                                       /* the group in front; the session whose terminal it is */
    lx_waitq_t m, s;                                      /* who waits at either end */
    u8 *out; u32 oat, olen;
    u16 in[IN]; u32 iat, ilen, lines;                     /* bytes; END: a line is over; ONLY: it is no byte itself */
    u8 line[LINE]; u32 nline;                             /* being typed (ICANON) */
};
#define END  0x100u
#define ONLY 0x200u
static lx_pty_t *s_pty[PTYS];

/* ── what a terminal does ─────────────────────────────────────────────────── */
static bool put(lx_pty_t *p, u8 c) { if (p->olen >= OUT) return false; p->out[(p->oat + p->olen++) % OUT] = c; return true; }
/* One byte of output, as the terminal is to get it. */
static bool show(lx_pty_t *p, u8 c) {
    if ((p->t.oflag & O_OPOST) && c == '\n' && (p->t.oflag & O_ONLCR)) { if (p->olen + 2 > OUT) return false; return put(p, '\r') && put(p, '\n'); }
    if ((p->t.oflag & O_OPOST) && c == '\r' && (p->t.oflag & O_OCRNL)) c = '\n';
    return put(p, c);
}
static bool caret(const lx_pty_t *p, u8 c) { return (p->t.lflag & L_ECHOCTL) && ((c < 32 && c != '\t' && c != '\n') || c == 127); }
static void echo(lx_pty_t *p, u8 c) { if (caret(p, c)) { put(p, '^'); put(p, c ^ 0x40); } else show(p, c); }
static void queue(lx_pty_t *p, u16 v) { if (p->ilen < IN) { p->in[(p->iat + p->ilen++) % IN] = v; if (v & END) p->lines++; } }
static void line_over(lx_pty_t *p, u16 last) { for (u32 i = 0; i < p->nline; i++) queue(p, p->line[i]); p->nline = 0; if (last) queue(p, last); }
static void rub(lx_pty_t *p) {                            /* the last thing typed goes */
    if (!p->nline) return;
    u8 c = p->line[--p->nline];
    if (p->t.iflag & I_IUTF8) while (p->nline && (c & 0xC0) == 0x80) c = p->line[--p->nline];
    if (!(p->t.lflag & L_ECHO)) return;
    if (!(p->t.lflag & L_ECHOE)) { echo(p, p->t.cc[V_ERASE]); return; }
    for (u32 k = caret(p, c) ? 2 : 1; k; k--) { put(p, '\b'); put(p, ' '); put(p, '\b'); }
}
static void forget_input(lx_pty_t *p) { p->ilen = p->nline = p->lines = 0; }
static void type(lx_pty_t *p, u8 c) {
    const termios_t *t = &p->t; u32 l = t->lflag;
    if (c == '\r') { if (t->iflag & I_IGNCR) return; if (t->iflag & I_ICRNL) c = '\n'; }
    else if (c == '\n' && (t->iflag & I_INLCR)) c = '\r';
    if ((l & L_ISIG) && c && (c == t->cc[V_INTR] || c == t->cc[V_QUIT] || c == t->cc[V_SUSP])) {
        if (!(l & L_NOFLSH)) forget_input(p);
        if (l & L_ECHO) echo(p, c);
        lx_signal_group(p->front, c == t->cc[V_INTR] ? 2 : c == t->cc[V_QUIT] ? 3 : 20);
        return;
    }
    if ((t->iflag & I_IXON) && c && (c == t->cc[V_START] || c == t->cc[V_STOP])) return;
    if (l & L_ICANON) {
        if (c && c == t->cc[V_ERASE]) { rub(p); return; }
        if (c && c == t->cc[V_KILL]) { while (p->nline) rub(p); return; }
        if (c && (l & L_IEXTEN) && c == t->cc[V_WERASE]) { while (p->nline && p->line[p->nline - 1] == ' ') rub(p); while (p->nline && p->line[p->nline - 1] != ' ') rub(p); return; }
        if (c && c == t->cc[V_EOF]) { line_over(p, END | ONLY); return; }
        if (c == '\n') { if (l & (L_ECHO | L_ECHONL)) show(p, c); line_over(p, END | c); return; }
        if (l & L_ECHO) echo(p, c);
        if (p->nline < LINE - 1) p->line[p->nline++] = c;
        return;
    }
    if (l & L_ECHO) echo(p, c);
    queue(p, c);
}
static bool ready(const lx_pty_t *p) { return p->t.lflag & L_ICANON ? p->lines != 0 : p->ilen != 0; }

/* ── the two ends ─────────────────────────────────────────────────────────── */
static void over(lx_pty_t *p) {                           /* interrupts off */
    if (p->masters || p->slaves || p->pins) return;
    if (s_pty[p->n] == p) s_pty[p->n] = 0;
    kfree(p->out); kfree(p);
}
void lx_pty_hold(lx_pty_t *p, bool master) { u64 f = lx_irq_save(); if (master) p->masters++; else { p->slaves++; p->opened = true; } lx_irq_restore(f); }
void lx_pty_release(lx_pty_t *p, bool master) {
    u64 f = lx_irq_save();
    if (master && !--p->masters) {                        /* hung up */
        if (p->sid) lx_signal_group(p->sid, 1);
        if (p->front && p->front != p->sid) lx_signal_group(p->front, 1);
        lx_waitq_wake(&p->s);
    } else if (!master && !--p->slaves) lx_waitq_wake(&p->m);
    over(p);
    lx_irq_restore(f);
}
void lx_pty_pin(lx_pty_t *p, bool on) { u64 f = lx_irq_save(); if (on) p->pins++; else { p->pins--; over(p); } lx_irq_restore(f); }

i64 lx_pty_read(lx_pty_t *p, bool master, u32 flags, u64 ubuf, u64 n) {
    u8 tmp[1024]; u32 since = timer_ms(); i64 done = 0;
    if (!n) return 0;
    for (;;) {
        u32 k = 0; bool end = false;
        u64 f = lx_irq_save();
        if (master) {
            if (p->olen && p->packet && !done) tmp[k++] = 0;
            while (p->olen && k < sizeof tmp && (u64)done + k < n) { tmp[k++] = p->out[p->oat]; p->oat = (p->oat + 1) % OUT; p->olen--; }
            if (k) lx_waitq_wake_out(&p->s);
        } else {
            bool canon = p->t.lflag & L_ICANON;
            while (!end && p->ilen && (!canon || p->lines) && k < sizeof tmp && (u64)done + k < n) {
                u16 v = p->in[p->iat]; p->iat = (p->iat + 1) % IN; p->ilen--;
                if (v & END) { p->lines--; end = canon; }
                if (!(v & ONLY)) tmp[k++] = (u8)v; else if (!canon) tmp[k++] = p->t.cc[V_EOF];
            }
            if (k || end) lx_waitq_wake_out(&p->m);
        }
        if (k || end) {
            lx_irq_restore(f);
            if (k && copy_to_user((void *)(uintptr_t)(ubuf + (u64)done), tmp, k)) return done ? done : -LX_EFAULT;
            done += k;
            if (end || (u64)done >= n || k < sizeof tmp) return done;
            continue;
        }
        i64 rc = 1; u32 until = 0;
        if (done) rc = done;
        else if (master && p->opened && !p->slaves) rc = -LX_EIO;
        else if (!master && !p->masters) rc = 0;
        else if (!master && !(p->t.lflag & L_ICANON) && !p->t.cc[V_MIN]) {
            until = since + p->t.cc[V_TIME] * 100u; if (!until) until = 1;
            if (!p->t.cc[V_TIME] || (i32)(timer_ms() - until) >= 0) rc = 0;
        }
        if (rc == 1 && (flags & O_NONBLOCK)) rc = -LX_EAGAIN;
        if (rc == 1 && lx_signal_pending_interrupts()) rc = -LX_ERESTARTSYS;
        if (rc != 1) { lx_irq_restore(f); return rc; }
        lx_waitq_t *q = master ? &p->m : &p->s;
        lx_waitq_add(q); lx_block_slice(until); lx_waitq_del(q);
        lx_irq_restore(f);
    }
}
i64 lx_pty_write(lx_pty_t *p, bool master, u32 flags, u64 ubuf, u64 n) {
    u8 tmp[1024]; i64 done = 0;
    while ((u64)done < n) {
        u32 k = n - (u64)done > sizeof tmp ? (u32)sizeof tmp : (u32)(n - (u64)done), i = 0;
        if (copy_from_user(tmp, (const void *)(uintptr_t)(ubuf + (u64)done), k)) return done ? done : -LX_EFAULT;
        while (i < k) {
            u64 f = lx_irq_save(); u32 was = i, had = p->olen;
            if (!master && !p->masters) { lx_irq_restore(f); return done + i ? done + i : -LX_EIO; }
            if (master) while (i < k && p->ilen + p->nline + 2 < IN) type(p, tmp[i++]);
            else while (i < k && show(p, tmp[i])) i++;
            if (master && i > was) lx_waitq_wake_in(&p->s);
            if (p->olen > had) lx_waitq_wake_in(&p->m);
            if (i > was) { lx_irq_restore(f); continue; }
            i64 rc = done + i;
            if (flags & O_NONBLOCK) { lx_irq_restore(f); return rc ? rc : -LX_EAGAIN; }
            if (lx_signal_pending_interrupts()) { lx_irq_restore(f); return rc ? rc : -LX_ERESTARTSYS; }
            lx_waitq_t *q = master ? &p->m : &p->s;
            lx_waitq_add(q); lx_block_slice(0); lx_waitq_del(q);
            lx_irq_restore(f);
        }
        done += k;
    }
    return done;
}
u32 lx_pty_poll(lx_pty_t *p, bool master, bool sub) {
    u32 ev = 0;
    if (master) {
        if (p->olen) ev |= LX_POLLIN;
        if (p->opened && !p->slaves) ev |= LX_POLLHUP;
        if (p->ilen + p->nline + 2 < IN) ev |= LX_POLLOUT;
    } else {
        if (ready(p)) ev |= LX_POLLIN;
        if (!p->masters) ev |= LX_POLLIN | LX_POLLHUP;
        if (OUT - p->olen >= 4096) ev |= LX_POLLOUT;
    }
    if (sub) lx_waitq_add(master ? &p->m : &p->s);
    return ev;
}
lx_waitq_t *lx_pty_waitq(lx_pty_t *p, bool master) { return master ? &p->m : &p->s; }

/* ── opening ──────────────────────────────────────────────────────────────── */
bool lx_pty_there(u32 n, u32 *uid) {
    u64 f = lx_irq_save(); bool yes = n < PTYS && s_pty[n] && s_pty[n]->masters; if (yes) *uid = s_pty[n]->uid; lx_irq_restore(f);
    return yes;
}
u32 lx_pty_number(const lx_pty_t *p) { return p->n; }
/* The terminal of this program's session, or NULL. Interrupts off. */
static lx_pty_t *mine(void) {
    u32 sid = lx_proc_current()->sid;
    for (u32 i = 0; i < PTYS; i++) if (s_pty[i] && s_pty[i]->sid == sid && s_pty[i]->masters) return s_pty[i];
    return 0;
}
static bool take_over(lx_pty_t *p) {                      /* interrupts off: the caller's session gets it, if it may */
    lx_proc_t *me = lx_proc_current();
    if (me->sid != me->pid || p->sid || mine()) return false;
    p->sid = me->sid; p->front = me->pgid;
    return true;
}
static i64 new_one(u32 flags) {
    lx_pty_t *p = (lx_pty_t *)kmalloc(sizeof *p); u8 *out = (u8 *)kmalloc(OUT);
    if (!p || !out) { kfree(p); kfree(out); return -LX_ENOMEM; }
    kmemset(p, 0, sizeof *p);
    static const u8 cc[19] = { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22, 0 };
    p->out = out; p->locked = true; p->uid = user_current_uid();
    p->t = (termios_t){ .iflag = I_ICRNL | I_IXON, .oflag = O_OPOST | O_ONLCR, .cflag = 0xBF, .lflag = 0x8A3B, .ispeed = 38400, .ospeed = 38400 };
    kmemcpy(p->t.cc, cc, sizeof cc);
    lx_waitq_init(&p->m); lx_waitq_init(&p->s);
    u64 f = lx_irq_save(); u32 i = 0;
    while (i < PTYS && s_pty[i]) i++;
    if (i < PTYS) { p->n = i; p->pins = 1; s_pty[i] = p; }
    lx_irq_restore(f);
    if (i == PTYS) { kfree(p); kfree(out); return -LX_ENOSPC; }
    i64 r = lx_fd_install(LX_FD_PTM, p, flags);
    lx_pty_pin(p, false);
    return r;
}
/* A device file is opened: an fd or -errno; 1: it is none of these. */
i64 lx_pty_open(u32 rdev, u32 flags) {
    if (rdev == 0x502) return new_one(flags);
    if (rdev != 0x500 && (rdev < 0x8800 || rdev >= 0x8800 + PTYS)) return 1;
    u64 f = lx_irq_save();
    lx_pty_t *p = rdev == 0x500 ? mine() : s_pty[rdev - 0x8800];
    if (!p || (rdev != 0x500 && (!p->masters || p->locked))) { lx_irq_restore(f); return rdev == 0x500 ? 1 : -LX_EIO; }
    p->pins++;
    if (rdev != 0x500 && !(flags & O_NOCTTY)) take_over(p);
    lx_irq_restore(f);
    i64 r = lx_fd_install(LX_FD_PTS, p, flags);
    lx_pty_pin(p, false);
    return r;
}

/* The process that led session sid has ended: its terminal is free, and who was in front is told. */
void lx_pty_session_over(u32 sid) {
    u64 f = lx_irq_save();
    for (u32 i = 0; i < PTYS; i++) if (s_pty[i] && s_pty[i]->sid == sid) { if (s_pty[i]->front != sid) lx_signal_group(s_pty[i]->front, 1); s_pty[i]->sid = s_pty[i]->front = 0; }
    lx_irq_restore(f);
}

/* ── ioctl ────────────────────────────────────────────────────────────────── */
static i64 give(u64 arg, const void *v, u32 n) { return copy_to_user((void *)(uintptr_t)arg, v, n) ? -LX_EFAULT : 0; }
static i64 set_modes(lx_pty_t *p, u64 arg, u32 size, bool flush) {
    termios_t t;
    if (copy_from_user(&t, (const void *)(uintptr_t)arg, size)) return -LX_EFAULT;
    u64 f = lx_irq_save();
    if (size < sizeof t) { t.ispeed = p->t.ispeed; t.ospeed = p->t.ospeed; }
    if (flush) forget_input(p);
    bool was = p->t.lflag & L_ICANON;
    p->t = t;
    if (was && !(t.lflag & L_ICANON)) line_over(p, 0);    /* what was typed so far can be read now */
    if (!was && (t.lflag & L_ICANON) && p->ilen) { u32 at = (p->iat + p->ilen - 1) % IN; if (!(p->in[at] & END)) { p->in[at] |= END; p->lines++; } }
    lx_waitq_wake_in(&p->s);
    lx_irq_restore(f);
    return 0;
}
i64 lx_pty_ioctl(lx_pty_t *p, bool master, u32 req, u64 arg) {
    u32 v = 0; i64 rc = 0;
    switch (req) {
    case 0x5401: return give(arg, &p->t, 36);             /* TCGETS */
    case 0x802C542A: return give(arg, &p->t, 44);
    case 0x5402: case 0x5403: case 0x5404: return set_modes(p, arg, 36, req == 0x5404);
    case 0x402C542B: case 0x402C542C: case 0x402C542D: return set_modes(p, arg, 44, req == 0x402C542D);
    case 0x5409: case 0x540A: case 0x5425: return 0;      /* TCSBRK, TCXONC */
    case 0x540B: {                                        /* TCFLSH */
        u64 f = lx_irq_save();
        if (arg == 0 || arg == 2) { if (master) p->olen = 0; else forget_input(p); }
        if (arg == 1 || arg == 2) { if (master) forget_input(p); else p->olen = 0; }
        lx_waitq_wake_out(&p->m); lx_waitq_wake_out(&p->s);
        lx_irq_restore(f);
        return arg > 2 ? -LX_EINVAL : 0;
    }
    case 0x541B: v = master ? p->olen : ready(p) ? p->ilen : 0; return give(arg, &v, 4);     /* FIONREAD */
    case 0x5411: v = master ? p->ilen : p->olen; return give(arg, &v, 4);                    /* TIOCOUTQ */
    case 0x5413: return give(arg, p->ws, sizeof p->ws);
    case 0x5414: {                                        /* TIOCSWINSZ */
        u16 ws[4];
        if (copy_from_user(ws, (const void *)(uintptr_t)arg, sizeof ws)) return -LX_EFAULT;
        u64 f = lx_irq_save();
        bool other = kmemcmp(ws, p->ws, sizeof ws) != 0;
        kmemcpy(p->ws, ws, sizeof ws);
        if (other && p->front) lx_signal_group(p->front, 28);
        lx_irq_restore(f);
        return 0;
    }
    case 0x80045430: return master ? give(arg, &p->n, 4) : -LX_ENOTTY;                       /* TIOCGPTN */
    case 0x40045431: if (!master) return -LX_ENOTTY; if (copy_from_user(&v, (const void *)(uintptr_t)arg, 4)) return -LX_EFAULT; p->locked = v != 0; return 0;
    case 0x80045439: v = p->locked; return give(arg, &v, 4);
    case 0x5441: return !master ? -LX_ENOTTY : p->locked ? -LX_EIO : lx_fd_install(LX_FD_PTS, p, (u32)arg);        /* TIOCGPTPEER */
    case 0x5420: if (copy_from_user(&v, (const void *)(uintptr_t)arg, 4)) return -LX_EFAULT; p->packet = v != 0; return 0;
    case 0x540E: {                                        /* TIOCSCTTY */
        u64 f = lx_irq_save();
        if (p->sid != lx_proc_current()->sid && !take_over(p)) rc = -LX_EPERM;
        lx_irq_restore(f);
        return rc;
    }
    case 0x5422: {                                        /* TIOCNOTTY */
        u64 f = lx_irq_save();
        if (p->sid != lx_proc_current()->sid) rc = -LX_ENOTTY; else if (p->sid == lx_proc_current()->pid) p->sid = p->front = 0;
        lx_irq_restore(f);
        return rc;
    }
    case 0x540F: if (!master && p->sid != lx_proc_current()->sid) return -LX_ENOTTY; return give(arg, &p->front, 4);        /* TIOCGPGRP */
    case 0x5410:                                          /* TIOCSPGRP */
        if (copy_from_user(&v, (const void *)(uintptr_t)arg, 4)) return -LX_EFAULT;
        if ((i32)v <= 0) return -LX_EINVAL;
        if (p->sid != lx_proc_current()->sid) return -LX_ENOTTY;
        if (!lx_group_there(v)) return -LX_ESRCH;
        p->front = v;
        return 0;
    case 0x5429: return !p->sid ? -LX_ENOTTY : give(arg, &p->sid, 4);                        /* TIOCGSID */
    case 0x5424: return give(arg, &v, 4);                 /* TIOCGETD: the usual one */
    }
    return -LX_ENOTTY;
}
