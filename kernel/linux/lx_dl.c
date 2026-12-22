/* CareOS kernel/linux/lx_dl.c -- see lx_dl.h. */
#include "lx_dl.h"
#include "lx.h"
#include "lx_vfs.h"

#define QUIET_S 2                                         /* not written to for so long */
#define SAID    2048                                      /* so many a start: then no more are looked at */

static lx_dl_t s_dl; static volatile u32 s_state;         /* 0 none, 1 the desktop's turn, 2 it is done */
static char s_as[FS_NAME_MAX]; static volatile bool s_lasts;
static struct { u64 ino; i64 mtime; } s_said[SAID]; static u32 s_nsaid;

const lx_dl_t *lx_dl_waiting(void) { return s_state == 1 ? &s_dl : 0; }
void lx_dl_done(const char *as, bool lasts) {
    if (s_state != 1) return;
    s_as[0] = 0; if (as) kstrncpy(s_as, as, sizeof s_as - 1);
    s_lasts = lasts;
    s_state = 2;
}

static bool ends(const char *s, const char *with) { u32 a = (u32)kstrlen(s), b = (u32)kstrlen(with); return a >= b && !kstrcmp(s + a - b, with); }
static bool half(const char *n) { return n[0] == '.' || ends(n, ".part") || ends(n, ".tmp") || ends(n, ".crdownload") || ends(n, ".download"); }
static bool said(const lx_node_t *n) { for (u32 i = 0; i < s_nsaid; i++) if (s_said[i].ino == n->ino && s_said[i].mtime == n->mtime) return true; return false; }
static void say(const lx_node_t *n) { u32 i = s_nsaid < SAID ? s_nsaid++ : SAID - 1; s_said[i].ino = n->ino; s_said[i].mtime = n->mtime; }

/* The desktop's turn; its answer is in s_as. */
static i64 s_up;                                          /* when CareOS started */
static void ask(u32 kind, u32 uid, const char *name, const u8 *data, u32 size, i64 mtime) {
    s_dl.old = mtime < s_up; s_dl.kind = kind; s_dl.uid = uid; s_dl.data = data; s_dl.size = size;
    kstrncpy(s_dl.name, name, sizeof s_dl.name - 1); s_dl.name[sizeof s_dl.name - 1] = 0;
    s_state = 1;
    while (s_state != 2) task_sleep_until(timer_ms() + 20);
    s_state = 0;
}
static void take(lx_node_t *dir, lx_node_t *n, const char *name, const char *user, const cred_t *c) {
    u32 size = (u32)n->size; i64 mtime = n->mtime;
    u8 *data = (u8 *)kmalloc(size);
    u32 got = 0;
    if (!data) return;                                    /* later */
    while (got < size) { i64 k = n->ops->read(n, got, data + got, size - got); if (k <= 0) break; got += (u32)k; }
    if (got == size && n->size == size && n->mtime == mtime) {
        say(n);
        ask(LX_DL_FILE, c->uid, name, data, size, mtime);
        /* Opened or changed meanwhile: it stays, CareOS has a copy. */
        if (s_as[0] && s_lasts && n->refs == 1 && n->mtime == mtime && n->size == size) {
            char to[FS_NAME_MAX + 100], tmp[] = ".careos-link";
            ksprintf(to, "/careos/home/%s/Downloads/%s", user, s_as);
            dir->ops->unlink(dir, tmp);
            if (!dir->ops->symlink(dir, tmp, to, c) && lx_home_swap(dir, tmp, name, n, mtime)) dir->ops->unlink(dir, tmp);     /* name is another file by now */
        }
    }
    kfree(data);
}
static void look(void) {
    static char path[LX_PATH_MAX], canon[LX_PATH_MAX], last[LX_NAME_MAX + 1], name[LX_NAME_MAX + 1];
    if (!user_session_active() || s_nsaid >= SAID) return;
    u32 uid = user_current_uid(); const user_t *u = user_get_by_uid(uid);
    if (!u) return;
    cred_t c; kmemset(&c, 0, sizeof c);
    c.valid = true; c.uid = c.euid = uid; c.gid = c.egid = u->gid;
    char user[40]; if (kstrlen(u->name) >= sizeof user) return;
    kstrcpy(user, u->name);
    char home[64]; lx_home_of(uid, home, sizeof home);
    ksprintf(path, "%s/Downloads", home);
    lx_node_t *dir = 0;
    if (lx_walk(&c, "/", path, LX_WALK_NOFOLLOW, &dir, canon, last)) return;
    if (dir->type == LX_NT_DIR && dir->dev == LX_DEV_HOME && dir->uid == uid) {
        u64 at = 0, ino; u8 type;
        while (dir->ops->readdir(dir, &at, name, &ino, &type) == 1) {
            lx_node_t *n = 0;
            if (type != LX_DT_REG || half(name) || dir->ops->lookup(dir, name, (u32)kstrlen(name), &n)) continue;
            i64 now = (i64)(lx_realtime_ms() / 1000);
            if (n->refs == 1 && n->uid == uid && n->nlink == 1 && n->size && !said(n) && (now - n->mtime >= QUIET_S || now < n->mtime)) {
                if (n->size > FS_FILE_MAX_BYTES) { say(n); ask(LX_DL_BIG, uid, name, 0, 0, n->mtime); }
                else take(dir, n, name, user, &c);
            }
            lx_node_put(n);
        }
    }
    lx_node_put(dir);
}
static void downloads(void) { s_up = (i64)(lx_realtime_ms() / 1000); for (;;) { task_sleep_until(timer_ms() + 1000); look(); } }
void lx_dl_start(void) { static bool s_up; if (!s_up) s_up = task_create("linux-downloads", downloads) >= 0; }
