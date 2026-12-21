/* tests/host/test_ext2v.c -- the instance-based ext2 reader (kernel/fs/ext2v.c),
 * run against images made here with mke2fs -d (4 KiB and 1 KiB blocks). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include "ext2v.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int img_read(void *ctx, u64 off, u32 len, void *buf) {
    return pread(*(int *)ctx, buf, len, (off_t)off) == (ssize_t)len ? 0 : -EXT2V_EIO;
}

static char dir[] = "/tmp/ext2vXXXXXX";

/* The source tree: every check below compares against these. */
static void make_tree(void) {
    char cmd[2048];
    snprintf(cmd, sizeof cmd,
        "set -e; cd %s; mkdir t; cd t;"
        "truncate -s 5G big; printf FAR | dd of=big bs=1 seek=$((4*1024*1024*1024+4096)) conv=notrunc status=none;"
        "head -c $((1024*1024+7)) /dev/urandom > med;"
        "head -c 20000000 /dev/urandom > large;"          /* past double-indirect with 1 KiB blocks */
        "ln -s 0123456789012345678901234567890123456789012345678901234567890123456789 slow;"
        "ln -s short.txt fast; printf hi > short.txt;"
        "mkdir many; (cd many; for i in $(seq -f %%04g 0 2999); do : > f$i; done)",
        dir);
    if (system(cmd)) { printf("FAIL fixture tree\n"); exit(1); }
}

static int make_image(const char *name, int bs) {
    char cmd[1024], path[256];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    snprintf(cmd, sizeof cmd, "mke2fs -q -F -t ext2 -b %d -L T%d -d %s/t %s 64M && e2fsck -fyD %s >/dev/null 2>&1; true",
             bs, bs, dir, path, path);
    if (system(cmd)) return -1;
    return open(path, O_RDONLY);
}

static u32 path_ino(ext2v_t *v, const char *p) {
    u32 ino = EXT2V_ROOT;
    while (*p) {
        while (*p == '/') p++;
        const char *e = p; while (*e && *e != '/') e++;
        if (e == p) break;
        ext2v_inode_t d;
        if (ext2v_inode(v, ino, &d) || ext2v_lookup(v, &d, p, (u32)(e - p), &ino)) return 0;
        p = e;
    }
    return ino;
}

static int same_as_file(ext2v_t *v, const char *name, u64 off, u32 len) {
    char src[256]; snprintf(src, sizeof src, "%s/t/%s", dir, name);
    int fd = open(src, O_RDONLY);
    u8 *a = malloc(len), *b = malloc(len);
    ssize_t want = pread(fd, a, len, (off_t)off);
    close(fd);
    ext2v_inode_t in;
    int ok = !ext2v_inode(v, path_ino(v, name), &in) && ext2v_read(v, &in, off, b, len) == want && !memcmp(a, b, (size_t)want);
    free(a); free(b);
    return ok;
}

static void check_volume(int fd, int bs) {
    ext2v_t *v = 0; char label[17];
    CHECK(ext2v_open(img_read, &fd, &v, label) == 0);
    if (!v) return;
    char want[8]; snprintf(want, sizeof want, "T%d", bs);
    CHECK(!strcmp(label, want));
    CHECK(ext2v_block_size(v) == (u32)bs);

    ext2v_inode_t in;
    u32 big = path_ino(v, "big");
    CHECK(big && ext2v_inode(v, big, &in) == 0);
    CHECK(in.size == 5ULL << 30);
    CHECK((in.mode & 0170000) == 0100000);
    char buf[16] = {0};
    CHECK(ext2v_read(v, &in, (4ULL << 30) + 4096, buf, 3) == 3 && !memcmp(buf, "FAR", 3));
    memset(buf, 1, sizeof buf);
    CHECK(ext2v_read(v, &in, 1ULL << 30, buf, 16) == 16);
    int zero = 1; for (int i = 0; i < 16; i++) if (buf[i]) zero = 0;
    CHECK(zero);
    CHECK(ext2v_read(v, &in, 5ULL << 30, buf, 4) == 0);                     /* at EOF */
    CHECK(ext2v_read(v, &in, (5ULL << 30) - 2, buf, 4) == 2);               /* stops at EOF */

    CHECK(same_as_file(v, "med", 0, 1024 * 1024 + 7));
    CHECK(same_as_file(v, "med", 4093, 9000));                             /* across block boundaries */
    CHECK(same_as_file(v, "large", 0, 20000000));                          /* ind / dind / tind (1 KiB) */
    CHECK(same_as_file(v, "large", 12 * (u64)bs - 5, 10));                 /* direct -> indirect edge */

    char link[128];
    u32 s = path_ino(v, "slow");
    CHECK(s && !ext2v_inode(v, s, &in) && (in.mode & 0170000) == 0120000);
    CHECK(ext2v_readlink(v, &in, link, sizeof link) == 70 && !strncmp(link, "0123456789", 10) && link[70] == 0);
    u32 f = path_ino(v, "fast");
    CHECK(f && !ext2v_inode(v, f, &in) && ext2v_readlink(v, &in, link, sizeof link) == 9 && !strcmp(link, "short.txt"));
    CHECK(ext2v_readlink(v, &in, link, 4) == 3 && !strcmp(link, "sho"));    /* truncated, still terminated */

    u32 m = path_ino(v, "many");
    CHECK(m && !ext2v_inode(v, m, &in));
    CHECK(bs == 1024 || (in.flags & 0x1000));                               /* htree-indexed */
    u32 ino;
    CHECK(ext2v_lookup(v, &in, "f2999", 5, &ino) == 0 && ino);
    CHECK(ext2v_lookup(v, &in, "f3000", 5, &ino) == -EXT2V_ENOENT);
    CHECK(ext2v_lookup(v, &in, "f299", 4, &ino) == -EXT2V_ENOENT);           /* prefix is not a match */
    u64 cookie = 0; char name[256]; u8 type; int n = 0, files = 0, dots = 0;
    while (ext2v_readdir(v, &in, &cookie, name, &ino, &type) == 1) {
        n++;
        if (name[0] == 'f' && type == 8) files++;
        if (!strcmp(name, ".") || !strcmp(name, "..")) dots++;
    }
    CHECK(n == 3002 && files == 3000 && dots == 2);
    ext2v_inode_t fi;
    CHECK(!ext2v_inode(v, path_ino(v, "med"), &fi) && ext2v_lookup(v, &fi, "x", 1, &ino) == -EXT2V_ENOTDIR);
    CHECK(path_ino(v, "nope") == 0);
    ext2v_close(v);
}

int main(void) {
    if (!mkdtemp(dir)) return 1;
    make_tree();
    int fd4 = make_image("i4.img", 4096), fd1 = make_image("i1.img", 1024);
    CHECK(fd4 >= 0 && fd1 >= 0);
    if (fd4 >= 0) check_volume(fd4, 4096);
    if (fd1 >= 0) check_volume(fd1, 1024);
    /* not ext2: */
    int zf = open("/dev/zero", O_RDONLY); ext2v_t *v = 0; char label[17];
    CHECK(ext2v_open(img_read, &zf, &v, label) == -EXT2V_EINVAL);
    char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir); if (system(cmd)) printf("note: could not remove %s\n", dir);
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("test_ext2v: ok\n");
    return 0;
}
