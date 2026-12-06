/* tests/host/test_fileops.c -- the chunked copy / move / delete state machine
 * against an in-memory mock file system with two "stores". */
#include "pure.h"
#include "fileops.h"
#include <assert.h>

typedef struct mnode {
    char name[64]; bool dir; int store; bool alive;
    u8 *data; u32 size;
    struct mnode *parent, *kids[32]; u32 nk;
} mnode;

static mnode pool[256]; static u32 npool;
static int fail_write_after = -1;     /* make the n-th write fail */

static mnode *mk(mnode *p, const char *nm, bool dir, int store) {
    mnode *n = &pool[npool++];
    memset(n, 0, sizeof *n);
    strncpy(n->name, nm, 63); n->dir = dir; n->store = store; n->alive = true; n->parent = p;
    if (p) p->kids[p->nk++] = n;
    return n;
}
static void unlink_node(mnode *n) {
    mnode *p = n->parent;
    for (u32 i = 0; i < p->nk; i++) if (p->kids[i] == n) { memmove(&p->kids[i], &p->kids[i + 1], (p->nk - i - 1) * sizeof(mnode *)); p->nk--; break; }
}
static bool m_is_dir(fo_node n) { return ((mnode *)n)->dir; }
static u32 m_count(fo_node n) { return ((mnode *)n)->nk; }
static fo_node m_child(fo_node n, u32 i) { return ((mnode *)n)->kids[i]; }
static const char *m_name(fo_node n) { return ((mnode *)n)->name; }
static u32 m_size(fo_node n) { return ((mnode *)n)->size; }
static fo_node m_parent(fo_node n) { return ((mnode *)n)->parent; }
static fo_node m_find(fo_node d, const char *nm) {
    mnode *m = d;
    for (u32 i = 0; i < m->nk; i++) if (!strcmp(m->kids[i]->name, nm)) return m->kids[i];
    return NULL;
}
static fo_node m_mkdir(fo_node d, const char *nm) { mnode *e = m_find(d, nm); if (e) return e->dir ? e : NULL; return mk(d, nm, true, ((mnode *)d)->store); }
static fo_node m_mkfile(fo_node d, const char *nm) { mnode *e = m_find(d, nm); if (e) return e->dir ? NULL : e; return mk(d, nm, false, ((mnode *)d)->store); }
static int m_read(fo_node f, u32 off, void *buf, u32 len) { mnode *m = f; if (off + len > m->size) return -1; memcpy(buf, m->data + off, len); return (int)len; }
static int m_write(fo_node f, u32 off, const void *buf, u32 len) {
    mnode *m = f;
    if (fail_write_after == 0) return -1;
    if (fail_write_after > 0) fail_write_after--;
    if (off + len > m->size) { m->data = realloc(m->data, off + len); m->size = off + len; }
    memcpy(m->data + off, buf, len); return (int)len;
}
static int m_remove(fo_node n) { mnode *m = n; if (m->dir && m->nk) return -1; unlink_node(m); m->alive = false; free(m->data); m->data = NULL; return 0; }
static int m_move(fo_node n, fo_node d, const char *nm) { mnode *m = n; unlink_node(m); strncpy(m->name, nm, 63); m->parent = d; ((mnode *)d)->kids[((mnode *)d)->nk++] = m; return 0; }
static bool m_same(fo_node a, fo_node b) { return ((mnode *)a)->store == ((mnode *)b)->store; }
static bool m_valid(fo_node n) { return n && ((mnode *)n)->alive; }
static int flushes;
static void m_flush(fo_node d) { (void)d; flushes++; }
static const fo_fs_t FS = { m_is_dir, m_count, m_child, m_name, m_size, m_parent, m_find, m_mkdir, m_mkfile,
                            m_read, m_write, m_remove, m_move, m_same, m_valid, m_flush };

static mnode *file(mnode *p, const char *nm, u32 size) {
    mnode *f = mk(p, nm, false, p->store);
    f->data = malloc(size ? size : 1); f->size = size;
    for (u32 i = 0; i < size; i++) f->data[i] = (u8)(i * 7 + nm[0]);
    return f;
}
static bool same_tree(mnode *a, mnode *b) {
    if (a->dir != b->dir) return false;
    if (!a->dir) return a->size == b->size && (!a->size || !memcmp(a->data, b->data, a->size));
    if (a->nk != b->nk) return false;
    for (u32 i = 0; i < a->nk; i++) {
        mnode *bb = m_find(b, a->kids[i]->name);
        if (!bb || !same_tree(a->kids[i], bb)) return false;
    }
    return true;
}
static int run(fo_job_t *j, u32 budget, u32 *steps) {
    int st; u32 n = 0;
    while ((st = fo_step(j, budget)) == FO_RUNNING) { n++; assert(n < 100000); }
    if (steps) *steps = n;
    return st;
}

int main(void) {
    char out[64];
    fo_copy_name("photo.png", false, 1, out, sizeof out); assert(!strcmp(out, "photo copy.png"));
    fo_copy_name("photo.png", false, 3, out, sizeof out); assert(!strcmp(out, "photo copy 3.png"));
    fo_copy_name("a.tar.gz", false, 1, out, sizeof out); assert(!strcmp(out, "a.tar copy.gz"));
    fo_copy_name(".profile", false, 1, out, sizeof out); assert(!strcmp(out, ".profile copy"));
    fo_copy_name("Music.d", true, 2, out, sizeof out); assert(!strcmp(out, "Music.d copy 2"));
    fo_copy_name("x.txt", false, 0, out, sizeof out); assert(!strcmp(out, "x.txt"));
    fo_copy_name("averyveryverylongname.txt", false, 1, out, 16); assert(!strcmp(out, "averyv copy.txt"));

    /* A tree on store 0: /src/{a.txt 300 KB, empty, sub/{b.bin 5, deep/{c 0}}} */
    mnode *root = mk(NULL, "", true, 0);
    mnode *src = mk(root, "src", true, 0);
    file(src, "a.txt", 300 * 1024);
    mk(src, "empty", true, 0);
    mnode *sub = mk(src, "sub", true, 0);
    file(sub, "b.bin", 5);
    mnode *deep = mk(sub, "deep", true, 0);
    file(deep, "c", 0);
    mnode *dst = mk(root, "dst", true, 0);

    /* Copy: incremental (a 300 KB file at 16 KB a step takes many steps), exact. */
    fo_job_t j; fo_node s1[1] = { src };
    assert(fo_begin(&j, &FS, FO_COPY, s1, 1, dst));
    assert(j.items_total == 7 && j.bytes_total == 300 * 1024 + 5);
    u32 steps = 0;
    assert(fo_step(&j, 16 * 1024) == FO_RUNNING);
    assert(fo_percent(&j) < 100);
    assert(run(&j, 16 * 1024, &steps) == FO_DONE && steps > 15);
    assert(j.items_done == 7 && j.bytes_done == j.bytes_total && fo_percent(&j) == 100);
    mnode *copy = m_find(dst, "src");
    assert(copy && same_tree(src, copy));
    fo_end(&j);

    /* Copy into the same folder: "src copy", then "src copy 2". */
    assert(fo_begin(&j, &FS, FO_COPY, s1, 1, root)); assert(run(&j, 1 << 20, NULL) == FO_DONE); fo_end(&j);
    assert(m_find(root, "src copy") && same_tree(src, m_find(root, "src copy")));
    assert(fo_begin(&j, &FS, FO_COPY, s1, 1, root)); assert(run(&j, 1 << 20, NULL) == FO_DONE); fo_end(&j);
    assert(m_find(root, "src copy 2"));

    /* Never into itself. */
    assert(!fo_begin(&j, &FS, FO_COPY, s1, 1, sub) && j.state == FO_FAILED && strstr(j.msg, "itself"));
    fo_node sm[1] = { sub };
    assert(!fo_begin(&j, &FS, FO_MOVE, sm, 1, deep));

    /* Cancel in the middle of the big file: the half file is removed. */
    mnode *dst2 = mk(root, "dst2", true, 0);
    assert(fo_begin(&j, &FS, FO_COPY, s1, 1, dst2));
    for (int i = 0; i < 4; i++) assert(fo_step(&j, 8 * 1024) == FO_RUNNING);
    fo_cancel(&j);
    assert(fo_step(&j, 8 * 1024) == FO_CANCELLED);
    mnode *partial = m_find(dst2, "src");
    assert(partial && !m_find(partial, "a.txt"));
    fo_end(&j);

    /* A write that fails stops the job with a message and no half file. */
    mnode *dst3 = mk(root, "dst3", true, 0);
    fail_write_after = 2;
    assert(fo_begin(&j, &FS, FO_COPY, s1, 1, dst3));
    assert(run(&j, 64 * 1024, NULL) == FO_FAILED && strstr(j.msg, "write"));
    assert(!m_find(m_find(dst3, "src"), "a.txt"));
    fail_write_after = -1;
    fo_end(&j);

    /* Move on one store is a rename, with what Undo needs. */
    mnode *mv = file(root, "note.md", 10);
    fo_node s2[1] = { mv };
    assert(fo_begin(&j, &FS, FO_MOVE, s2, 1, dst));
    assert(run(&j, 4096, NULL) == FO_DONE);
    assert(mv->parent == dst && j.nmoved == 1 && j.from[0] == root && !strcmp(j.from_name[0], "note.md"));
    fo_end(&j);
    /* Moving to where it already is does nothing. */
    assert(!fo_begin(&j, &FS, FO_MOVE, s2, 1, dst) && j.state == FO_DONE);

    /* Move across stores: copy, then delete the source tree. */
    mnode *disk = mk(root, "disk", true, 1);
    mnode *keep = mk(root, "keep", true, 0);
    mnode *ref = mk(root, "ref", true, 0);
    { fo_node s[1] = { copy }; assert(fo_begin(&j, &FS, FO_COPY, s, 1, ref)); assert(run(&j, 1 << 20, NULL) == FO_DONE); fo_end(&j); }
    mnode *refc = m_find(ref, "src");
    { fo_node s[1] = { copy }; assert(fo_begin(&j, &FS, FO_MOVE, s, 1, disk)); assert(run(&j, 32 * 1024, NULL) == FO_DONE); fo_end(&j); }
    assert(!copy->alive && !m_find(dst, "src"));
    assert(m_find(disk, "src") && ((mnode *)m_find(disk, "src"))->store == 1 && same_tree(refc, m_find(disk, "src")));
    (void)keep;

    /* Delete a tree one item per step (cost-limited), deepest first. */
    mnode *gone = m_find(disk, "src");
    fo_node s3[1] = { gone };
    assert(fo_begin(&j, &FS, FO_DELETE, s3, 1, NULL));
    assert(j.items_total == 7);
    assert(run(&j, FO_ITEM_COST, &steps) == FO_DONE && steps >= 6);
    assert(!m_find(disk, "src") && j.items_done == 7);
    fo_end(&j);

    /* Several sources, one of them a plain file. */
    mnode *multi = mk(root, "multi", true, 0);
    { fo_node s[2] = { sub, mv }; assert(fo_begin(&j, &FS, FO_COPY, s, 2, multi)); assert(run(&j, 1000, NULL) == FO_DONE); fo_end(&j); }
    assert(m_find(multi, "sub") && m_find(multi, "note.md") && same_tree(sub, m_find(multi, "sub")));
    assert(flushes > 0);

    puts("fileops OK");
    return 0;
}
