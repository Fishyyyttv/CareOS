/* tests/host/test_homestore.c -- the home folder on a disk CareOS prepares itself.
 *
 * kernel/vfs.c, kernel/ext2.c, kernel/fs/mkfs.c and kernel/fsck.c as they are, on a disk in
 * memory. The small store of an unformatted disk is filled, the disk set up, the machine
 * started again; the power goes after any one write. e2fsck is the judge. Each start is a
 * process of its own (fork): nothing in memory outlives it. */
#include "kernel.h"
#include "ext2.h"
#include "recovery.h"
#include "fsck.h"
extern int printf(const char *, ...), system(const char *), fork(void), waitpid(int, int *, int), open(const char *, int, ...), close(int), unlink(const char *);
extern int snprintf(char *, unsigned long, const char *, ...), rand(void), srand(unsigned), memcmp(const void *, const void *, unsigned long), fflush(void *);
extern long write(int, const void *, unsigned long);
extern void *malloc(unsigned long), free(void *), *mmap(void *, unsigned long, int, int, int, long), exit(int) __attribute__((noreturn)), _exit(int) __attribute__((noreturn)), *memcpy(void *, const void *, unsigned long), *memset(void *, int, unsigned long);

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); if (++fails > 12) _exit(1); } } while (0)

/* ── the disk ─────────────────────────────────────────────────────────────── */
static u8 *g_disk; static u32 g_sectors;
static struct shared { int fuse, broken; u32 luck, writes, reads, sectors, flushes; } *g;       /* fuse: writes until the power goes; -1 never */
int ata_read_sectors(u32 lba, u8 n, void *b) { if (!n || lba + n > g_sectors) return -2; g->reads++; memcpy(b, g_disk + (u64)lba * 512, n * 512u); return 0; }
/* The disk has a cache: what was written since the last flush may be there or not when the power goes, each for itself. */
static struct wr { u32 lba, n; u8 *old, *new; } s_wr[20000]; static u32 s_nwr;
static void cut(u32 part) {
    for (u32 i = s_nwr; i-- > 0;) memcpy(g_disk + (u64)s_wr[i].lba * 512, s_wr[i].old, s_wr[i].n * 512u);
    for (u32 i = 0; i < s_nwr; i++) if (rand() % 4) memcpy(g_disk + (u64)s_wr[i].lba * 512, s_wr[i].new, (i + 1 == s_nwr ? part : s_wr[i].n) * 512u);
    _exit(77);
}
int ata_flush(void) { g->flushes++; for (u32 i = 0; i < s_nwr; i++) free(s_wr[i].old), free(s_wr[i].new); s_nwr = 0; return 0; }
int ata_write_quick(u32 lba, u8 n, const void *b) {
    if (!n || lba + n > g_sectors) return -2;
    if (g->fuse >= 0 && s_nwr < 20000) { struct wr *w = &s_wr[s_nwr++]; w->lba = lba; w->n = n; w->old = malloc(n * 512u); w->new = malloc(n * 512u); memcpy(w->old, g_disk + (u64)lba * 512, n * 512u); memcpy(w->new, b, n * 512u); }
    memcpy(g_disk + (u64)lba * 512, b, n * 512u); g->writes++; g->sectors += n;
    if (g->fuse == 0) { srand(g->writes * 31 + g->luck); cut(rand() % 2 ? n : (u32)rand() % (n + 1u)); }      /* the last one whole or in part */
    if (g->fuse > 0) g->fuse--;
    return 0;
}
int ata_write_sectors(u32 lba, u8 n, const void *b) { int r = ata_write_quick(lba, n, b); return r ? r : ata_flush(); }
bool ata_is_present(void) { return true; }
u32 ata_get_sectors(void) { return g_sectors; }

/* ── the rest of the kernel ───────────────────────────────────────────────── */
static u32 s_ms = 1000;
u32 timer_ms(void) { return s_ms; }
void *kmalloc(size_t n) { return malloc(n ? n : 1); }
void kfree(void *p) { free(p); }
void serial_write(const char *s) { (void)s; }
void rtc_read(rtc_time_t *t) { memset(t, 0, sizeof *t); t->year = 2026; t->month = 12; t->day = 23; t->hour = 12; }
u32 fp_unix(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s) { (void)y; (void)mo; (void)d; return 1798027200u + h * 3600 + mi * 60 + s; }
bool user_ids_by_name(const char *n, u32 *u, u32 *gi) { if (kstrcmp(n, "user")) return false; *u = *gi = 1000; return true; }
bool vfs_enforce(const fs_node_t *n, u32 a) { (void)n; (void)a; return true; }
void vfs_set_owner_current(fs_node_t *n) { (void)n; }
int rec_rm_tree(u32 p, const char *name) { return ext2_unlink(p, name); }
void *kmemset(void *p, int c, size_t n) { return memset(p, c, n); }
void *kmemcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
int kmemcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
size_t kstrlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int kstrcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (u8)*a - (u8)*b; }
int kstrncmp(const char *a, const char *b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (u8)*a - (u8)*b; if (!*a) break; } return 0; }
char *kstrcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *kstrncpy(char *d, const char *s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
char *kstrcat(char *d, const char *s) { kstrcpy(d + kstrlen(d), s); return d; }
char *kstrchr(const char *s, int c) { for (; *s; s++) if (*s == (char)c) return (char *)s; return 0; }
char *kstrrchr(const char *s, int c) { char *r = 0; for (; *s; s++) if (*s == (char)c) r = (char *)s; return r; }
extern int kfmt_vformat(char *, size_t, const char *, __builtin_va_list);
int ksprintf(char *b, const char *f, ...) { __builtin_va_list a; __builtin_va_start(a, f); int n = kfmt_vformat(b, 64, f, a); __builtin_va_end(a); return n; }
void kutoa(u32 n, char *b, int base) { (void)base; snprintf(b, 12, "%u", n); }

/* ── a start of the machine ───────────────────────────────────────────────── */
/* What a cut may leave for the repair: a deleted file's room not yet free. Anything else is a journal that does not hold. */
static bool part_of(const char *l, const char *w) { for (; *l; l++) { u32 i = 0; while (w[i] && l[i] == w[i]) i++; if (!w[i]) return true; } return false; }
static void tell(const char *l) { if (!part_of(l, "free ") && !part_of(l, "will be freed") && !part_of(l, "bitmap") && !part_of(l, "fsck:") && !part_of(l, "fixed:") && l[0] && !g->broken++) printf("a cut left: %s\n", l); }
static void boot(void) {
    vfs_init();
    if (ext2_mount() == 0) {
        ext2_journal_init();
        if (!ext2_was_clean()) { fsck_report_t r; CHECK(fsck_run(FSCK_REPAIR, tell, &r) == 0); }
    }
    vfs_storage_online();
}
static int start(void (*what)(void)) {
    fflush(0);
    int pid = fork(), st = 0;
    if (!pid) { boot(); what(); fflush(0); _exit(fails ? 1 : 0); }
    waitpid(pid, &st, 0);
    int rc = (st & 0x7f) ? 99 : (st >> 8) & 255;
    if (rc != 0 && rc != 77) { fails++; printf("FAIL start ended with %d\n", rc); }
    return rc;
}
static void off(void) { ext2_mark_clean(); }
static void judge(int line) {                                            /* e2fsck on what is there */
    extern int getpid(void); char f[60], out[60]; snprintf(f, sizeof f, "/dev/shm/homestore%d", getpid()); snprintf(out, sizeof out, "%s.out", f); int fd = open(f, 01102, 0600);
    u32 end = (g_sectors - CAREOS_DISK_RESERVED_SECTORS) / 8 * 8; u64 left = (u64)end * 512, at = 0;
    while (left) { long k = write(fd, g_disk + at, left > 1u << 30 ? 1u << 30 : left); if (k <= 0) { CHECK(!"write"); break; } at += (u64)k; left -= (u64)k; }
    close(fd);
    char cmd[200]; snprintf(cmd, sizeof cmd, "e2fsck -fn %s > %s 2>&1", f, out);
    if (system(cmd)) { fails++; printf("FAIL line %d: e2fsck is not content\n", line); fflush(0); snprintf(cmd, sizeof cmd, "grep -v ^Pass %s | head -12", out); system(cmd); }
    unlink(f); unlink(out);
}

/* ── what a person has ────────────────────────────────────────────────────── */
static void put(const char *dir, const char *name, const char *text) { fs_node_t *d = vfs_resolve_path(dir), *f = d ? vfs_mkfile(d, name) : 0; CHECK(f && vfs_write(f, text, (u32)kstrlen(text)) == (int)kstrlen(text)); }
static bool is(const char *path, const char *text) { fs_node_t *f = vfs_resolve_path(path); char b[64] = { 0 }; return f && f->size == kstrlen(text) && vfs_read(f, b, 63) == (int)kstrlen(text) && !kstrcmp(b, text); }
static void live(void) { fs_node_t *d = vfs_resolve_path("/home/user/Documents"); CHECK(vfs_mkdir(d, "CodeTest")); put("/home/user/Documents/CodeTest", "hello.cl", "print hi"); put("/home/user", ".prefs", "dark=1"); put("/home/user/Documents", "empty", ""); }
static bool mine(void) { return is("/home/user/Documents/CodeTest/hello.cl", "print hi") && is("/home/user/.prefs", "dark=1") && is("/home/user/Documents/empty", ""); }
static void see(void) { CHECK(mine()); }
static int prepare(void) { int r = vfs_setup_begin(); while (r > 0) r = vfs_setup_step(); return r; }

static u8 *g_tail;                                                       /* the small store, settings, accounts */
#define TAIL (CAREOS_DISK_RESERVED_SECTORS * 512u)
static void setup(void) {
    u64 sz = 0; CHECK(!ext2_is_mounted() && vfs_setup_possible(&sz) && sz > (u64)g_sectors * 500);
    fs_node_t *f = vfs_resolve_path("/home/user/Documents/CodeTest/hello.cl");
    CHECK(prepare() == 0); CHECK(ext2_is_mounted() && !vfs_setup_possible(0));
    CHECK(f == vfs_resolve_path("/home/user/Documents/CodeTest/hello.cl") && f->inode_num);     /* what is open stays open */
    see(); put("/home/user/Documents", "after", "works at once"); see(); off();
}
static void after(void) { CHECK(ext2_is_mounted()); see(); CHECK(is("/home/user/Documents/after", "works at once")); off(); }

/* ── many, and large ──────────────────────────────────────────────────────── */
static u8 pat(u32 i, u32 k) { return (u8)(i * 31 + k * 7 + (k >> 9)); }
static void fill(void) {
    fs_node_t *d = vfs_mkdir(vfs_resolve_path("/home/user/Documents"), "big"); char n[40];
    for (u32 i = 0; i < 1500; i++) { snprintf(n, sizeof n, "file-%u.txt", i); char t[40]; snprintf(t, sizeof t, "this is %u", i); put("/home/user/Documents/big", n, t); }
    CHECK(d->child_count == 1500);
    fs_node_t *f = vfs_mkfile(d, "large"); u8 *b = malloc(9u << 20); for (u32 k = 0; k < 9u << 20; k++) b[k] = pat(1, k);
    CHECK(vfs_write(f, (char *)b, 9u << 20) == 9 << 20);
    f = vfs_mkfile(d, "cut"); CHECK(vfs_write(f, (char *)b, 6u << 20) == 6 << 20);
    CHECK(ext2_truncate(f->inode_num, 50001) == 0); f->size = 50001;
    CHECK(vfs_write_at(f, 60000, "tail", 4) == 4);                       /* between them: zeros */
    f = vfs_mkfile(d, "pieces"); for (u32 k = 0; k < 300000; k += 777) CHECK(vfs_write_at(f, k, (char *)b + k, 777) == 777);
    free(b);
    for (u32 i = 0; i < 40; i++) { snprintf(n, sizeof n, "d%u", i); d = vfs_mkdir(d, n); if (i > 20) break; }
    CHECK(d); off();
}
static void filled(void) {
    CHECK(vfs_nodes_free() > 20000);
    fs_node_t *d = vfs_resolve_path("/home/user/Documents/big"); CHECK(d && d->child_count == 1504);
    u32 held = 0; for (u32 i = 0; i < d->child_count; i++) held += d->children[i]->data != 0; CHECK(held == 0);      /* looking into a folder reads no file */
    CHECK(is("/home/user/Documents/big/file-0.txt", "this is 0") && is("/home/user/Documents/big/file-1499.txt", "this is 1499"));
    fs_node_t *f = vfs_resolve_path("/home/user/Documents/big/large"); bool ok = f && f->size == 9u << 20 && vfs_load(f);
    for (u32 k = 0; ok && k < 9u << 20; k++) ok = (u8)f->data[k] == pat(1, k); CHECK(ok);
    f = vfs_resolve_path("/home/user/Documents/big/cut"); ok = f && f->size == 60004 && vfs_load(f);
    for (u32 k = 0; ok && k < 60000; k++) ok = (u8)f->data[k] == (k < 50001 ? pat(1, k) : 0); CHECK(ok && !memcmp(f->data + 60000, "tail", 4));
    f = vfs_resolve_path("/home/user/Documents/big/pieces"); ok = f && vfs_load(f); for (u32 k = 0; ok && k < 300000; k++) ok = (u8)f->data[k] == pat(1, k); CHECK(ok);
    s_ms += 60000; vfs_idle(); CHECK(!f->data && f->size >= 300000); CHECK(vfs_load(f) && (u8)f->data[299999] == pat(1, 299999));      /* let go, and back */
    f = vfs_resolve_path("/home/user/Documents/big/file-7.txt"); CHECK(vfs_delete(f) == 0 && d->child_count == 1503 && !vfs_find(d, "file-7.txt"));
    off();
}
static u64 g_free0; static void emptied(void) { static u64 fr; CHECK(vfs_delete(vfs_resolve_path("/home/user/Documents/big")) == 0); CHECK(vfs_home_space(0, &fr)); (void)g_free0; see(); off(); }
static void limit(void) {
    fs_node_t *d = vfs_mkdir(vfs_resolve_path("/home/user"), "many"); char n[20]; u32 i = 0;
    for (; i < FS_DIR_MAX + 5; i++) { snprintf(n, sizeof n, "%u", i); if (!vfs_mkfile(d, n)) break; }
    CHECK(i == FS_DIR_MAX && d->child_count == FS_DIR_MAX && ext2_lookup(d->inode_num, n) == 0);      /* refused, not half made */
    off();
}

/* ── the power goes while the disk is set up ──────────────────────────────── */
static bool s_was; static void setup_cut(void) { prepare(); off(); }
static void either(void) { s_was = ext2_is_mounted(); see(); if (!s_was) { CHECK(vfs_setup_possible(0)); CHECK(prepare() == 0); see(); } off(); }
static void no_room(void) { CHECK(!vfs_setup_possible(0) || prepare() < 0); CHECK(!ext2_is_mounted()); see(); }
static void change(void) { put("/home/user", "one", "1"); { fs_node_t *f = vfs_mkfile(vfs_resolve_path("/home/user"), "linux"); CHECK(f && vfs_write_at(f, 0, "in place", 8) == 8); } put("/home/user/Documents", "two", "2"); fs_node_t *f = vfs_resolve_path("/home/user/Documents/CodeTest/hello.cl"); vfs_move(f, vfs_resolve_path("/home/user"), "moved.cl"); vfs_delete(vfs_resolve_path("/home/user/.prefs")); vfs_mkdir(vfs_resolve_path("/home/user"), "new"); off(); }
static bool none_or(const char *path, const char *text) { fs_node_t *f = vfs_resolve_path(path); return !f || !f->size || is(path, text); }      /* never a size without what was written */
static void changed(void) { CHECK(none_or("/home/user/one", "1") && none_or("/home/user/Documents/two", "2") && none_or("/home/user/linux", "in place")); CHECK(is("/home/user/moved.cl", "print hi") != is("/home/user/Documents/CodeTest/hello.cl", "print hi")); CHECK(is("/home/user/Documents/after", "works at once")); off(); }

/* More than the small store holds: what does not fit is said, and never garbles what comes after it. */
static bool has(const char *path, u32 n, u8 v) { fs_node_t *f = vfs_resolve_path(path); static u8 b[50000]; if (!f || f->size != n || vfs_read(f, (char *)b, n) != (int)n) return false; for (u32 i = 0; i < n; i++) if (b[i] != v) return false; return true; }
static void lot(const char *name, u32 n, u8 v) { static u8 b[50000]; memset(b, v, n); fs_node_t *f = vfs_mkfile(vfs_resolve_path("/home/user/Documents"), name); CHECK(f && vfs_write(f, (const char *)b, n) == (int)n); }
static void crowd(void) { CHECK(!vfs_home_lost()); lot("first", 40000, 'a'); CHECK(!vfs_home_lost()); lot("second", 20000, 'b'); CHECK(vfs_home_lost()); put("/home/user/Documents", "third", "still here"); }
static void crowded(void) { CHECK(has("/home/user/Documents/first", 40000, 'a')); CHECK(is("/home/user/Documents/third", "still here")); fs_node_t *f = vfs_resolve_path("/home/user/Documents/second"); CHECK(f && f->size == 0); see(); }
static void crowd_setup(void) { crowd(); CHECK(prepare() == 0); CHECK(!vfs_home_lost()); off(); }
static void crowd_after(void) { CHECK(ext2_is_mounted()); CHECK(has("/home/user/Documents/first", 40000, 'a')); CHECK(has("/home/user/Documents/second", 20000, 'b')); CHECK(is("/home/user/Documents/third", "still here")); see(); off(); }
static void disk(u32 mb) { g_sectors = mb * 2048; g_disk = mmap(0, (u64)g_sectors * 512, 3, 0x4021, -1, 0); g->fuse = -1; }      /* shared, no memory set aside */
static void same_tail(void) { CHECK(!memcmp(g_tail, g_disk + (u64)g_sectors * 512 - TAIL, TAIL)); }
static u8 *was; static u64 all;
static void keep(void) { all = (u64)g_sectors * 512; if (!was) was = malloc(all); memcpy(was, g_disk, all); }
static void whole(u32 mb) {
    disk(mb); start(live); memcpy(g_tail, g_disk + (u64)g_sectors * 512 - TAIL, TAIL);
    start(setup); judge(__LINE__); same_tail(); start(after); judge(__LINE__);
    start(fill); judge(__LINE__); start(filled); judge(__LINE__); start(emptied); judge(__LINE__); start(limit); judge(__LINE__); same_tail();
    printf("%u MB: %u writes, %u flushes, %u sectors, %u reads\n", mb, g->writes, g->flushes, g->sectors, g->reads);
}
static void size0(void) { whole(64); } static void size1(void) { whole(300); } static void size2(void) { whole(1100); }
/* Power cuts: after each write of the setup, then after each write of a few changes. */
static void cuts_setup(void) {
    disk(16); start(live); keep(); u32 cuts = 0, old = 0;
    for (int k = 0;; k++) {
        memcpy(g_disk, was, all); g->fuse = k; int rc = start(setup_cut); g->fuse = -1;
        if (rc != 77) break;
        cuts++; bool magic = g_disk[1080] == 0x53 && g_disk[1081] == 0xEF; old += !magic;
        start(either); if (k % 9 == 0) judge(__LINE__);
        if (fails) { printf("at write %d\n", k); break; }
    }
    printf("power cut at %u places of the setup\n", cuts); CHECK(cuts > 40 && old > cuts / 2 && old < cuts);
}
static void cuts_changes(void) {
    disk(16); start(live); start(setup); keep(); u32 cuts = 0;
    for (int k = 0, rc = 77; !fails && rc == 77; k++) for (g->luck = 0; g->luck < 8 && !fails; g->luck++) {      /* what of the disk's cache was written: eight times by chance */
        memcpy(g_disk, was, all); g->fuse = k; rc = start(change); g->fuse = -1; if (rc != 77) break;
        cuts += !g->luck; start(changed); if (k % 5 == 0 && !g->luck) judge(__LINE__);
        CHECK(!g->broken);
        if (fails) printf("at write %d of the changes, luck %u\n", k, g->luck);
    }
    printf("power cut at %u places of the changes\n", cuts); CHECK(cuts > 20 || fails);
}
static void small(void) {
    disk(16); start(live); start(crowd); start(crowded);
    disk(16); start(live); start(crowd_setup); judge(__LINE__); start(crowd_after); judge(__LINE__);
    /* A disk with something on it is never touched. */
    static const u32 AT[] = { 0, 1, 2, 7, 64, 2048, 8 * 300 };
    for (u32 i = 0; i < 7; i++) { disk(16); start(live); g_disk[AT[i] * 512ull + 100] = 0x5a; keep(); start(no_room); CHECK(!memcmp(was, g_disk, all - TAIL)); if (fails) break; }
    disk(1); start(live); start(no_room);
}
int main(void) {                                             /* side by side, each with disks of its own */
    static void (*const part[])(void) = { size0, size1, size2, cuts_setup, cuts_changes, small };
    int pid[6], bad = 0;
    for (int i = 0; i < 6; i++) if (!(pid[i] = fork())) { g = mmap(0, 4096, 3, 0x21, -1, 0); g->fuse = -1; g_tail = malloc(TAIL); part[i](); fflush(0); _exit(fails != 0); }
    for (int i = 0; i < 6; i++) { int st = 1; waitpid(pid[i], &st, 0); if (st) { bad++; printf("FAIL part %d\n", i); } }
    printf(bad ? "homestore: %d bad\n" : "homestore: ok\n", bad);
    return bad != 0;
}
