/* tests/host/test_ext2w.c -- writing to an ext2 volume (kernel/fs/ext2w.c).
 *
 * A model of folders and files is changed together with a small volume, at
 * random. Now and then the power goes: of what was written since the last
 * flush, any sectors may be missing. What comes back must be the model as last
 * committed (or as the commit under way would have it), and e2fsck must find
 * nothing to say about it. Seeds are fixed; TEST_SEED=n runs another. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include "ext2w.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); if (++fails > 20) exit(1); } } while (0)
#define BS 4096u
#define DT_REG 8
#define DT_DIR 4
#define DT_LNK 10

/* ── a disk that can lose its power ───────────────────────────────────────── */
static u8 *g_blank, *g_cur, *g_dur;            /* as made; as read now; what a power cut leaves for sure */
static u32 g_size;
typedef struct { u64 off; u32 len; u8 *d; } wr_t;
static wr_t g_wr[8192]; static u32 g_nwr;
static int g_fuse = -1;                        /* writes until the power goes */
static bool g_dead; static u32 g_calls;
static int d_read(void *c, u64 off, u32 len, void *b) { (void)c; if (g_dead || off + len > g_size) return -EXT2V_EIO; memcpy(b, g_cur + off, len); return 0; }
static int d_write(void *c, u64 off, u32 len, const void *b) {
    (void)c;
    bool now = g_fuse >= 0 && g_fuse-- == 0;
    if (g_dead || off + len > g_size) return -EXT2V_EIO;
    g_dead = now; g_calls++;                   /* the one the power goes in may arrive in part */
    memcpy(g_cur + off, b, len);
    if (g_nwr == 8192) { printf("FAIL too many writes without a flush\n"); exit(1); }
    g_wr[g_nwr++] = (wr_t){ off, len, memcpy(malloc(len), b, len) };
    return now ? -EXT2V_EIO : 0;
}
static int d_flush(void *c) {
    (void)c;
    if (g_fuse >= 0 && g_fuse-- == 0) g_dead = true;
    if (g_dead) return -EXT2V_EIO;
    for (u32 i = 0; i < g_nwr; i++) { memcpy(g_dur + g_wr[i].off, g_wr[i].d, g_wr[i].len); free(g_wr[i].d); }
    g_nwr = 0;
    return 0;
}
static void power_cut(void) {
    int odds = rand() % 5;                     /* nothing arrived ... everything did */
    for (u32 i = 0; i < g_nwr; i++) {
        for (u32 s = 0; s < g_wr[i].len; s += 512) if (rand() % 4 < odds) memcpy(g_dur + g_wr[i].off + s, g_wr[i].d + s, 512);
        free(g_wr[i].d);
    }
    g_nwr = 0; g_dead = false; g_fuse = -1;
    memcpy(g_cur, g_dur, g_size);
}
static void new_disk(void) { memcpy(g_cur, g_blank, g_size); memcpy(g_dur, g_blank, g_size); for (u32 i = 0; i < g_nwr; i++) free(g_wr[i].d); g_nwr = 0; g_dead = false; g_fuse = -1; }

static char dir[] = "/tmp/ext2wXXXXXX";
static bool fsck(const u8 *img) {
    char p[256], cmd[600]; snprintf(p, sizeof p, "%s/check%d.img", dir, getpid());
    FILE *f = fopen(p, "wb"); fwrite(img, 1, g_size, f); fclose(f);
    snprintf(cmd, sizeof cmd, "e2fsck -fn %s >%s.out 2>&1", p, p);
    if (!system(cmd)) return true;
    snprintf(cmd, sizeof cmd, "head -20 %s.out", p); if (system(cmd)) {}
    return false;
}

/* ── the model ────────────────────────────────────────────────────────────── */
#define NODES 48
#define NAMES 160
#define SPOTS 24                               /* the logical blocks a file may have: every depth of pointers */
static const u32 spot[SPOTS] = { 0, 1, 2, 3, 5, 10, 11, 12, 13, 14, 20, 500, 1034, 1035, 1036, 1037, 2059, 2060, 9000, 1049610, 1049611, 1049612, 1049613, 2100000 };
typedef struct { bool used; u8 type; u32 ino, id, names; u64 size; u32 ver[SPOTS]; bool open; char target[200]; } node_t;
typedef struct { bool used; int in, node; char name[60]; } name_t;
typedef struct { node_t n[NODES]; name_t e[NAMES]; } model_t;
static model_t M, committed, next;
static ext2w_t *W;
static u32 g_id, g_ver;

static u32 links_of(const model_t *m, int k) {
    if (m->n[k].type != DT_DIR) return m->n[k].names;
    u32 c = 2; for (int i = 0; i < NAMES; i++) if (m->e[i].used && m->e[i].in == k && m->n[m->e[i].node].type == DT_DIR) c++;
    return c;
}
static void stamp(u8 *b, u32 id, u32 l, u32 ver) { memset(b, (int)ver, BS); for (u32 s = 0; s < BS; s += 512) { u32 t[3] = { id, l, ver }; memcpy(b + s, t, 12); } }

/* Is the volume what the model says? after_cut: blocks written over since the commit may be newer. */
static const char *why;
static bool same(ext2w_t *w, const model_t *m, bool after_cut) {
    ext2v_t *v = ext2w_volume(w); static u8 b[BS];
#define NO(s) do { why = s; return false; } while (0)
    for (int k = 0; k < NODES; k++) {
        const node_t *n = &m->n[k]; ext2v_inode_t in;
        if (!n->used || (!n->names && k) ) continue;
        if (ext2v_inode(v, n->ino, &in)) NO("inode");
        if (in.links != links_of(m, k) + (k ? 0 : 1)) NO("links");     /* the root also has lost+found */
        if (n->type == DT_REG) {
            if (in.size != n->size) NO("size");
            for (int i = 0; i < SPOTS; i++) {
                u64 p; if (ext2v_bmap(v, &in, spot[i], &p)) NO("bmap");
                if (!n->ver[i]) { if (p) NO("a block that should not be"); continue; }
                if (!p) NO("a block is missing");
                if (d_read(0, p * BS, BS, b)) NO("read");
                for (u32 s = 0; s < BS; s += 512) { u32 t[3]; memcpy(t, b + s, 12); if (t[0] != n->id || t[1] != spot[i] || (after_cut ? t[2] < n->ver[i] : t[2] != n->ver[i])) NO("contents"); }
            }
        } else if (n->type == DT_LNK) {
            char t[256]; if (ext2v_readlink(v, &in, t, sizeof t) != (int)strlen(n->target) || strcmp(t, n->target)) NO("link target");
        } else {
            u64 c = 0; char nm[256]; u32 ino, have = 0, want = 0; u8 ty; int rc;
            while ((rc = ext2v_readdir(v, &in, &c, nm, &ino, &ty)) == 1) {
                if (!strcmp(nm, ".") || !strcmp(nm, "..") || (!k && (!strcmp(nm, "lost+found") || !strcmp(nm, "ballast") || !strcmp(nm, EXT2W_JOURNAL)))) continue;
                int i = 0; while (i < NAMES && !(m->e[i].used && m->e[i].in == k && !strcmp(m->e[i].name, nm))) i++;
                if (i == NAMES || m->n[m->e[i].node].ino != ino || m->n[m->e[i].node].type != ty) NO("a name that should not be");
                have++;
            }
            if (rc) NO("readdir");
            for (int i = 0; i < NAMES; i++) want += m->e[i].used && m->e[i].in == k;
            if (have != want) NO("a name is missing");
        }
    }
    return true;
}

static ext2v_inode_t get(int k) { ext2v_inode_t in; CHECK(!ext2v_inode(ext2w_volume(W), M.n[k].ino, &in)); return in; }
static int pick(int type) {                     /* a node with a name (or open), of the type; -1 */
    int c[NODES], n = 0;
    for (int k = 0; k < NODES; k++) if (M.n[k].used && (!type || M.n[k].type == type)) c[n++] = k;
    return n ? c[rand() % n] : -1;
}
static int pick_name(void) { int c[NAMES], n = 0; for (int i = 0; i < NAMES; i++) if (M.e[i].used) c[n++] = i; return n ? c[rand() % n] : -1; }
static bool commit(void) {
    u32 o[NODES], n = 0;
    for (int k = 1; k < NODES; k++) if (M.n[k].used && !M.n[k].names) o[n++] = M.n[k].ino;
    next = M;
    int rc = ext2w_commit(W, o, n);
    if (!rc) committed = M; else CHECK(g_dead);
    return !rc;
}
static int spot_free(void) { for (int i = 0; i < NAMES; i++) if (!M.e[i].used) return i; return -1; }
static bool below(int k, int top) {              /* k is top or in it */
    while (k != top) { if (!k) return false; int i = 0; while (i < NAMES && !(M.e[i].used && M.e[i].node == k)) i++; if (i == NAMES) return false; k = M.e[i].in; }
    return true;
}
static bool is_empty(int k) { for (int i = 0; i < NAMES; i++) if (M.e[i].used && M.e[i].in == k) return false; return true; }
static u32 g_full;

static int drop(int k) {                         /* one name less */
    ext2v_inode_t in = get(k); int rc;
    M.n[k].names--;
    if (M.n[k].names) { in.links--; return ext2w_put_inode(W, &in); }
    if (M.n[k].type == DT_REG && rand() % 3 == 0) { in.links = 0; M.n[k].open = true; return ext2w_put_inode(W, &in); }
    rc = ext2w_free_inode(W, &in, 1000);
    M.n[k].used = false;
    return rc;
}
static int do_create(int type) {
    int d = pick(DT_DIR), e = spot_free(), k = 1; ext2v_inode_t di, in; int rc;
    while (k < NODES && M.n[k].used) k++;
    if (e < 0 || k == NODES) return 0;
    di = get(d);
    u16 mode = type == DT_DIR ? 0040755 : type == DT_LNK ? 0120777 : 0100644;
    if ((rc = ext2w_new_inode(W, &di, mode, 1000, 70000, 1000, &in))) return rc;
    CHECK(in.uid == 1000 && in.gid == 70000);
    node_t n = { .used = true, .type = (u8)type, .ino = in.ino, .id = ++g_id, .names = 1 };
    if (type == DT_LNK) { int l = rand() % 2 ? 1 + rand() % 59 : 60 + rand() % 130; memset(n.target, 'a' + rand() % 26, l); rc = ext2w_symlink(W, &in, n.target, l); }
    if (type == DT_DIR) rc = ext2w_dir_init(W, &in, di.ino);
    name_t nm = { true, d, k, "" };
    int l = sprintf(nm.name, "n%u_%.*s", g_id, rand() % 40, "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
    if (!rc) rc = ext2w_dir_add(W, &di, nm.name, l, in.ino, (u8)type);
    if (rc) { ext2w_free_inode(W, &in, 1000); return rc; }
    in.links = type == DT_DIR ? 2 : 1;
    if ((rc = ext2w_put_inode(W, &in))) return rc;
    if (type == DT_DIR) { di = get(d); di.links++; if ((rc = ext2w_put_inode(W, &di))) return rc; }
    M.n[k] = n; M.e[e] = nm;
    return 0;
}
static int do_write(void) {
    int k = pick(DT_REG); if (k < 0) return 0;
    int s = rand() % SPOTS, run = 1 + rand() % 4; static u8 b[BS];
    ext2v_inode_t in = get(k);
    for (; run-- && s < SPOTS; s++) {
        u64 p; bool fresh; int rc = ext2w_block(W, &in, spot[s], &p, &fresh);
        if (rc) return rc;
        CHECK(fresh == !M.n[k].ver[s]);
        stamp(b, M.n[k].id, spot[s], ++g_ver);
        if ((rc = d_write(0, p * BS, BS, b))) return rc;
        M.n[k].ver[s] = g_ver;
        u64 end = (u64)spot[s] * BS + 1 + rand() % BS;
        if (end > in.size) { in.size = end; if ((rc = ext2w_put_inode(W, &in))) return rc; M.n[k].size = end; }
    }
    return 0;
}
static int do_truncate(void) {
    int k = pick(DT_REG); if (k < 0) return 0;
    u64 size = rand() % 4 ? (u64)spot[rand() % SPOTS] * BS + (rand() % 2 ? 0 : rand() % BS) : 0;
    ext2v_inode_t in = get(k); int rc = ext2w_truncate(W, &in, size);
    if (rc) return rc;
    M.n[k].size = size;
    for (int i = 0; i < SPOTS; i++) if ((u64)spot[i] * BS >= size) M.n[k].ver[i] = 0;
    return 0;
}
static int do_remove(void) {
    int i = pick_name(); if (i < 0) return 0;
    int k = M.e[i].node, d = M.e[i].in, rc; ext2v_inode_t di = get(d), in = get(k);
    if (M.n[k].type == DT_DIR) { int em = ext2w_dir_empty(W, &in); CHECK(em == is_empty(k) || g_dead); if (em != 1) return em < 0 ? em : 0; }
    if ((rc = ext2w_dir_del(W, &di, M.e[i].name, strlen(M.e[i].name)))) return rc;
    M.e[i].used = false;
    if (M.n[k].type == DT_DIR) { di = get(d); di.links--; if ((rc = ext2w_put_inode(W, &di))) return rc; }
    return drop(k);
}
static int do_link(void) {
    int i = pick_name(), d = pick(DT_DIR), e = spot_free(), rc;
    if (i < 0 || e < 0 || M.n[M.e[i].node].type == DT_DIR) return 0;
    int k = M.e[i].node; name_t nm = { true, d, k, "" }; int l = sprintf(nm.name, "l%u", ++g_id);
    ext2v_inode_t di = get(d), in;
    if ((rc = ext2w_dir_add(W, &di, nm.name, l, M.n[k].ino, M.n[k].type))) return rc;
    in = get(k); in.links++;
    if ((rc = ext2w_put_inode(W, &in))) return rc;
    M.n[k].names++; M.e[e] = nm;
    return 0;
}
static int do_rename(void) {
    int i = pick_name(), d = pick(DT_DIR), j = pick_name(), rc;
    if (i < 0) return 0;
    int k = M.e[i].node, from = M.e[i].in, t = M.n[k].type;
    if (t == DT_DIR && below(d, k)) return 0;
    ext2v_inode_t di, in;
    if (rand() % 2 && j != i && M.e[j].node != k && M.n[M.e[j].node].type == t && t != DT_DIR) {        /* over another */
        int old = M.e[j].node;
        di = get(M.e[j].in);
        if ((rc = ext2w_dir_set(W, &di, M.e[j].name, strlen(M.e[j].name), M.n[k].ino, (u8)t))) return rc;
        di = get(from);
        if ((rc = ext2w_dir_del(W, &di, M.e[i].name, strlen(M.e[i].name)))) return rc;
        M.e[j].node = k; M.e[i].used = false;
        return drop(old);
    }
    name_t nm = { true, d, k, "" }; int l = sprintf(nm.name, "r%u", ++g_id);
    di = get(d);
    if ((rc = ext2w_dir_add(W, &di, nm.name, l, M.n[k].ino, (u8)t))) return rc;
    di = get(from);
    if ((rc = ext2w_dir_del(W, &di, M.e[i].name, strlen(M.e[i].name)))) return rc;
    if (t == DT_DIR && d != from) {
        in = get(k); if ((rc = ext2w_dir_set(W, &in, "..", 2, M.n[d].ino, DT_DIR))) return rc;
        di = get(from); di.links--; if ((rc = ext2w_put_inode(W, &di))) return rc;
        di = get(d); di.links++; if ((rc = ext2w_put_inode(W, &di))) return rc;
    }
    M.e[i] = nm;
    return 0;
}
static int do_close(void) {
    for (int k = 1; k < NODES; k++) if (M.n[k].used && !M.n[k].names && rand() % 2) { ext2v_inode_t in = get(k); M.n[k].used = false; return ext2w_free_inode(W, &in, 1000); }
    return 0;
}
static void change(void) {
    int r = rand() % 100, rc;
    rc = r < 12 ? do_create(DT_REG) : r < 18 ? do_create(DT_DIR) : r < 21 ? do_create(DT_LNK) : r < 60 ? do_write() : r < 68 ? do_truncate() :
         r < 80 ? do_remove() : r < 85 ? do_link() : r < 95 ? do_rename() : do_close();
    if (rc == -EXT2W_ENOSPC) { g_full++; if (commit()) do_remove(); return; }
    CHECK(!rc || g_dead);
}

static bool open_disk(void) { char label[17]; int rc = ext2w_open(d_read, d_write, d_flush, 0, 2000, &W, label); CHECK(!rc); CHECK(rc || ext2w_writable(W)); return !rc && ext2w_writable(W); }
static void random_rounds(u32 seed, int rounds) {
    srand(seed); new_disk(); memset(&M, 0, sizeof M);
    M.n[0] = (node_t){ .used = true, .type = DT_DIR, .ino = EXT2V_ROOT, .names = 1 };
    committed = M;
    if (!open_disk()) return;
    if (seed & 1) {                                /* every other seed: a disk with little room */
        ext2v_inode_t root, in; u64 l = 0, p;
        CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &in));
        in.links = 1; CHECK(!ext2w_dir_add(W, &root, "ballast", 7, in.ino, DT_REG));
        while (ext2w_free_blocks(W) > 60) CHECK(!ext2w_block(W, &in, l++, &p, 0));
        in.size = l * BS; CHECK(!ext2w_put_inode(W, &in)); CHECK(!ext2w_commit(W, 0, 0));
    }
    for (int r = 0; r < rounds && fails < 5; r++) {
        int n = 1 + rand() % 120;
        bool cut = rand() % 4 != 0; int at = cut ? rand() % n : -1;
        next = committed;
        for (int i = 0; i < n && !g_dead; i++) {
            if (i == at) g_fuse = rand() % 60;
            change();
            if (!g_dead && (rand() % 25 == 0 || ext2w_pending(W) > 100)) commit();
        }
        if (!g_dead && rand() % 2) commit();
        if (cut) {
            ext2w_close(W); power_cut();
            if (!open_disk()) break;
            if (same(W, &committed, true)) M = committed;
            else { const char *a = why; if (same(W, &next, true)) M = next; else { printf("seed %u round %d: neither the last commit (%s) nor the next (%s)\n", seed, r, a, why); CHECK(!"the state after a power cut"); break; } }
            for (int k = 1; k < NODES; k++) if (!M.n[k].names) M.n[k].used = false;         /* no longer open */
            for (int k = 1; k < NODES; k++) if (M.n[k].used && M.n[k].type == DT_REG)        /* newer contents count from here on */
                for (int s = 0; s < SPOTS; s++) if (M.n[k].ver[s]) { ext2v_inode_t in = get(k); u64 p; static u8 b[BS]; CHECK(!ext2w_block(W, &in, spot[s], &p, 0)); stamp(b, M.n[k].id, spot[s], M.n[k].ver[s]); d_write(0, p * BS, BS, b); }
            d_flush(0); committed = M;
            CHECK(fsck(g_dur));
        } else {
            CHECK(same(W, &M, false) || (printf("%s\n", why), 0));
            if (rand() % 3 == 0) {                                            /* a clean stop: programs are gone, files closed */
                for (int k = 1; k < NODES; k++) if (M.n[k].used && !M.n[k].names) { ext2v_inode_t in = get(k); CHECK(!ext2w_free_inode(W, &in, 1)); M.n[k].used = false; }
                CHECK(commit()); if (rand() % 2) CHECK(!ext2w_rest(W)); ext2w_close(W); CHECK(fsck(g_dur)); if (!open_disk()) break; CHECK(same(W, &M, false));
            }
        }
    }
    ext2w_close(W);
}

/* ── one at a time ────────────────────────────────────────────────────────── */
static void test_full(void) {                    /* fill it to the last block, free it, fill it again: the same amount */
    new_disk(); if (!open_disk()) return;
    ext2v_inode_t root, in; u64 p, n[2] = { 0, 0 }; bool fresh;
    for (int k = 0; k < 2; k++) {
        CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &in));
        CHECK(!ext2w_dir_add(W, &root, "fill", 4, in.ino, DT_REG)); in.links = 1;
        while (!ext2w_block(W, &in, n[k], &p, &fresh)) n[k]++;
        in.size = n[k] * BS; CHECK(!ext2w_put_inode(W, &in)); CHECK(!ext2w_commit(W, 0, 0)); CHECK(fsck(g_dur));
        CHECK(ext2w_free_blocks(W) < 8); CHECK(ext2w_writable(W));
        CHECK(!ext2w_dir_del(W, &root, "fill", 4)); CHECK(!ext2w_free_inode(W, &in, 5));
        u64 q; ext2v_inode_t two; CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &two));
        CHECK(ext2w_block(W, &two, 0, &q, 0) == -EXT2W_ENOSPC || ext2w_free_blocks(W) >= 8);
        CHECK(!ext2w_free_inode(W, &two, 5)); CHECK(!ext2w_commit(W, 0, 0)); CHECK(fsck(g_dur));
    }
    CHECK(n[0] == n[1] && n[0] > 500);
    ext2w_close(W);
}
static void test_held(void) {                    /* a freed block is not given out before the commit */
    new_disk(); if (!open_disk()) return;
    ext2v_inode_t root, a, b; u64 pa, pb;
    CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &a)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &b));
    CHECK(!ext2w_block(W, &a, 0, &pa, 0)); CHECK(!ext2w_commit(W, 0, 0)); CHECK(!ext2w_truncate(W, &a, 0));
    int rc; u64 l = 0; while (!(rc = ext2w_block(W, &b, l++, &pb, 0))) CHECK(pb != pa);
    CHECK(rc == -EXT2W_ENOSPC);
    ext2w_close(W);
}
static void test_no_journal(void) {              /* an ordinary ext2 disk is readable, never written */
    new_disk(); if (!open_disk()) return;
    ext2v_inode_t root, in; char label[17];
    CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_dir_del(W, &root, EXT2W_JOURNAL, strlen(EXT2W_JOURNAL))); CHECK(!ext2w_commit(W, 0, 0));
    ext2w_close(W);
    CHECK(!ext2w_open(d_read, d_write, d_flush, 0, 1, &W, label)); CHECK(!ext2w_writable(W)); CHECK(!strcmp(label, "CareOS-Test"));
    CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &in) == -EXT2W_EROFS);
    CHECK(ext2w_commit(W, 0, 0) == -EXT2W_EROFS); CHECK(!g_nwr);
    ext2w_close(W);
}
static void test_rest(void) {                    /* after ext2w_rest what another system writes is not undone */
    for (int rest = 0; rest < 2; rest++) {
        new_disk(); if (!open_disk()) return;
        ext2v_inode_t root; CHECK(!ext2v_inode(ext2w_volume(W), 2, &root));
        root.mode = 0040700; CHECK(!ext2w_put_inode(W, &root)); CHECK(!(rest ? ext2w_rest(W) : ext2w_commit(W, 0, 0)));
        u64 at = 0; for (; at < g_size; at += 128) if (g_cur[at] == 0xc0 && g_cur[at + 1] == 0x41 && g_cur[at + 40] && at % 4096 == 256) break;
        ext2w_close(W); CHECK(at < g_size); if (at >= g_size) return; g_cur[at] = g_dur[at] = 0xed;
        if (!open_disk()) return;
        CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!rest || root.mode == 0040755);
        ext2w_close(W);
    }
}
static void test_indexed(void) {                 /* a folder with an index (htree) takes and loses names */
    new_disk(); if (!open_disk()) return;
    ext2v_t *v = ext2w_volume(W); ext2v_inode_t root, d; u32 ino, x; char nm[32];
    CHECK(!ext2v_inode(v, 2, &root)); CHECK(!ext2v_lookup(v, &root, "many", 4, &ino)); CHECK(!ext2v_inode(v, ino, &d)); CHECK(d.flags & 0x1000);
    CHECK(!ext2v_lookup(v, &d, "f0007", 5, &x));
    CHECK(!ext2w_dir_add(W, &d, "zz", 2, x, DT_REG));
    ext2v_inode_t f; CHECK(!ext2v_inode(v, x, &f)); f.links++; CHECK(!ext2w_put_inode(W, &f));
    for (int i = 0; i < 500; i += 3) {
        int l = sprintf(nm, "f%04d", i);
        CHECK(!ext2v_lookup(v, &d, nm, l, &x)); CHECK(!ext2w_dir_del(W, &d, nm, l)); CHECK(ext2w_dir_del(W, &d, nm, l) == -EXT2V_ENOENT);
        CHECK(!ext2v_inode(v, x, &f)); if (--f.links) CHECK(!ext2w_put_inode(W, &f)); else CHECK(!ext2w_free_inode(W, &f, 5));
    }
    CHECK(!ext2w_commit(W, 0, 0)); CHECK(fsck(g_dur));
    ext2w_close(W);
}
static void test_listing(void) {                 /* names come and go while a folder is being read */
    for (int seed = 0; seed < 12; seed++) {
        srand(seed); new_disk(); if (!open_disk()) return;
        ext2v_t *v = ext2w_volume(W); ext2v_inode_t root, d, f; u32 ino, x; u8 t; char nm[256]; u64 c = 0; int kept = 0, made = 0, n = 0, rc; bool gone[500] = { false };
        CHECK(!ext2v_inode(v, 2, &root)); CHECK(!ext2w_lookup(W, &root, "many", 4, &ino)); CHECK(!ext2v_inode(v, ino, &d)); CHECK(!ext2w_lookup(W, &d, "f0001", 5, &x)); CHECK(!ext2v_inode(v, x, &f));
        CHECK(ext2w_lookup(W, &d, "f9", 2, &x) == -EXT2V_ENOENT);
        for (;;) {
            CHECK(!ext2w_dir_seek(W, &d, &c));
            if ((rc = ext2v_readdir(v, &d, &c, nm, &x, &t)) != 1) break;
            if (nm[0] == 'f') { n++; CHECK(!gone[atoi(nm + 1)]); }
            for (int k = made < 600 ? rand() % 4 : 0; k; k--, made++) {
                int i = rand() % 500, l = sprintf(nm, "f%04d", i);
                if (!gone[i]) { CHECK(!ext2w_dir_del(W, &d, nm, l)); gone[i] = true; }
                l = sprintf(nm, "new%d_%d", (int)c, k); CHECK(!ext2w_dir_add(W, &d, nm, l, f.ino, DT_REG));
            }
        }
        CHECK(!rc);
        for (int i = 0; i < 500; i++) kept += !gone[i];
        CHECK(n >= kept);
        ext2w_close(W);
    }
}
static void test_cost(void) {                    /* the journal lies in one piece: it is written in a few goes, not block by block */
    new_disk(); if (!open_disk()) return;
    ext2v_inode_t root, a; u64 p;
    CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &a)); CHECK(!ext2w_dir_add(W, &root, "far", 3, a.ino, DT_REG)); a.links = 1;
    for (u32 i = 0; i < 40; i++) CHECK(!ext2w_block(W, &a, 2000 + i * 1024, &p, 0));
    CHECK(!ext2w_put_inode(W, &a));
    u32 n = ext2w_pending(W); g_calls = 0;
    CHECK(!ext2w_commit(W, 0, 0)); CHECK(n > 40); CHECK(g_calls <= n + n / 8 + 4 || (printf("%u blocks, %u writes\n", n, g_calls), 0));
    ext2w_close(W); CHECK(open_disk()); CHECK(!ext2v_inode(ext2w_volume(W), a.ino, &a)); u64 q; CHECK(!ext2v_bmap(ext2w_volume(W), &a, 2000 + 39 * 1024, &q)); CHECK(q == p);
    ext2w_close(W);
}
static void test_big(void) {                     /* a file past 2 GiB says so in the superblock */
    new_disk(); if (!open_disk()) return;
    ext2v_inode_t root, a; u64 p;
    CHECK(!ext2v_inode(ext2w_volume(W), 2, &root)); CHECK(!ext2w_new_inode(W, &root, 0100600, 0, 0, 5, &a)); CHECK(!ext2w_dir_add(W, &root, "big", 3, a.ino, DT_REG));
    a.links = 1; CHECK(!ext2w_block(W, &a, 1u << 20, &p, 0)); a.size = (1ULL << 32) + 9; CHECK(!ext2w_put_inode(W, &a)); CHECK(!ext2w_commit(W, 0, 0));
    CHECK(fsck(g_dur)); CHECK(!ext2v_inode(ext2w_volume(W), a.ino, &a)); CHECK(a.size == (1ULL << 32) + 9);
    CHECK(ext2w_block(W, &a, 0x100000000ULL, &p, 0) == -EXT2W_EFBIG);
    ext2w_close(W);
}

int main(void) {
    char cmd[900], p[256];
    if (!mkdtemp(dir)) return 1;
    snprintf(p, sizeof p, "%s/blank.img", dir);
    snprintf(cmd, sizeof cmd,
        "set -e; cd %s; mkdir t; mkdir t/many; for i in $(seq -f %%04g 0 499); do : > t/many/f$i; done; head -c %u /dev/zero | tr '\\0' '\\377' > t/" EXT2W_JOURNAL ";"
        "mke2fs -q -F -t ext2 -b 4096 -g 1024 -N 1200 -L CareOS-Test -d t blank.img 12M; e2fsck -fyD blank.img >/dev/null 2>&1 || true", dir, 256 * BS);
    if (system(cmd)) { printf("FAIL fixture\n"); return 1; }
    FILE *f = fopen(p, "rb"); fseek(f, 0, SEEK_END); g_size = (u32)ftell(f); rewind(f);
    g_blank = malloc(g_size); g_cur = malloc(g_size); g_dur = malloc(g_size);
    if (fread(g_blank, 1, g_size, f) != g_size) return 1;
    fclose(f);
    test_full(); test_held(); test_no_journal(); test_rest(); test_indexed(); test_listing(); test_big(); test_cost();
    /* the random rounds start from a disk without "many" */
    new_disk();
    if (open_disk()) {
        ext2v_t *v = ext2w_volume(W); ext2v_inode_t root, d, x; u64 c = 0; char nm[256]; u32 i; u8 t;
        CHECK(!ext2v_inode(v, 2, &root)); CHECK(!ext2v_lookup(v, &root, "many", 4, &i)); CHECK(!ext2v_inode(v, i, &d));
        while (ext2v_readdir(v, &d, &c, nm, &i, &t) == 1) if (nm[0] != '.') { CHECK(!ext2v_inode(v, i, &x)); CHECK(!ext2w_free_inode(W, &x, 1)); }
        CHECK(!ext2w_dir_del(W, &root, "many", 4)); CHECK(!ext2w_free_inode(W, &d, 1)); root.links--; CHECK(!ext2w_put_inode(W, &root));
        CHECK(!ext2w_commit(W, 0, 0)); CHECK(fsck(g_dur)); ext2w_close(W);
        memcpy(g_blank, g_dur, g_size);
        const char *s = getenv("TEST_SEED"), *r = getenv("TEST_ROUNDS");
        for (u32 seed = s ? (u32)atoi(s) : 1, k = 0; k < (s ? 1 : 8) && !fails; k++) {      /* a process each: e2fsck takes most of the time */
            fflush(stdout);
            if (!fork()) { random_rounds(seed + k, r ? atoi(r) : 60); if ((seed + k) & 1) CHECK(g_full); fflush(stdout); _exit(fails ? 1 : 0); }
        }
        for (int st; wait(&st) > 0;) if (st) fails++;
    }
    snprintf(cmd, sizeof cmd, "rm -rf %s", dir); if (system(cmd)) {}
    printf("ext2w: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
