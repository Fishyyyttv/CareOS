/* CareOS kernel/fs/ext2w.c -- writing to an ext2 volume. See include/ext2w.h.
 *
 * The journal file: blocks 0 and 1 are headers, used in turn (the newer valid
 * one counts); from block 2 the list of target block numbers, then the blocks.
 * A commit writes list and blocks, flushes, writes its header, flushes, writes
 * the blocks into place, flushes. Replaying a finished commit changes nothing,
 * and once the next one has begun to overwrite the blocks the checksum says so.
 *
 * A block freed since the last commit is still part of a file on the disk, so
 * it is not handed out again before the next one (`held`). */
#include "ext2w.h"
#include "ext2v_priv.h"

#define BS     4096u
#define PPB    (BS / 4)
#define BUCKETS 512u
#define CLEAN_MAX 1024u                 /* 4 MiB of blocks kept for reading */
#define MAGIC  0x324C4A4572614321ULL
#define SB_OFF 1024u

typedef struct buf { struct buf *next, *dnext; u64 blk; bool dirty; u8 *d; } buf_t;
struct ext2w {
    ext2v_t *v;
    ext2v_read_fn rd; ext2w_write_fn wr; ext2w_flush_fn fl; void *ctx;
    buf_t *hash[BUCKETS];
    buf_t *dirty; u32 ndirty, nclean, hand;
    u8 *held; bool any_held;            /* a bit per block */
    u32 first, bpg, first_ino;
    u64 nfree;
    u32 *jmap; u32 njmap;               /* the journal file's blocks */
    u64 seq;
    bool ok;                            /* takes changes */
    u32 next_blk;
};
static u16 g16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 g32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static void p16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void p32(u8 *p, u32 v) { p16(p, v); p16(p + 2, v >> 16); }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }
static void p64(u8 *p, u64 v) { p32(p, (u32)v); p32(p + 4, (u32)(v >> 32)); }

static int broken(ext2w_t *w, int rc) { w->ok = false; return rc; }
void ext2w_give_up(ext2w_t *w) { w->ok = false; }

/* ── blocks in memory ─────────────────────────────────────────────────────── */
static buf_t **slot_of(ext2w_t *w, u64 blk) {
    buf_t **e = &w->hash[(blk * 0x9E3779B1u) % BUCKETS];
    while (*e && (*e)->blk != blk) e = &(*e)->next;
    return e;
}
static void let_go(buf_t *b) { V_FREE(b->d); V_FREE(b); }
static void trim(ext2w_t *w) {                              /* pointers from bget stay good until the next bget: never the bucket just used */
    for (u32 k = 0; k < BUCKETS && w->nclean > CLEAN_MAX; k++) {
        buf_t **e = &w->hash[w->hand++ % BUCKETS];
        while (*e) { buf_t *b = *e; if (b->dirty) { e = &b->next; continue; } *e = b->next; let_go(b); w->nclean--; }
    }
}
/* The block, read if it must be. zero: it is new, do not read it. */
static u8 *bget(ext2w_t *w, u64 blk, bool zero) {
    buf_t *b = *slot_of(w, blk);
    if (!b) {
        if (w->nclean > CLEAN_MAX + 64) trim(w);
        b = (buf_t *)V_ALLOC(sizeof *b); u8 *d = b ? (u8 *)V_ALLOC(BS) : 0;
        if (!d) { if (b) V_FREE(b); return 0; }
        if (!zero && w->rd(w->ctx, blk * BS, BS, d)) { V_FREE(d); V_FREE(b); return 0; }
        V_ZERO(b, sizeof *b); b->blk = blk; b->d = d;
        buf_t **e = slot_of(w, blk);
        b->next = *e; *e = b; w->nclean++;
    }
    if (zero) V_ZERO(b->d, BS);
    return b->d;
}
static void soil(ext2w_t *w, u64 blk) {
    buf_t *b = *slot_of(w, blk);
    if (!b || b->dirty) return;
    b->dirty = true; b->dnext = w->dirty; w->dirty = b; w->ndirty++; w->nclean--;
}
static void forget(ext2w_t *w, u64 blk) {                    /* freed: whatever it held is of no use */
    buf_t **e = slot_of(w, blk), *b = *e;
    if (!b) return;
    if (b->dirty) { buf_t **q = &w->dirty; while (*q != b) q = &(*q)->dnext; *q = b->dnext; w->ndirty--; } else w->nclean--;
    *e = b->next; let_go(b);
}
/* What ext2v reads through: single blocks from memory, runs from the disk with changed blocks laid over. */
static int vol_rd(void *ctx, u64 off, u32 len, void *out) {
    ext2w_t *w = (ext2w_t *)ctx; u8 *o = (u8 *)out;
    if (!(off % BS) && !(len % BS)) {
        int rc = w->rd(w->ctx, off, len, o);
        if (rc) return rc;
        if (w->ndirty) for (u32 i = 0; i < len / BS; i++) { buf_t *b = *slot_of(w, off / BS + i); if (b && b->dirty) V_COPY(o + (u64)i * BS, b->d, BS); }
        return 0;
    }
    while (len) {
        u32 in = (u32)(off % BS), n = BS - in < len ? BS - in : len;
        u8 *d = bget(w, off / BS, false);
        if (!d) return -EXT2V_EIO;
        V_COPY(o, d + in, n); off += n; o += n; len -= n;
    }
    return 0;
}

/* ── counts and bitmaps ───────────────────────────────────────────────────── */
static u64 gd_blk(ext2w_t *w, u32 g) { return w->first + 1 + g * 32 / BS; }
static u8 *gd(ext2w_t *w, u32 g) { u8 *d = bget(w, gd_blk(w, g), false); return d ? d + g * 32 % BS : 0; }
/* Free blocks, free inodes and folders of group g and of the volume. */
static int count(ext2w_t *w, u32 g, i32 blocks, i32 inodes, i32 dirs) {
    u8 *d = gd(w, g);
    if (!d) return broken(w, -EXT2V_EIO);
    p16(d + 12, (u32)(g16(d + 12) + blocks)); p16(d + 14, (u32)(g16(d + 14) + inodes)); p16(d + 16, (u32)(g16(d + 16) + dirs));
    soil(w, gd_blk(w, g));
    u8 *s = bget(w, SB_OFF / BS, false);
    if (!s) return broken(w, -EXT2V_EIO);
    s += SB_OFF % BS;
    p32(s + 12, g32(s + 12) + (u32)blocks); p32(s + 16, g32(s + 16) + (u32)inodes);
    w->nfree = g32(s + 12);
    soil(w, SB_OFF / BS);
    return 0;
}
static int zero_bit(const u8 *map, u32 from, u32 n, const u8 *held, u64 base) {
    for (u32 i = from; i < n; i++) {
        if (!(i & 7) && map[i >> 3] == 0xFF) { i += 7; continue; }
        if (map[i >> 3] & (1u << (i & 7))) continue;
        if (held && (held[(base + i) >> 3] & (1u << ((base + i) & 7)))) continue;
        return (int)i;
    }
    return -1;
}
static int balloc(ext2w_t *w, u64 *out) {
    if (!w->ok) return -EXT2W_EROFS;
    u32 g0 = (w->next_blk - w->first) / w->bpg, at0 = (w->next_blk - w->first) % w->bpg;
    for (u32 k = 0; k <= w->v->groups; k++) {
        u32 g = (g0 + k) % w->v->groups; u8 *d = gd(w, g);
        if (!d) return broken(w, -EXT2V_EIO);
        if (!g16(d + 12)) continue;
        u64 mb = g32(d), base = w->first + (u64)g * w->bpg;
        u32 n = w->v->blocks - base < w->bpg ? (u32)(w->v->blocks - base) : w->bpg;
        u8 *m = bget(w, mb, false);
        if (!m) return broken(w, -EXT2V_EIO);
        int i = zero_bit(m, k ? 0 : at0, n, w->any_held ? w->held : 0, base);
        if (i < 0) continue;
        m[i >> 3] |= (u8)(1u << (i & 7)); soil(w, mb);
        *out = base + (u32)i;
        w->next_blk = *out + 1 < w->v->blocks ? (u32)*out + 1 : w->first;
        return count(w, g, -1, 0, 0);
    }
    return -EXT2W_ENOSPC;
}
static int bfree(ext2w_t *w, u64 blk) {
    if (blk <= w->first || blk >= w->v->blocks) return broken(w, -EXT2V_EIO);
    u32 g = (u32)((blk - w->first) / w->bpg), i = (u32)((blk - w->first) % w->bpg);
    u8 *d = gd(w, g); u64 mb = d ? g32(d) : 0; u8 *m = d ? bget(w, mb, false) : 0;
    if (!m) return broken(w, -EXT2V_EIO);
    if (!(m[i >> 3] & (1u << (i & 7)))) return broken(w, -EXT2V_EIO);       /* free already: the volume is damaged */
    m[i >> 3] &= (u8)~(1u << (i & 7)); soil(w, mb);
    w->held[blk >> 3] |= (u8)(1u << (blk & 7)); w->any_held = true;
    forget(w, blk);
    return count(w, g, 1, 0, 0);
}

/* ── inodes ───────────────────────────────────────────────────────────────── */
static u8 *raw(ext2w_t *w, u32 ino, u64 *blk) {
    u32 g = (ino - 1) / w->v->inodes_per_group, i = (ino - 1) % w->v->inodes_per_group;
    if (!ino || g >= w->v->groups) return 0;
    u64 off = (u64)i * w->v->inode_size;
    *blk = w->v->itable[g] + off / BS;
    u8 *d = bget(w, *blk, false);
    return d ? d + off % BS : 0;
}
int ext2w_put_inode(ext2w_t *w, const ext2v_inode_t *in) {
    if (!w->ok) return -EXT2W_EROFS;
    u64 blk; u8 *r = raw(w, in->ino, &blk);
    if (!r) return broken(w, -EXT2V_EIO);
    p16(r, in->mode); p16(r + 2, in->uid); p16(r + 120, in->uid >> 16); p16(r + 24, in->gid); p16(r + 122, in->gid >> 16);
    p32(r + 4, (u32)in->size);
    if ((in->mode & 0170000) == 0100000) p32(r + 108, (u32)(in->size >> 32));
    p32(r + 8, in->atime); p32(r + 12, in->ctime); p32(r + 16, in->mtime);
    p16(r + 26, in->links); p32(r + 28, in->blocks512 + (g32(r + 104) ? BS / 512 : 0)); p32(r + 32, in->flags);
    for (int i = 0; i < 15; i++) p32(r + 40 + i * 4, in->block[i]);
    soil(w, blk);
    if (in->size >> 31 && (in->mode & 0170000) == 0100000) {       /* the volume says so when it has files this large */
        u8 *s = bget(w, SB_OFF / BS, false);
        if (!s) return broken(w, -EXT2V_EIO);
        s += SB_OFF % BS;
        if (!(g32(s + 100) & 2u)) { p32(s + 100, g32(s + 100) | 2u); soil(w, SB_OFF / BS); }
    }
    return 0;
}
int ext2w_new_inode(ext2w_t *w, const ext2v_inode_t *dir, u16 mode, u32 uid, u32 gid, u32 now, ext2v_inode_t *out) {
    if (!w->ok) return -EXT2W_EROFS;
    bool folder = (mode & 0170000) == 0040000;
    u32 g0 = (dir->ino - 1) / w->v->inodes_per_group, ng = w->v->groups;
    for (u32 k = 0; k < ng; k++) {
        u32 g = (g0 + k) % ng; u8 *d = gd(w, g);
        if (!d) return broken(w, -EXT2V_EIO);
        if (!g16(d + 14)) continue;
        u64 mb = g32(d + 4); u8 *m = bget(w, mb, false);
        if (!m) return broken(w, -EXT2V_EIO);
        int i = zero_bit(m, g ? 0 : w->first_ino - 1, w->v->inodes_per_group, 0, 0);
        if (i < 0) continue;
        u32 ino = g * w->v->inodes_per_group + (u32)i + 1;
        u64 blk; u8 *r = raw(w, ino, &blk);
        if (!r) return broken(w, -EXT2V_EIO);
        m = bget(w, mb, false);
        if (!m) return broken(w, -EXT2V_EIO);
        m[i >> 3] |= (u8)(1u << (i & 7)); soil(w, mb);
        r = raw(w, ino, &blk);
        if (!r) return broken(w, -EXT2V_EIO);
        u32 gen = g32(r + 100);
        V_ZERO(r, w->v->inode_size); p32(r + 100, gen + 1);
        if (w->v->inode_size > 128) p16(r + 128, 32);       /* i_extra_isize */
        soil(w, blk);
        V_ZERO(out, sizeof *out);
        out->ino = ino; out->mode = mode; out->uid = uid; out->gid = gid;
        out->atime = out->mtime = out->ctime = now;
        int rc = count(w, g, 0, -1, folder ? 1 : 0);
        return rc ? rc : ext2w_put_inode(w, out);
    }
    return -EXT2W_ENOSPC;
}
int ext2w_free_inode(ext2w_t *w, ext2v_inode_t *in, u32 now) {
    if (!w->ok) return -EXT2W_EROFS;
    bool folder = (in->mode & 0170000) == 0040000, fast = (in->mode & 0170000) == 0120000 && !in->blocks512, dev = (in->mode & 0170000) == 0020000 || (in->mode & 0170000) == 0060000;
    int rc = fast || dev ? 0 : ext2w_truncate(w, in, 0);
    if (rc) return rc;
    V_ZERO(in->block, sizeof in->block); in->links = 0; in->size = 0; in->mode = 0;      /* without a type nobody frees it twice */
    if ((rc = ext2w_put_inode(w, in))) return rc;
    u64 blk; u8 *r = raw(w, in->ino, &blk);
    if (!r) return broken(w, -EXT2V_EIO);
    u32 all = w->v->groups * w->v->inodes_per_group;           /* i_dtime; e2fsck takes one this small for a list of orphans (a clock not set) */
    p32(r + 20, now > all ? now : all + 1); p32(r + 108, 0); soil(w, blk);
    u32 g = (in->ino - 1) / w->v->inodes_per_group, i = (in->ino - 1) % w->v->inodes_per_group;
    u8 *d = gd(w, g); u64 mb = d ? g32(d + 4) : 0; u8 *m = d ? bget(w, mb, false) : 0;
    if (!m) return broken(w, -EXT2V_EIO);
    if (!(m[i >> 3] & (1u << (i & 7)))) return broken(w, -EXT2V_EIO);
    m[i >> 3] &= (u8)~(1u << (i & 7)); soil(w, mb);
    return count(w, g, 0, 1, folder ? -1 : 0);
}

/* ── a file's blocks ──────────────────────────────────────────────────────── */
/* l as steps: block[p[0]], then entry p[1] of that block, ... Returns how many, 0 past the end. */
static u32 path_of(u64 l, u32 p[4]) {
    if (l < 12) { p[0] = (u32)l; return 1; }
    if ((l -= 12) < PPB) { p[0] = 12; p[1] = (u32)l; return 2; }
    if ((l -= PPB) < (u64)PPB * PPB) { p[0] = 13; p[1] = (u32)(l / PPB); p[2] = (u32)(l % PPB); return 3; }
    if ((l -= (u64)PPB * PPB) < (u64)PPB * PPB * PPB) { p[0] = 14; p[1] = (u32)(l / PPB / PPB); p[2] = (u32)(l / PPB % PPB); p[3] = (u32)(l % PPB); return 4; }
    return 0;
}
int ext2w_block(ext2w_t *w, ext2v_inode_t *in, u64 l, u64 *pblock, bool *fresh) {
    if (!w->ok) return -EXT2W_EROFS;
    u32 p[4], n = path_of(l, p);
    if (!n) return -EXT2W_EFBIG;
    if (fresh) *fresh = false;
    if (w->nfree < 8 && !in->block[p[0]]) return -EXT2W_ENOSPC;      /* so a chain of new blocks is never cut short */
    u64 at = in->block[p[0]], made; int rc;
    bool changed = false;
    if (!at) {
        if ((rc = balloc(w, &made))) return rc;
        in->block[p[0]] = (u32)made; in->blocks512 += BS / 512; at = made; changed = true;
        if (n > 1) { if (!bget(w, made, true)) return broken(w, -EXT2V_ENOMEM); soil(w, made); }
        else if (fresh) *fresh = true;
    }
    for (u32 k = 1; k < n; k++) {
        u8 *d = bget(w, at, false);
        if (!d) return broken(w, -EXT2V_EIO);
        u64 nx = g32(d + p[k] * 4);
        if (!nx) {
            if ((rc = balloc(w, &made))) { if (changed) { int e = ext2w_put_inode(w, in); if (e) return e; } return rc; }
            in->blocks512 += BS / 512; changed = true; nx = made;
            if (!(d = bget(w, at, false))) return broken(w, -EXT2V_EIO);
            p32(d + p[k] * 4, (u32)made); soil(w, at);
            if (k + 1 < n) { if (!bget(w, made, true)) return broken(w, -EXT2V_ENOMEM); soil(w, made); }
            else if (fresh) *fresh = true;
        }
        at = nx;
    }
    *pblock = at;
    return changed ? ext2w_put_inode(w, in) : 0;
}
/* Free what is under blk (depth levels of pointers), from logical block `keep` on; base is its first.
 * *gone: blk itself went too. */
static int prune(ext2w_t *w, ext2v_inode_t *in, u64 blk, u32 depth, u64 base, u64 keep, bool *gone) {
    int rc;
    *gone = false;
    if (depth) {
        u64 span = 1; for (u32 k = 1; k < depth; k++) span *= PPB;
        if (base + span * PPB <= keep) return 0;
        for (u32 i = 0; i < PPB; i++) {
            u64 b0 = base + i * span;
            if (b0 + span <= keep) continue;
            u8 *d = bget(w, blk, false);
            if (!d) return broken(w, -EXT2V_EIO);
            u32 c = g32(d + i * 4); bool g;
            if (!c) continue;
            if ((rc = prune(w, in, c, depth - 1, b0, keep, &g))) return rc;
            if (g && base < keep) { if (!(d = bget(w, blk, false))) return broken(w, -EXT2V_EIO); p32(d + i * 4, 0); soil(w, blk); }
        }
    }
    if (base < keep) return 0;
    in->blocks512 -= BS / 512; *gone = true;
    return bfree(w, blk);
}
int ext2w_truncate(ext2w_t *w, ext2v_inode_t *in, u64 size) {
    if (!w->ok) return -EXT2W_EROFS;
    u64 keep = (size + BS - 1) / BS, base[4] = { 12, 12 + PPB, 12 + PPB + (u64)PPB * PPB, 0 };
    if (keep > 12 + PPB + (u64)PPB * PPB + (u64)PPB * PPB * PPB) return -EXT2W_EFBIG;
    for (u32 i = 0; i < 15; i++) {                            /* also when it grows: blocks past the old end were never part of it */
        if (!in->block[i]) continue;
        bool g; int rc = prune(w, in, in->block[i], i < 12 ? 0 : i - 11, i < 12 ? i : base[i - 12], keep, &g);
        if (rc) return rc;
        if (g) in->block[i] = 0;
    }
    in->size = size;
    return ext2w_put_inode(w, in);
}
int ext2w_symlink(ext2w_t *w, ext2v_inode_t *in, const char *t, u32 len) {
    if (!len || len >= BS) return -EXT2V_EINVAL;
    if (len < 60) {
        u8 b[60]; V_ZERO(b, sizeof b); V_COPY(b, t, len);
        for (int i = 0; i < 15; i++) in->block[i] = g32(b + i * 4);
    } else {
        u64 blk; int rc = ext2w_block(w, in, 0, &blk, 0);
        if (rc) return rc;
        u8 *d = bget(w, blk, true);
        if (!d) return broken(w, -EXT2V_ENOMEM);
        V_COPY(d, t, len); soil(w, blk);
    }
    in->size = len;
    return ext2w_put_inode(w, in);
}

/* ── folders ──────────────────────────────────────────────────────────────── */
static u8 ftype(const ext2w_t *w, u8 dt) {
    if (!w->v->filetype) return 0;
    switch (dt) { case 8: return 1; case 4: return 2; case 2: return 3; case 6: return 4; case 1: return 5; case 12: return 6; case 10: return 7; default: return 0; }
}
static void rec(ext2w_t *w, u8 *r, u32 ino, u32 rl, const char *name, u32 len, u8 type) {
    p32(r, ino); p16(r + 4, rl); r[6] = (u8)len; r[7] = ftype(w, type); V_COPY(r + 8, name, len);
}
#define NEED(len) ((8u + (len) + 3u) & ~3u)
int ext2w_dir_init(ext2w_t *w, ext2v_inode_t *dir, u32 parent) {
    u64 blk; int rc = ext2w_block(w, dir, 0, &blk, 0);
    if (rc) return rc;
    u8 *d = bget(w, blk, true);
    if (!d) return broken(w, -EXT2V_ENOMEM);
    rec(w, d, dir->ino, 12, ".", 1, 4); rec(w, d + 12, parent, BS - 12, "..", 2, 4);
    soil(w, blk);
    dir->size = BS;
    return ext2w_put_inode(w, dir);
}
/* The record of name: its block, offset and the record before it in the block (or the same offset). */
static int find(ext2w_t *w, const ext2v_inode_t *dir, const char *name, u32 len, u64 *blk, u32 *off, u32 *prev) {
    for (u64 l = 0; l < dir->size / BS; l++) {
        int rc = ext2v_bmap(w->v, dir, l, blk);
        if (rc) return rc;
        if (!*blk) continue;
        const u8 *d = bget(w, *blk, false);
        if (!d) return -EXT2V_EIO;
        for (u32 o = 0, p = 0; o + 8 <= BS;) {
            u32 rl = g16(d + o + 4), nl = d[o + 6];
            if (rl < 8 || (rl & 3) || o + rl > BS || 8 + nl > rl) return -EXT2V_EIO;
            if (g32(d + o) && nl == len) { u32 k = 0; while (k < len && d[o + 8 + k] == (u8)name[k]) k++; if (k == len) { *off = o; *prev = p; return 0; } }
            p = o; o += rl;
        }
    }
    return -EXT2V_ENOENT;
}
/* A folder that is changed is a plain list from then on: the index (dir_index) is not kept up. */
static int plain(ext2w_t *w, ext2v_inode_t *dir) {
    if (!(dir->flags & INDEX_FL)) return 0;
    dir->flags &= ~INDEX_FL;
    return ext2w_put_inode(w, dir);
}
int ext2w_dir_add(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len, u32 ino, u8 type) {
    if (!w->ok) return -EXT2W_EROFS;
    if (!len || len > 255) return -EXT2V_EINVAL;
    int rc = plain(w, dir);
    if (rc) return rc;
    u32 need = NEED(len); u64 blk, n = dir->size / BS;
    for (u64 k = 0; k < n; k++) {                            /* the last block first: that is where room is */
        if ((rc = ext2v_bmap(w->v, dir, n - 1 - k, &blk))) return rc;
        if (!blk) continue;
        u8 *d = bget(w, blk, false);
        if (!d) return -EXT2V_EIO;
        for (u32 o = 0; o + 8 <= BS;) {
            u32 rl = g16(d + o + 4), nl = d[o + 6], used = g32(d + o) ? NEED(nl) : 0;
            if (rl < 8 || (rl & 3) || o + rl > BS || 8 + nl > rl) return -EXT2V_EIO;
            if (rl >= used + need) {
                if (used) p16(d + o + 4, used);
                rec(w, d + o + used, ino, rl - used, name, len, type);
                soil(w, blk);
                return 0;
            }
            o += rl;
        }
    }
    if ((rc = ext2w_block(w, dir, n, &blk, 0))) return rc;
    u8 *d = bget(w, blk, true);
    if (!d) return broken(w, -EXT2V_ENOMEM);
    rec(w, d, ino, BS, name, len, type);
    soil(w, blk);
    dir->size += BS;
    return ext2w_put_inode(w, dir);
}
int ext2w_dir_del(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len) {
    if (!w->ok) return -EXT2W_EROFS;
    u64 blk; u32 o, p;
    int rc = find(w, dir, name, len, &blk, &o, &p);
    if (rc || (rc = plain(w, dir))) return rc;
    u8 *d = bget(w, blk, false);
    if (!d) return -EXT2V_EIO;
    if (p != o) p16(d + p + 4, g16(d + p + 4) + g16(d + o + 4));
    p32(d + o, 0);
    soil(w, blk);
    return 0;
}
int ext2w_dir_set(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len, u32 ino, u8 type) {
    if (!w->ok) return -EXT2W_EROFS;
    u64 blk; u32 o, p;
    int rc = find(w, dir, name, len, &blk, &o, &p);
    if (rc) return rc;
    u8 *d = bget(w, blk, false);
    if (!d) return -EXT2V_EIO;
    p32(d + o, ino); d[o + 7] = ftype(w, type);
    soil(w, blk);
    return 0;
}
int ext2w_lookup(ext2w_t *w, const ext2v_inode_t *dir, const char *name, u32 len, u32 *ino) {
    if ((dir->mode & 0170000) != 0040000) return -EXT2V_ENOTDIR;
    if (w->v->bs != BS) return ext2v_lookup(w->v, dir, name, len, ino);
    u64 blk; u32 o, p;
    int rc = find(w, dir, name, len, &blk, &o, &p);
    if (rc) return rc;
    const u8 *d = bget(w, blk, false);
    if (!d) return -EXT2V_EIO;
    *ino = g32(d + o);
    return 0;
}
int ext2w_dir_seek(ext2w_t *w, const ext2v_inode_t *dir, u64 *cookie) {
    u32 at = (u32)(*cookie % BS), o = 0; u64 blk;
    if (!at || *cookie >= dir->size) return 0;
    int rc = ext2v_bmap(w->v, dir, *cookie / BS, &blk);
    if (rc || !blk) return rc;
    const u8 *d = bget(w, blk, false);
    if (!d) return -EXT2V_EIO;
    while (o < at) { u32 rl = g16(d + o + 4); if (rl < 8 || o + rl > BS) return -EXT2V_EIO; o += rl; }
    *cookie += o - at;
    return 0;
}
int ext2w_dir_empty(ext2w_t *w, const ext2v_inode_t *dir) {
    u64 c = 0; char nm[256]; u32 i; u8 t; int rc;
    while ((rc = ext2v_readdir(w->v, dir, &c, nm, &i, &t)) == 1)
        if (!(nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2])))) return 0;
    return rc ? rc : 1;
}

/* ── the journal ──────────────────────────────────────────────────────────── */
/* Header: magic, seq, checksum of list and blocks, own checksum, count, orphan count, orphans. */
static u64 sum(u64 h, const u8 *p, u32 n) { for (u32 i = 0; i + 8 <= n; i += 8) { h ^= g64(p + i); h *= 0x100000001B3ULL; h ^= h >> 29; } return h; }
static u64 own_sum(u8 *h) { u64 keep = g64(h + 24); p64(h + 24, 0); u64 s = sum(0x5bd1e995, h, BS); p64(h + 24, keep); return s; }
static int jput(ext2w_t *w, u32 i, const u8 *d) { return w->wr(w->ctx, (u64)w->jmap[i] * BS, BS, d); }
/* The journal's blocks from 2 on, in order: those that lie next to each other go
 * to the disk in one write. */
#define JRUN 16u
typedef struct { u8 *d; u32 at, n; } jrun_t;
static int jrun_out(ext2w_t *w, jrun_t *r) {
    int rc = r->n ? w->wr(w->ctx, (u64)w->jmap[r->at] * BS, r->n * BS, r->d) : 0;
    r->at += r->n; r->n = 0;
    return rc;
}
static int jrun_add(ext2w_t *w, jrun_t *r, const u8 *d) {
    int rc = r->n == JRUN || (r->n && w->jmap[r->at + r->n] != w->jmap[r->at] + r->n) ? jrun_out(w, r) : 0;
    V_COPY(r->d + r->n++ * BS, d, BS);
    return rc;
}
static int jget(ext2w_t *w, u32 i, u8 *d) { return w->rd(w->ctx, (u64)w->jmap[i] * BS, BS, d); }

int ext2w_commit(ext2w_t *w, const u32 *orphans, u32 n) {
    if (!w->ok) return -EXT2W_EROFS;
    if (!w->ndirty) return w->fl(w->ctx) ? broken(w, -EXT2V_EIO) : 0;
    u32 lists = (w->ndirty + PPB - 1) / PPB;
    if (2 + lists + w->ndirty > w->njmap) return broken(w, -EXT2W_ENOSPC);
    if (n > EXT2W_ORPHANS) n = EXT2W_ORPHANS;
    u8 *t = (u8 *)V_ALLOC(BS); jrun_t r = { (u8 *)V_ALLOC(JRUN * BS), 2, 0 };
    if (!t || !r.d) { if (t) V_FREE(t); if (r.d) V_FREE(r.d); return -EXT2V_ENOMEM; }
    int rc = 0; u64 h = w->seq + 1;
    buf_t *b = w->dirty;
    for (u32 l = 0; l < lists && !rc; l++) {
        V_ZERO(t, BS);
        for (u32 k = 0; k < PPB && b; k++, b = b->dnext) p32(t + k * 4, (u32)b->blk);
        h = sum(h, t, BS); rc = jrun_add(w, &r, t);
    }
    for (b = w->dirty; b && !rc; b = b->dnext) { h = sum(h, b->d, BS); rc = jrun_add(w, &r, b->d); }
    if (!rc) rc = jrun_out(w, &r);
    V_FREE(r.d);
    if (!rc) rc = w->fl(w->ctx);
    if (!rc) {
        V_ZERO(t, BS);
        p64(t, MAGIC); p64(t + 8, w->seq + 1); p64(t + 16, h); p32(t + 32, w->ndirty); p32(t + 36, n);
        for (u32 k = 0; k < n; k++) p32(t + 40 + k * 4, orphans[k]);
        p64(t + 24, own_sum(t));
        rc = jput(w, (u32)((w->seq + 1) & 1), t);
    }
    if (!rc) rc = w->fl(w->ctx);
    V_FREE(t);
    for (b = w->dirty; b && !rc; b = b->dnext) rc = w->wr(w->ctx, b->blk * BS, BS, b->d);
    if (!rc) rc = w->fl(w->ctx);
    if (rc) return broken(w, -EXT2V_EIO);
    w->seq++;
    while ((b = w->dirty)) { w->dirty = b->dnext; b->dnext = 0; b->dirty = false; w->ndirty--; w->nclean++; }
    if (w->any_held) { V_ZERO(w->held, (u32)(w->v->blocks / 8 + 1)); w->any_held = false; }
    return 0;
}
int ext2w_rest(ext2w_t *w) {
    int rc = ext2w_commit(w, 0, 0);
    u8 *t = rc ? 0 : (u8 *)V_ALLOC(BS);
    if (!t) return rc ? rc : -EXT2V_ENOMEM;
    V_ZERO(t, BS);
    p64(t, MAGIC); p64(t + 8, w->seq + 1); p64(t + 24, own_sum(t));
    rc = jput(w, (u32)((w->seq + 1) & 1), t) || w->fl(w->ctx) ? broken(w, -EXT2V_EIO) : 0;
    if (!rc) w->seq++;
    V_FREE(t);
    return rc;
}
/* The newest header into hd; its commit is carried out if the journal still has it. */
static int replay(ext2w_t *w, u8 *hd, bool *found) {
    u8 *t = (u8 *)V_ALLOC(BS), *l = (u8 *)V_ALLOC(BS); int rc = t && l ? 0 : -EXT2V_ENOMEM;
    *found = false;
    for (u32 k = 0; k < 2 && !rc; k++) {
        if ((rc = jget(w, k, t))) break;
        if (g64(t) != MAGIC || own_sum(t) != g64(t + 24) || (*found && g64(t + 8) < g64(hd + 8))) continue;
        V_COPY(hd, t, BS); *found = true;
    }
    if (!rc && *found) {
        w->seq = g64(hd + 8);
        u32 n = g32(hd + 32), lists = (n + PPB - 1) / PPB; u64 h = w->seq;
        bool whole = n && 2ULL + lists + n <= w->njmap;
        for (u32 k = 0; whole && !rc && k < lists + n; k++) { rc = jget(w, 2 + k, t); h = sum(h, t, BS); }
        if (!rc && whole && h == g64(hd + 16)) {
            for (u32 k = 0; !rc && k < n; k++) {
                if (!(k % PPB)) rc = jget(w, 2 + k / PPB, l);
                u32 to = g32(l + k % PPB * 4);
                if (!rc && to >= w->v->blocks) rc = -EXT2V_EIO;
                if (!rc) rc = jget(w, 2 + lists + k, t);
                if (!rc) rc = w->wr(w->ctx, (u64)to * BS, BS, t);
            }
            if (!rc) rc = w->fl(w->ctx);
        }
    }
    if (t) V_FREE(t);
    if (l) V_FREE(l);
    return rc;
}
static void empty(ext2w_t *w) {
    for (u32 i = 0; i < BUCKETS; i++) while (w->hash[i]) { buf_t *b = w->hash[i]; w->hash[i] = b->next; let_go(b); }
    w->dirty = 0; w->ndirty = w->nclean = 0;
}
void ext2w_close(ext2w_t *w) {
    if (!w) return;
    empty(w);
    if (w->v) ext2v_close(w->v);
    if (w->held) V_FREE(w->held);
    if (w->jmap) V_FREE(w->jmap);
    V_FREE(w);
}
/* Make it writable, if it can be: 4 KiB blocks, no features unknown here, a journal. */
static int ready(ext2w_t *w, u32 now) {
    u8 sb[1024]; ext2v_inode_t root, j; u32 ino; int rc;
    if (w->rd(w->ctx, 0, BS, w->held)) return -EXT2V_EIO;       /* held: only borrowed here */
    V_COPY(sb, w->held + SB_OFF, sizeof sb); V_ZERO(w->held, BS);
    w->first = g32(sb + 20); w->bpg = g32(sb + 32); w->next_blk = w->first;
    w->first_ino = g32(sb + 76) ? g32(sb + 84) : 11; w->nfree = g32(sb + 12);
    if ((g32(sb + 100) & ~3u) || (g32(sb + 92) & 4u) || w->first) return -EXT2W_EROFS;       /* read-only features past sparse_super and large_file; an ext3 journal */
    if ((rc = ext2v_inode(w->v, EXT2V_ROOT, &root)) || (rc = ext2v_lookup(w->v, &root, EXT2W_JOURNAL, sizeof EXT2W_JOURNAL - 1, &ino)) || (rc = ext2v_inode(w->v, ino, &j))) return rc;
    w->njmap = (u32)(j.size / BS);
    if ((j.mode & 0170000) != 0100000 || w->njmap < 64 || w->njmap > 65536) return -EXT2W_EROFS;
    if (!(w->jmap = (u32 *)V_ALLOC(w->njmap * 4))) return -EXT2V_ENOMEM;
    for (u32 i = 0; i < w->njmap; i++) { u64 b; if ((rc = ext2v_bmap(w->v, &j, i, &b))) return rc; if (!b) return -EXT2W_EROFS; w->jmap[i] = (u32)b; }
    u8 *hd = (u8 *)V_ALLOC(BS); bool found;
    if (!hd) return -EXT2V_ENOMEM;
    rc = replay(w, hd, &found);
    empty(w);                                                  /* what was read before is old */
    if (!rc) {
        u8 *s = bget(w, 0, false);
        if (!s) rc = -EXT2V_EIO; else w->nfree = g32(s + SB_OFF + 12);
        w->ok = !rc;
        u32 n = found ? g32(hd + 36) : 0;
        for (u32 k = 0; !rc && k < n && k < EXT2W_ORPHANS; k++) {       /* open when the power went */
            ext2v_inode_t o;
            if (!(rc = ext2v_inode(w->v, g32(hd + 40 + k * 4), &o)) && !o.links && o.mode) rc = ext2w_free_inode(w, &o, now);
        }
        if (!rc && n) rc = ext2w_commit(w, 0, 0);
    }
    V_FREE(hd);
    return rc;
}
int ext2w_open(ext2v_read_fn rd, ext2w_write_fn wr, ext2w_flush_fn fl, void *ctx, u32 now, ext2w_t **out, char label[17]) {
    ext2w_t *w = (ext2w_t *)V_ALLOC(sizeof *w);
    *out = 0;
    if (!w) return -EXT2V_ENOMEM;
    V_ZERO(w, sizeof *w);
    w->rd = rd; w->wr = wr; w->fl = fl; w->ctx = ctx;
    int rc = ext2v_open(vol_rd, w, &w->v, label);
    if (rc) { w->v = 0; ext2w_close(w); return rc; }
    if (w->v->bs == BS) {
        w->held = (u8 *)V_ALLOC((u32)(w->v->blocks / 8 + 1 > BS ? w->v->blocks / 8 + 1 : BS));
        if (w->held) { V_ZERO(w->held, (u32)(w->v->blocks / 8 + 1)); rc = ready(w, now); if (rc) w->ok = false; }
    }
    *out = w;
    return 0;
}
ext2v_t *ext2w_volume(ext2w_t *w) { return w->v; }
bool ext2w_writable(const ext2w_t *w) { return w->ok; }
u32  ext2w_pending(const ext2w_t *w) { return w->ndirty; }
u64  ext2w_free_blocks(const ext2w_t *w) { return w->nfree; }
