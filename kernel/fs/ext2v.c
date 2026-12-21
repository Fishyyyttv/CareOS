/* CareOS kernel/fs/ext2v.c -- an instance-based, read-only ext2 reader.
 * See include/ext2v.h. Layout facts (offsets into the superblock, group
 * descriptors, inodes and directory records) follow the ext2 on-disk format. */
#include "ext2v.h"

#ifdef HOST_TEST
#include <stdlib.h>
#include <string.h>
#define V_ALLOC(n) malloc(n)
#define V_FREE(p)  free(p)
#define V_COPY     memcpy
#define V_ZERO(p, n) memset(p, 0, n)
#else
#define V_ALLOC(n) kmalloc(n)
#define V_FREE(p)  kfree(p)
#define V_COPY     kmemcpy
#define V_ZERO(p, n) kmemset(p, 0, n)
#endif

#define EXT2_MAGIC        0xEF53
#define INCOMPAT_FILETYPE 0x0002u
#define INDEX_FL          0x1000u

struct ext2v {
    ext2v_read_fn rd; void *ctx;
    u32 bs, inode_size, inodes_per_group, groups;
    u64 blocks, free_blocks;
    bool filetype;
    u32 *itable;                       /* inode table block of each group */
};

static u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 le32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

u32 ext2v_block_size(const ext2v_t *v) { return v->bs; }
u64 ext2v_blocks(const ext2v_t *v) { return v->blocks; }
u64 ext2v_free_blocks(const ext2v_t *v) { return v->free_blocks; }

int ext2v_open(ext2v_read_fn rd, void *ctx, ext2v_t **out, char label[17]) {
    u8 sb[1024];
    *out = 0;
    if (rd(ctx, 1024, sizeof sb, sb)) return -EXT2V_EIO;
    if (le16(sb + 56) != EXT2_MAGIC) return -EXT2V_EINVAL;
    u32 log = le32(sb + 24), rev = le32(sb + 76);
    u32 incompat = rev ? le32(sb + 96) : 0;
    if (log > 2 || (incompat & ~INCOMPAT_FILETYPE)) return -EXT2V_ENOTSUP;   /* 1..4 KiB blocks; no extents, 64bit, meta_bg... */
    ext2v_t *v = (ext2v_t *)V_ALLOC(sizeof *v);
    if (!v) return -EXT2V_ENOMEM;
    V_ZERO(v, sizeof *v);
    v->rd = rd; v->ctx = ctx;
    v->bs = 1024u << log;
    v->inode_size = rev ? le16(sb + 88) : 128;
    v->inodes_per_group = le32(sb + 40);
    v->blocks = le32(sb + 4);
    v->free_blocks = le32(sb + 12);
    v->filetype = (incompat & INCOMPAT_FILETYPE) != 0;
    u32 bpg = le32(sb + 32), first = le32(sb + 20);
    if (!bpg || !v->inodes_per_group || v->inode_size < 128 || v->inode_size > v->bs) { V_FREE(v); return -EXT2V_EINVAL; }
    v->groups = (u32)((v->blocks - first + bpg - 1) / bpg);
    v->itable = (u32 *)V_ALLOC(sizeof(u32) * v->groups);
    if (!v->itable) { V_FREE(v); return -EXT2V_ENOMEM; }
    u64 gdt = (u64)(first + 1) * v->bs;               /* the descriptor table follows the superblock's block */
    for (u32 g = 0; g < v->groups; g++) {
        u8 d[32];
        if (rd(ctx, gdt + (u64)g * 32, 32, d)) { ext2v_close(v); return -EXT2V_EIO; }
        v->itable[g] = le32(d + 8);
    }
    for (int i = 0; i < 16; i++) label[i] = (char)sb[120 + i];
    label[16] = 0;
    *out = v;
    return 0;
}

void ext2v_close(ext2v_t *v) {
    if (!v) return;
    V_FREE(v->itable);
    V_FREE(v);
}

int ext2v_inode(ext2v_t *v, u32 ino, ext2v_inode_t *out) {
    if (ino == 0) return -EXT2V_EINVAL;
    u32 g = (ino - 1) / v->inodes_per_group, idx = (ino - 1) % v->inodes_per_group;
    if (g >= v->groups) return -EXT2V_EINVAL;
    u8 r[128];
    if (v->rd(v->ctx, (u64)v->itable[g] * v->bs + (u64)idx * v->inode_size, sizeof r, r)) return -EXT2V_EIO;
    V_ZERO(out, sizeof *out);
    out->ino = ino;
    out->mode = le16(r + 0);
    out->uid = le16(r + 2) | (u32)le16(r + 120) << 16;
    out->gid = le16(r + 24) | (u32)le16(r + 122) << 16;
    out->size = le32(r + 4);
    if ((out->mode & 0170000) == 0100000) out->size |= (u64)le32(r + 108) << 32;   /* large_file: i_size_high */
    out->atime = le32(r + 8); out->ctime = le32(r + 12); out->mtime = le32(r + 16);
    out->links = le16(r + 26);
    out->blocks512 = le32(r + 28);
    out->flags = le32(r + 32);
    for (int i = 0; i < 15; i++) out->block[i] = le32(r + 40 + i * 4);
    if (le32(r + 104) && out->blocks512 >= v->bs / 512) out->blocks512 -= v->bs / 512;  /* an xattr block is not data */
    return 0;
}

static int ptr_at(ext2v_t *v, u32 block, u64 idx, u32 *out) {
    if (!block) { *out = 0; return 0; }
    u8 b[4];
    if (v->rd(v->ctx, (u64)block * v->bs + idx * 4, 4, b)) return -EXT2V_EIO;
    *out = le32(b);
    return 0;
}

int ext2v_bmap(ext2v_t *v, const ext2v_inode_t *in, u64 l, u64 *pblock) {
    u64 ppb = v->bs / 4;
    u32 b;
    int rc = 0;
    if (l < 12) b = in->block[l];
    else if ((l -= 12) < ppb) rc = ptr_at(v, in->block[12], l, &b);
    else if ((l -= ppb) < ppb * ppb) {
        rc = ptr_at(v, in->block[13], l / ppb, &b);
        if (!rc) rc = ptr_at(v, b, l % ppb, &b);
    } else if ((l -= ppb * ppb) < ppb * ppb * ppb) {
        rc = ptr_at(v, in->block[14], l / (ppb * ppb), &b);
        if (!rc) rc = ptr_at(v, b, (l / ppb) % ppb, &b);
        if (!rc) rc = ptr_at(v, b, l % ppb, &b);
    } else return -EXT2V_EINVAL;
    *pblock = rc ? 0 : b;
    return rc;
}

i64 ext2v_read(ext2v_t *v, const ext2v_inode_t *in, u64 off, void *buf, u32 len) {
    if (off >= in->size) return 0;
    if ((u64)len > in->size - off) len = (u32)(in->size - off);
    u8 *dst = (u8 *)buf;
    u32 done = 0;
    while (done < len) {
        u64 pos = off + done, lb = pos / v->bs;
        u32 in_off = (u32)(pos % v->bs);
        u64 pb;
        int rc = ext2v_bmap(v, in, lb, &pb);
        if (rc) return rc;
        u32 n = v->bs - in_off;
        if (n > len - done) n = len - done;
        if (!pb) { V_ZERO(dst + done, n); done += n; continue; }
        /* run of physically consecutive blocks: one device read */
        while (done + n < len) {
            u64 nb;
            if (ext2v_bmap(v, in, lb + 1, &nb) || nb != pb + (in_off + n) / v->bs) break;
            u32 more = len - done - n < v->bs ? len - done - n : v->bs;
            n += more; lb++;
        }
        if (v->rd(v->ctx, pb * v->bs + in_off, n, dst + done)) return -EXT2V_EIO;
        done += n;
    }
    return (i64)done;
}

static u8 dtype_of(const ext2v_t *v, u8 ft) {
    static const u8 map[8] = {0, 8, 4, 2, 6, 1, 12, 10};   /* ext2 file_type -> Linux DT_* */
    return v->filetype && ft < 8 ? map[ft] : 0;
}

int ext2v_readdir(ext2v_t *v, const ext2v_inode_t *dir, u64 *cookie, char name[256], u32 *ino, u8 *type) {
    if ((dir->mode & 0170000) != 0040000) return -EXT2V_ENOTDIR;
    u8 rec[8];
    while (*cookie < dir->size) {
        u64 pos = *cookie;
        u32 in_blk = (u32)(pos % v->bs);
        if (in_blk > v->bs - 8) { *cookie = pos - in_blk + v->bs; continue; }
        if (ext2v_read(v, dir, pos, rec, 8) != 8) return -EXT2V_EIO;
        u16 rl = le16(rec + 4);
        u8 nl = rec[6];
        if (rl < 8 || (rl & 3) || in_blk + rl > v->bs || 8u + nl > rl) return -EXT2V_EIO;
        *cookie = pos + rl;
        u32 i = le32(rec);
        if (!i || !nl) continue;                       /* empty record (and htree interior blocks) */
        if (ext2v_read(v, dir, pos + 8, name, nl) != nl) return -EXT2V_EIO;
        name[nl] = 0;
        *ino = i;
        *type = dtype_of(v, rec[7]);
        return 1;
    }
    return 0;
}

int ext2v_lookup(ext2v_t *v, const ext2v_inode_t *dir, const char *want, u32 len, u32 *ino) {
    if ((dir->mode & 0170000) != 0040000) return -EXT2V_ENOTDIR;
    u64 cookie = 0; char name[256]; u8 t; u32 i;
    int rc;
    while ((rc = ext2v_readdir(v, dir, &cookie, name, &i, &t)) == 1) {
        u32 k = 0;
        while (k < len && name[k] == want[k]) k++;
        if (k == len && name[len] == 0) { *ino = i; return 0; }
    }
    return rc < 0 ? rc : -EXT2V_ENOENT;
}

int ext2v_readlink(ext2v_t *v, const ext2v_inode_t *in, char *buf, u32 cap) {
    if ((in->mode & 0170000) != 0120000) return -EXT2V_EINVAL;
    if (!cap) return -EXT2V_EINVAL;
    u64 n = in->size;
    if (n > 4095) return -EXT2V_EIO;
    u32 m = n < cap - 1 ? (u32)n : cap - 1;
    if (in->blocks512 == 0 && n < 60) {                 /* fast symlink: the target is in i_block */
        u8 raw[60];
        for (int i = 0; i < 15; i++) { u32 b = in->block[i]; raw[i * 4] = (u8)b; raw[i * 4 + 1] = (u8)(b >> 8); raw[i * 4 + 2] = (u8)(b >> 16); raw[i * 4 + 3] = (u8)(b >> 24); }
        V_COPY(buf, raw, m);
    } else if (ext2v_read(v, in, 0, buf, m) != (i64)m) return -EXT2V_EIO;
    buf[m] = 0;
    return (int)m;
}
