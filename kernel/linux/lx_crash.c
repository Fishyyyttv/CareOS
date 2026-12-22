/* CareOS kernel/linux/lx_crash.c -- what is left of a program that crashed.
 *
 * A line of facts goes to ~/.careos-crashes.txt of the person at the desktop:
 * which program, the signal, where (file+offset, to be looked up later), the
 * code addresses on its stack, and the last it printed. Noted when the fault
 * happens (a crash handler of the program may run after it and hide the place),
 * written by the linux-downloads task once the program has died of it. It stays
 * on this machine. */
#include "lx.h"
#include "lx_vfs.h"

#define NOTES 6
#define NOTE  2600u
#define TAIL  2048u
#define FILE_MAX_BYTES (128u * 1024u)
#define NAME ".careos-crashes.txt"
static struct { volatile u8 state; u32 pid, at, n; char t[NOTE]; } s_note[NOTES];      /* 0 free, 1 noted, 2 it died: to be written */
static char s_tail[TAIL]; static u32 s_tailn;                                          /* what programs printed last, all of them */
static u32 s_serial;

void lx_crash_output(const char *t, u32 n) { for (u32 i = 0; i < n; i++) s_tail[s_tailn++ % TAIL] = t[i]; }

static void where(char *l, u32 cap, u64 va) {
    const lx_region_t *g = lx_vm_region(lx_vm_current(), va);
    const lx_node_t *n = g ? (const lx_node_t *)g->file : 0;
    const char *nm = n && n->name ? n->name : "?", *b = nm; char f[64];
    for (const char *c = nm; *c; c++) if (*c == '/') b = c + 1;
    kstrncpy(f, b, sizeof f - 1); f[sizeof f - 1] = 0;
    if (cap < 100) { *l = 0; return; }
    ksprintf(l, "%s+%lx", f, n ? g->foff + (va - g->start) : va);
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
    s_note[best].state = 0; s_note[best].pid = t->proc->pid; s_note[best].at = ++s_serial;
    where(w, sizeof w, r->rip);
    const char *exe = t->proc->exe; u32 l = (u32)kstrlen(exe); if (l > 120) exe += l - 120;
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
/* From a task that may wait. */
void lx_crash_write(const char *home, u32 uid, u32 gid) {
    static char b[NOTE + TAIL + 256];
    for (u32 i = 0; i < NOTES; i++) {
        if (s_note[i].state != 2) continue;
        char *p = b;
        p += ksprintf(p, "== CareOS " __DATE__ ", time %lu\n", lx_realtime_ms() / 1000);
        kmemcpy(p, s_note[i].t, s_note[i].n); p += s_note[i].n;
        p += ksprintf(p, "last printed:\n");
        u32 have = s_tailn < TAIL ? s_tailn : TAIL;
        for (u32 k = 0; k < have; k++) *p++ = s_tail[(s_tailn - have + k) % TAIL];
        *p++ = '\n';
        s_note[i].state = 0;
        append(home, uid, gid, b, (u32)(p - b));
    }
}
