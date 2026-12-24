/* CareOS kernel/linux/lx_crash.c -- what is left of a program that crashed.
 *
 * A line of facts goes to ~/.careos-crashes.txt of the person at the desktop:
 * which program, the signal, where (file+offset, to be looked up later), the
 * code addresses on its stack, and the last it printed. Noted when the fault
 * happens (a crash handler of the program may run after it and hide the place),
 * written by the linux-downloads task once the program has died of it. The
 * desktop puts the same into CareOS's Documents and says so (wl_downloads.c).
 * It stays on this machine. */
#include "lx.h"
#include "lx_vfs.h"
#include "lx_dl.h"

#define NOTES 6
#define NOTE  2600u
#define TAIL  2048u
#define FILE_MAX_BYTES (128u * 1024u)
#define NAME ".careos-crashes.txt"
static struct { volatile u8 state; u32 pid, at, n; u64 ms; char who[32]; char t[NOTE]; } s_note[NOTES];      /* 0 free, 1 noted, 2 it died: to be written */
#define TAILS 6
static struct { char who[32], t[TAIL]; u32 n, at; } s_tail[TAILS];       /* what programs printed last, each its own: one's messages are not another's business */
static u32 s_serial;

static void base_of(char *to, const char *exe) {
    const char *b = exe; for (const char *c = exe; *c; c++) if (*c == '/' && c[1]) b = c + 1;
    kstrncpy(to, b, 31); to[31] = 0;
}
/* By the program that runs now. */
void lx_crash_output(const char *t, u32 n) {
    static u32 at;
    lx_thread_t *me = lx_thread_current(); if (!me) return;
    char who[32]; base_of(who, me->proc->exe);
    u32 k = TAILS, old = 0;
    for (u32 i = 0; i < TAILS; i++) { if (!kstrcmp(s_tail[i].who, who)) k = i; if (s_tail[i].at < s_tail[old].at) old = i; }
    if (k == TAILS) { k = old; s_tail[k].n = 0; kstrcpy(s_tail[k].who, who); }
    s_tail[k].at = ++at;
    for (u32 i = 0; i < n; i++) s_tail[k].t[s_tail[k].n++ % TAIL] = t[i];
}

static void where(char *l, u32 cap, u64 va) {
    if (lx_vm_current()) va = lx_addr(lx_vm_current(), va);
    const lx_region_t *g = lx_vm_region(lx_vm_current(), va);
    const lx_node_t *n = g ? (const lx_node_t *)g->file : 0;
    const char *nm = n && n->name ? n->name : "?", *b = nm; char f[64];
    for (const char *c = nm; *c; c++) if (*c == '/') b = c + 1;
    kstrncpy(f, b, sizeof f - 1); f[sizeof f - 1] = 0;
    if (cap < 100) { *l = 0; return; }
    ksprintf(l, "%s+%lx", f, n ? g->foff + (va - g->start) : va);
}
static void named(u32 i, const char *exe) {
    base_of(s_note[i].who, exe);
}
/* Ended because memory ran out: no fault of its own, but gone all the same. Interrupts off. */
void lx_crash_oom(const lx_proc_t *v, u32 mb) {
    for (u32 i = 0; i < NOTES; i++) {
        if (s_note[i].state) continue;
        s_note[i].pid = v->pid; s_note[i].at = ++s_serial; s_note[i].ms = timer_ms(); named(i, v->exe);
        u32 l = (u32)kstrlen(v->exe);
        s_note[i].n = (u32)ksprintf(s_note[i].t, "program %s, pid %u\nended by CareOS: memory ran out (it had %u MB; %u MB of the machine's were free)\n", v->exe + (l > 120 ? l - 120 : 0), v->pid, mb, pmm_free_count() / 256);
        __asm__ volatile ("" ::: "memory");
        s_note[i].state = 2; return;
    }
}
/* Something that mostly ends a program: a fault, or abort(). */
void lx_crash_note(registers_t *r, int sig, u64 addr) {
    lx_thread_t *t = lx_thread_current(); lx_vm_t *vm = lx_vm_current();
    if (!t || !vm) return;
    u32 best = NOTES;
    for (u32 i = 0; i < NOTES; i++) if (s_note[i].state == 1 && s_note[i].pid == t->proc->pid) best = i;      /* the last one is the one it dies of */
    if (best < NOTES && sig == 6) return;                  /* abort() after a fault: the fault is the news */
    for (u32 i = 0; i < NOTES && best == NOTES; i++) if (!s_note[i].state) best = i;
    for (u32 i = 0; i < NOTES; i++) if (best == NOTES || (s_note[i].state == 1 && s_note[best].state == 1 && s_note[best].pid != t->proc->pid && s_note[i].at < s_note[best].at)) if (s_note[i].state == 1) best = i;
    if (best == NOTES) return;                             /* all are waiting to be written */
    char *p = s_note[best].t, *end = p + NOTE - 120, w[100];
    s_note[best].state = 0; s_note[best].pid = t->proc->pid; s_note[best].at = ++s_serial; s_note[best].ms = timer_ms();
    where(w, sizeof w, r->rip);
    const char *exe = t->proc->exe; u32 l = (u32)kstrlen(exe); if (l > 120) exe += l - 120;
    named(best, exe);
    p += ksprintf(p, "program %s, thread %s, pid %u\nsignal %d at %s, address %lx, call %u\n", exe, t->comm[0] ? t->comm : "main", t->proc->pid, sig, w, addr, (u32)t->sys_nr);
    p += ksprintf(p, "stack:");
    u32 k = 0;
    for (u64 sp = r->rsp & ~7ULL; k < 32 && p < end && sp < r->rsp + 16384; sp += 8) {
        u64 v; if (copy_from_user(&v, (const void *)(uintptr_t)sp, 8)) break;
        const lx_region_t *g = lx_vm_region(vm, v);
        if (!g || !g->file || !(g->prot & LX_PROT_X)) continue;
        where(w, sizeof w, v); p += ksprintf(p, " %s", w); k++;
    }
    p += ksprintf(p, "\n");
    s_note[best].n = (u32)(p - s_note[best].t);
    __asm__ volatile ("" ::: "memory");
    s_note[best].state = 1;
}
/* The process ends by sig. */
void lx_crash_died(u32 pid, int sig) {
    bool core = sig == 3 || sig == 4 || sig == 5 || sig == 6 || sig == 7 || sig == 8 || sig == 11 || sig == 31;
    for (u32 i = 0; i < NOTES; i++) if (s_note[i].state == 1 && s_note[i].pid == pid) s_note[i].state = core ? 2 : 0;
}

/* A crash handler of the program's own may leave with a number instead of the signal: a fault shortly before says so.
 * (Programs also take faults on purpose and go on; those end much later, or well.) */
void lx_crash_left(u32 pid, u32 code) {
    for (u32 i = 0; i < NOTES; i++)
        if (s_note[i].state == 1 && s_note[i].pid == pid) s_note[i].state = code && timer_ms() - s_note[i].ms < 20000 ? 2 : 0;
}

static void append(const char *home, u32 uid, u32 gid, const char *b, u32 n) {
    cred_t c; kmemset(&c, 0, sizeof c); c.valid = true; c.uid = c.euid = uid; c.gid = c.egid = gid;
    static char canon[LX_PATH_MAX], last[LX_NAME_MAX + 1];
    lx_node_t *dir = 0, *f = 0;
    if (lx_walk(&c, "/", home, LX_WALK_NOFOLLOW, &dir, canon, last)) return;
    if (dir->type == LX_NT_DIR && dir->uid == uid && dir->ops->lookup && dir->ops->create) {
        u32 l = (u32)kstrlen(NAME);
        if (dir->ops->lookup(dir, NAME, l, &f) && dir->ops->create(dir, NAME, 0600, &c, &f)) f = 0;
        if (f && f->type == LX_NT_REG && f->ops->write) {
            if (f->size + n > FILE_MAX_BYTES && f->ops->truncate) f->ops->truncate(f, 0);
            f->ops->write(f, f->size, b, n);
            if (f->ops->sync) f->ops->sync(f);
        }
        if (f) lx_node_put(f);
    }
    lx_node_put(dir);
}
/* The desktop's copy (lx_dl.h). */
static char s_news[NOTE + TAIL + 256], s_who[32]; static u32 s_newsn; static volatile bool s_new;
bool lx_crash_news(const char **who, const char **text, u32 *n) { *who = s_who; *text = s_news; *n = s_newsn; return s_new; }
void lx_crash_told(void) { s_new = false; }
/* From a task that may wait. */
void lx_crash_write(const char *home, u32 uid, u32 gid) {
    static char b[NOTE + TAIL + 256];
    for (u32 i = 0; i < NOTES; i++) {
        if (s_note[i].state != 2) continue;
        char *p = b;
        p += ksprintf(p, "== CareOS " __DATE__ ", time %lu\n", lx_realtime_ms() / 1000);
        kmemcpy(p, s_note[i].t, s_note[i].n); p += s_note[i].n;
        p += ksprintf(p, "last printed:\n");
        for (u32 q = 0; q < TAILS; q++) {
            if (!s_tail[q].n || kstrcmp(s_tail[q].who, s_note[i].who)) continue;
            u32 n = s_tail[q].n, have = n < TAIL ? n : TAIL;
            for (u32 k = 0; k < have; k++) *p++ = s_tail[q].t[(n - have + k) % TAIL];
        }
        *p++ = '\n';
        for (u32 w = 0; s_new && w < 25; w++) task_sleep_until(timer_ms() + 20);
        if (!s_new) {
            s_newsn = (u32)(p - b); kmemcpy(s_news, b, s_newsn); kstrcpy(s_who, s_note[i].who);
            __asm__ volatile ("" ::: "memory");
            s_new = true;
        }
        s_note[i].state = 0;
        append(home, uid, gid, b, (u32)(p - b));
    }
}
