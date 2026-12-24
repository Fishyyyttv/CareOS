/* CareOS kernel/linux/lx_side.c -- the big folders of a programming project.
 *
 * node_modules, .next, a Python environment: tens of thousands of files, with
 * links, long names and programs of a hundred megabytes, made by tools and made
 * again when they are lost. CareOS's own folders are not for that. When a
 * program makes such a folder in a person's CareOS folder, CareOS has an empty
 * folder by that name, and what programs put into it is on the Linux disk, in
 * /side/<volume>-<inode>-<number>. Programs see it where they made it.
 *
 * The CareOS folder's inode says which one is its: the number is in it too
 * (i_generation, 0 in a folder CareOS makes), so a copy of the folder, or
 * another one that got the same inode later, has nothing to do with it. Folders
 * CareOS keeps in memory (no disk of its own) have volume 0, until the restart.
 * What belongs to no folder any more is removed by a task of its own. */
#include "lx.h"
#include "lx_vfs.h"
#include "lx_side.h"
#include "../ext2.h"

typedef struct { u32 vol, ino, gen; } key_t;
static key_t *s_key; static u32 s_n, s_cap;               /* those there are; interrupts off */
static lx_node_t *s_root; static bool s_tending;

static void name_of(char *out, key_t k) { ksprintf(out, "%x-%u-%x", k.vol, k.ino, k.gen); }
static bool number(const char **p, u32 base, u32 *out) {
    u32 v = 0; const char *s = *p;
    for (;; s++) {
        u32 d = *s >= '0' && *s <= '9' ? (u32)(*s - '0') : base == 16 && *s >= 'a' && *s <= 'f' ? (u32)(*s - 'a' + 10) : 99;
        if (d == 99) break;
        v = v * base + d;
    }
    bool ok = s != *p; *p = s; *out = v;
    return ok;
}
static bool key_from(const char *s, key_t *k) {
    return number(&s, 16, &k->vol) && *s++ == '-' && number(&s, 10, &k->ino) && *s++ == '-' && number(&s, 16, &k->gen) && !*s;
}
static bool add(key_t k) {
    for (;;) {
        u32 cap = s_cap + 64; key_t *more = 0;
        if (s_n == s_cap && !(more = (key_t *)kmalloc(cap * sizeof *more))) return false;
        u64 f = lx_irq_save();
        if (more && s_n == s_cap && cap > s_cap) { if (s_n) kmemcpy(more, s_key, s_n * sizeof *more); key_t *old = s_key; s_key = more; s_cap = cap; more = old; }
        bool ok = s_n < s_cap;
        if (ok) s_key[s_n++] = k;
        lx_irq_restore(f);
        kfree(more);
        if (ok) return true;
    }
}
static void forget(key_t k) {
    u64 f = lx_irq_save();
    for (u32 i = 0; i < s_n; i++) if (s_key[i].vol == k.vol && s_key[i].ino == k.ino && s_key[i].gen == k.gen) { s_key[i] = s_key[--s_n]; break; }
    lx_irq_restore(f);
}
static u32 volume(u64 id) { return id >> 32 ? 0 : ext2_volume_id(); }
/* Could the CareOS folder with this node number have one? */
bool lx_side_maybe(u64 id) {
    if (!s_n) return false;
    u32 v = volume(id); bool yes = false;
    u64 f = lx_irq_save();
    for (u32 i = 0; i < s_n && !yes; i++) yes = s_key[i].vol == v && s_key[i].ino == (u32)id;
    lx_irq_restore(f);
    return yes;
}
static bool has(key_t k) {
    bool yes = false; u64 f = lx_irq_save();
    for (u32 i = 0; i < s_n && !yes; i++) yes = s_key[i].vol == k.vol && s_key[i].ino == k.ino && s_key[i].gen == k.gen;
    lx_irq_restore(f);
    return yes;
}
static key_t key(u64 id, u32 gen) { return (key_t){ volume(id), (u32)id, id >> 32 ? 0 : gen }; }
/* The folder on the Linux disk, held; NULL: it has none. */
lx_node_t *lx_side_get(u64 id, u32 gen) {
    key_t k = key(id, gen); char nm[40]; lx_node_t *n = 0;
    if (!s_root || !has(k)) return 0;
    name_of(nm, k);
    return s_root->ops->lookup(s_root, nm, (u32)kstrlen(nm), &n) ? 0 : n;
}
int lx_side_new(u64 id, u32 gen, u32 mode, const cred_t *c) {
    key_t k = key(id, gen); char nm[40]; name_of(nm, k);
    if (!s_root) return -LX_EROFS;
    int rc = s_root->ops->mkdir(s_root, nm, mode, c);
    if (!rc && !add(k)) { s_root->ops->rmdir(s_root, nm); rc = -LX_ENOMEM; }
    lx_side_tend();
    return rc;
}
/* The CareOS folder is to go: an error when there is something in this one. */
int lx_side_remove(u64 id, u32 gen) {
    key_t k = key(id, gen); char nm[40]; name_of(nm, k);
    int rc = s_root ? s_root->ops->rmdir(s_root, nm) : 0;
    if (!rc || rc == -LX_ENOENT) { forget(k); rc = 0; }
    return rc;
}
bool lx_side_wanted(const char *name, bool cargo) {
    static const char *const big[] = { "node_modules", ".next", ".nuxt", ".svelte-kit", ".turbo", ".venv", "venv", ".gradle" };
    for (u32 i = 0; i < sizeof big / sizeof big[0]; i++) if (!kstrcmp(name, big[i])) return s_root != 0;
    return cargo && s_root && !kstrcmp(name, "target");
}

/* ── what belongs to nobody ───────────────────────────────────────────────── */
#define DEEPEST 64
static void empty(lx_node_t *top, char *nm) {
    lx_node_t *at[DEEPEST]; u64 ck[DEEPEST]; u32 d = 0, pass[DEEPEST]; u64 ino; u8 t;
    at[0] = lx_node_hold(top); ck[0] = 0; pass[0] = 0;
    char (*path)[LX_NAME_MAX + 1] = (char (*)[LX_NAME_MAX + 1])kmalloc(DEEPEST * (LX_NAME_MAX + 1));
    for (u32 k = 0; path;) {
        if (!(++k & 15)) task_sleep_until(timer_ms() + 4); /* there is no hurry */
        int r = at[d]->ops->readdir(at[d], &ck[d], nm, &ino, &t);
        if (r == 1) {
            lx_node_t *n;
            if (!kstrcmp(nm, ".") || !kstrcmp(nm, "..")) continue;
            if (at[d]->ops->unlink(at[d], nm) != -LX_EISDIR) continue;
            if (!at[d]->ops->rmdir(at[d], nm) || d + 1 >= DEEPEST || at[d]->ops->lookup(at[d], nm, (u32)kstrlen(nm), &n)) continue;
            kstrcpy(path[d + 1], nm); at[++d] = n; ck[d] = 0; pass[d] = 0;
            continue;
        }
        if (!d) { if (r || pass[0]++) break; ck[0] = 0; continue; }
        if (at[d - 1]->ops->rmdir(at[d - 1], path[d]) == -LX_ENOTEMPTY && !r && pass[d]++ < 2) { ck[d] = 0; continue; }
        lx_node_put(at[d--]);
    }
    while (d) lx_node_put(at[d--]);
    lx_node_put(at[0]); kfree(path);
}
static void tender(void) {
    char *nm = (char *)kmalloc(LX_NAME_MAX + 1), to[24];
    u32 left = 0;
    for (u32 i = 0; nm; i++) {                            /* whose folder is gone, or is another one now */
        u64 f = lx_irq_save(); bool ok = i < s_n; key_t k = ok ? s_key[i] : (key_t){ 0, 0, 0 }; lx_irq_restore(f);
        if (!ok) break;
        if (!k.vol || k.vol != ext2_volume_id() || lx_care_generation(k.ino) == (i64)k.gen) continue;
        name_of(nm, k); ksprintf(to, "x%u-%u", timer_ms(), left++);
        if (!s_root->ops->rename(s_root, nm, s_root, to, 0)) { forget(k); i--; }
    }
    u64 ck = 0, ino; u8 t; lx_node_t *n;
    while (nm && s_root->ops->readdir(s_root, &ck, nm, &ino, &t) == 1) {
        if (nm[0] != 'x') continue;
        kstrncpy(to, nm, sizeof to - 1); to[sizeof to - 1] = 0;
        if (s_root->ops->lookup(s_root, to, (u32)kstrlen(to), &n)) continue;
        empty(n, nm); lx_node_put(n);
        s_root->ops->rmdir(s_root, to);
        serial_write("[linux] removed what was left of a project folder\n");
    }
    kfree(nm);
    s_tending = false;
    task_exit();
}
void lx_side_tend(void) {
    u64 f = lx_irq_save(); bool go = s_root && !s_tending; if (go) s_tending = true; lx_irq_restore(f);
    if (go && task_create("linux-tidy", tender) < 0) s_tending = false;
}
/* root: the disk's folder for these (the reference is taken); NULL: there is none. */
void lx_side_init(lx_node_t *root) {
    char *nm = (char *)kmalloc(LX_NAME_MAX + 1), to[24]; u64 ck = 0, ino; u8 t; key_t k; u32 old = 0;
    if (!root || !nm) return;
    s_root = root;
    while (root->ops->readdir(root, &ck, nm, &ino, &t) == 1) if (key_from(nm, &k)) {
        if (k.vol) add(k);
        else { ksprintf(to, "x0-%u-%u", timer_ms(), old++); root->ops->rename(root, nm, root, to, 0); }
    }
    kfree(nm);
    lx_side_tend();
}
