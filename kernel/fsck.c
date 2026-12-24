/* =============================================================================
 * CareOS - kernel/fsck.c
 * ext2 consistency checker and repairer.
 *
 * Passes (modelled on e2fsck):
 *   0  superblock and group descriptor sanity
 *   1  every allocated inode: mode, block map (range, duplicates, metadata
 *      conflicts), i_blocks
 *   2  every directory: record structure, entries -> in-use inodes, file
 *      types, ".", "..", link counting, subdirectory parents
 *   3  connectivity: unreferenced inodes and unreachable directories are
 *      reconnected under /lost+found as "#<inode>"
 *   4  inode link counts
 *   5  block/inode bitmaps, per-group and global free counts
 * In repair mode the whole run repeats until a scan changes nothing, so the
 * last scan doubles as verification. The checker touches the disk only through
 * ata_*; reconnecting goes through ext2_link() so the journal is respected.
 * ============================================================================= */
#include "kernel.h"
#include "ext2.h"
#include "fsck.h"

#define IF_ALLOC   0x01   /* allocated in the inode bitmap                */
#define IF_INUSE   0x02   /* valid, live inode                            */
#define IF_DIR     0x04
#define IF_REACHED 0x08
#define IF_FIXDIR  0x10   /* directory already visited by pass 2          */

typedef struct {
    ext2_superblock_t sb;
    u32 bs, spb, ipg, bpg, groups, isz, ipb, itb, gdt_blocks, rsv_gdt;
    u32 nblocks, ninodes, first_data, first_ino;
    bool filetype;
    ext2_bgd_t *gd; u32 gd_blocks;
    u8  *used;                 /* blocks claimed (metadata + files)        */
    u8  *iflag;
    u16 *imode, *ilinks, *lcount;
    u32 *aparent, *dotdot;
    u8  *ibuf; u32 ibuf_blk;   /* one-block inode table cache              */
    u8  *scratch;
    u32 flags;
    fsck_out_fn out;
    fsck_report_t *rep;
    u32 scan_errors, scan_fixed;
    bool changed, repair;
    u32 lf;
} ctx_t;

/* ── raw disk access ──────────────────────────────────────────────────────── */
static int rd(ctx_t *c, u32 blk, void *buf) {
    u32 lba = blk * c->spb, left = c->spb;
    u8 *p = (u8*)buf;
    while (left) {
        u32 n = left > 255 ? 255 : left;
        if (ata_read_sectors(lba, (u8)n, p) != 0) return -1;
        lba += n; left -= n; p += n * 512;
    }
    return 0;
}
static int wr(ctx_t *c, u32 blk, const void *buf) {
    ext2_forget(blk);
    u32 lba = blk * c->spb, left = c->spb;
    const u8 *p = (const u8*)buf;
    while (left) {
        u32 n = left > 255 ? 255 : left;
        if (ata_write_sectors(lba, (u8)n, p) != 0) return -1;
        lba += n; left -= n; p += n * 512;
    }
    return 0;
}

static void say(ctx_t *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(ctx_t *c, const char *fmt, ...) {
    if (!c->out) return;
    char line[160];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    extern int kfmt_vformat(char *, size_t, const char *, __builtin_va_list);
    kfmt_vformat(line, sizeof line, fmt, ap);
    __builtin_va_end(ap);
    c->out(line);
}

#define PROBLEM(c, ...) do { (c)->scan_errors++; say((c), __VA_ARGS__); } while (0)
static void fixed(ctx_t *c, const char *what) {
    c->scan_fixed++; c->changed = true;
    say(c, "    fixed: %s", what);
}

/* ── inode access (one-block cache) ──────────────────────────────────────── */
static bool inode_loc(ctx_t *c, u32 ino, u32 *blk, u32 *off) {
    if (ino == 0 || ino > c->ninodes) return false;
    u32 g = (ino - 1) / c->ipg, idx = (ino - 1) % c->ipg;
    if (g >= c->groups) return false;
    u32 tbl = c->gd[g].bg_inode_table;
    if (tbl == 0 || tbl >= c->nblocks) return false;
    *blk = tbl + idx / c->ipb;
    *off = (idx % c->ipb) * c->isz;
    return *blk < c->nblocks;
}
static int rd_inode(ctx_t *c, u32 ino, ext2_inode_t *out) {
    u32 blk, off;
    if (!inode_loc(c, ino, &blk, &off)) return -1;
    if (c->ibuf_blk != blk) {
        if (rd(c, blk, c->ibuf) != 0) return -2;
        c->ibuf_blk = blk;
    }
    kmemcpy(out, c->ibuf + off, sizeof(*out));
    return 0;
}
static int wr_inode(ctx_t *c, u32 ino, const ext2_inode_t *in) {
    u32 blk, off;
    if (!inode_loc(c, ino, &blk, &off)) return -1;
    if (c->ibuf_blk != blk) {
        if (rd(c, blk, c->ibuf) != 0) return -2;
        c->ibuf_blk = blk;
    }
    kmemcpy(c->ibuf + off, in, sizeof(*in));
    return wr(c, blk, c->ibuf);
}
static void ic_invalidate(ctx_t *c) { c->ibuf_blk = 0xFFFFFFFFu; }

/* ── bit helpers ──────────────────────────────────────────────────────────── */
static inline bool bt(const u8 *m, u32 i) { return (m[i >> 3] >> (i & 7)) & 1; }
static inline void bs_(u8 *m, u32 i) { m[i >> 3] |= (u8)(1u << (i & 7)); }

static bool in_blocks(ctx_t *c, u32 b) { return b >= c->first_data && b < c->nblocks; }

/* Claim a block for `owner` (0 = metadata). Returns 0 ok, 1 already claimed,
 * -1 out of range. */
static int claim(ctx_t *c, u32 b) {
    if (!in_blocks(c, b)) return -1;
    u32 i = b - c->first_data;
    if (bt(c->used, i)) return 1;
    bs_(c->used, i);
    return 0;
}

static bool group_has_backup(ctx_t *c, u32 g) {
    if (g == 0) return true;
    if (!(c->sb.s_feature_ro_compat & 1u)) return true;     /* no sparse_super */
    if (g == 1) return true;
    for (u32 b = 3; b <= 7; b += 2) {
        u32 x = b;
        while (x < g) x *= b;
        if (x == g) return true;
    }
    return false;
}

/* ── pass 0: superblock / descriptors ─────────────────────────────────────── */
static int pass0(ctx_t *c) {
    ext2_superblock_t *s = &c->sb;
    if (ata_read_sectors(2, 2, s) != 0) { say(c, "cannot read superblock"); return -1; }
    if (s->s_magic != EXT2_MAGIC) { say(c, "bad superblock magic"); return -1; }
    if (s->s_log_block_size > 2 || s->s_blocks_per_group == 0 || s->s_inodes_per_group == 0 ||
        s->s_blocks_count == 0 || s->s_inodes_count == 0) {
        say(c, "superblock geometry is nonsense"); return -1;
    }
    c->bs = 1024u << s->s_log_block_size;
    c->spb = c->bs / 512;
    c->ipg = s->s_inodes_per_group; c->bpg = s->s_blocks_per_group;
    c->nblocks = s->s_blocks_count; c->ninodes = s->s_inodes_count;
    c->first_data = s->s_first_data_block;
    c->isz = s->s_rev_level >= 1 && s->s_inode_size ? s->s_inode_size : 128;
    c->first_ino = s->s_rev_level >= 1 && s->s_first_ino ? s->s_first_ino : 11;
    c->filetype = (s->s_feature_incompat & 2u) != 0;
    if (c->isz < 128 || c->isz > c->bs || (c->isz & (c->isz - 1))) { say(c, "bad inode size"); return -1; }
    c->ipb = c->bs / c->isz;
    c->groups = (c->nblocks - c->first_data + c->bpg - 1) / c->bpg;
    if ((u64)c->groups * c->ipg != c->ninodes) {
        PROBLEM(c, "inode count %u != groups*inodes_per_group", c->ninodes);
        return -1;
    }
    c->itb = (c->ipg * c->isz + c->bs - 1) / c->bs;
    c->gdt_blocks = (c->groups * 32u + c->bs - 1) / c->bs;
    c->rsv_gdt = (u32)s->_pad[2] | ((u32)s->_pad[3] << 8);
    if (s->s_feature_incompat & ~(2u | 4u)) say(c, "note: unknown incompat features 0x%x", s->s_feature_incompat);

    c->gd_blocks = c->gdt_blocks;
    c->gd = (ext2_bgd_t*)kmalloc(c->gd_blocks * c->bs);
    if (!c->gd) { say(c, "out of memory"); return -1; }
    for (u32 i = 0; i < c->gd_blocks; i++)
        if (rd(c, c->first_data + 1 + i, (u8*)c->gd + i * c->bs) != 0) { say(c, "cannot read group descriptors"); return -1; }

    for (u32 g = 0; g < c->groups; g++) {
        ext2_bgd_t *d = &c->gd[g];
        u32 lo = c->first_data + g * c->bpg;
        bool ok = in_blocks(c, d->bg_block_bitmap) && in_blocks(c, d->bg_inode_bitmap) &&
                  in_blocks(c, d->bg_inode_table) && d->bg_inode_table + c->itb <= c->nblocks;
        (void)lo;
        if (!ok) { PROBLEM(c, "group %u: descriptor points outside the filesystem", g); return -1; }
    }
    return 0;
}

/* ── metadata block map ───────────────────────────────────────────────────── */
static void mark_metadata(ctx_t *c) {
    for (u32 g = 0; g < c->groups; g++) {
        u32 base = c->first_data + g * c->bpg;
        if (group_has_backup(c, g))
            for (u32 b = base; b < base + 1 + c->gdt_blocks + c->rsv_gdt && b < c->nblocks; b++) claim(c, b);
        claim(c, c->gd[g].bg_block_bitmap);
        claim(c, c->gd[g].bg_inode_bitmap);
        for (u32 b = 0; b < c->itb; b++) claim(c, c->gd[g].bg_inode_table + b);
    }
}

/* ── pass 1: inode block maps ─────────────────────────────────────────────── */
typedef struct { u32 nblk; bool bad_dirty; } walk_t;

static void walk_ind(ctx_t *c, u32 ino, u32 blk, u32 depth, walk_t *w) {
    u32 *tbl = (u32*)kmalloc(c->bs);
    if (!tbl) return;
    if (rd(c, blk, tbl) != 0) { kfree(tbl); return; }
    bool dirty = false;
    for (u32 i = 0; i < c->bs / 4; i++) {
        u32 b = tbl[i];
        if (!b) continue;
        int r = claim(c, b);
        if (r < 0) {
            PROBLEM(c, "inode %u: block pointer %u out of range", ino, b);
            if (c->repair) { tbl[i] = 0; dirty = true; fixed(c, "cleared pointer"); }
            continue;
        }
        if (r == 1) PROBLEM(c, "inode %u: block %u claimed twice (cross-linked or metadata)", ino, b);
        w->nblk++;
        if (depth > 1) walk_ind(c, ino, b, depth - 1, w);
    }
    if (dirty) wr(c, blk, tbl);
    kfree(tbl);
}

static void check_inode_blocks(ctx_t *c, u32 ino, ext2_inode_t *in) {
    u32 type = in->i_mode & 0xF000u;
    if (type == 0x2000u || type == 0x6000u || type == 0x1000u || type == 0xC000u) return;
    if (type == 0xA000u && in->i_size < 60 && in->i_blocks == 0) return;   /* fast symlink */
    walk_t w = {0, false};
    bool dirty = false;
    for (u32 i = 0; i < 15; i++) {
        u32 b = in->i_block[i];
        if (!b) continue;
        int r = claim(c, b);
        if (r < 0) {
            PROBLEM(c, "inode %u: block pointer %u out of range", ino, b);
            if (c->repair) { in->i_block[i] = 0; dirty = true; fixed(c, "cleared pointer"); }
            continue;
        }
        if (r == 1) PROBLEM(c, "inode %u: block %u claimed twice (cross-linked or metadata)", ino, b);
        w.nblk++;
        if (i >= 12) walk_ind(c, ino, b, i - 11, &w);
    }
    if (in->i_file_acl) {
        int r = claim(c, in->i_file_acl);
        if (r == 0) w.nblk++;
    }
    u32 want = w.nblk * c->spb;
    if (in->i_blocks != want) {
        PROBLEM(c, "inode %u: i_blocks is %u, counted %u", ino, in->i_blocks, want);
        if (c->repair) { in->i_blocks = want; dirty = true; fixed(c, "i_blocks"); }
    }
    if (dirty) wr_inode(c, ino, in);
    c->rep->blocks_used += w.nblk;
}

static int pass1(ctx_t *c) {
    u8 *bm = (u8*)kmalloc(c->bs);
    if (!bm) return -1;
    for (u32 g = 0; g < c->groups; g++) {
        if (rd(c, c->gd[g].bg_inode_bitmap, bm) != 0) { kfree(bm); return -1; }
        for (u32 i = 0; i < c->ipg; i++) {
            u32 ino = g * c->ipg + i + 1;
            if (!bt(bm, i)) continue;
            c->iflag[ino] |= IF_ALLOC;
            ext2_inode_t in;
            if (rd_inode(c, ino, &in) != 0) { PROBLEM(c, "inode %u unreadable", ino); continue; }
            if (ino < c->first_ino && ino != EXT2_ROOT_INODE) {
                c->iflag[ino] |= IF_INUSE;     /* reserved: bad-blocks, resize, ... */
                c->lcount[ino] = 0xFFFF;       /* exempt from link/orphan checks */
                continue;
            }
            u32 type = in.i_mode & 0xF000u;
            bool okmode = type == 0x8000u || type == 0x4000u || type == 0xA000u ||
                          type == 0x2000u || type == 0x6000u || type == 0x1000u || type == 0xC000u;
            if (!okmode || (in.i_dtime && in.i_links_count == 0)) {
                if (okmode || in.i_mode) /* deleted-but-still-allocated or garbage */
                    say(c, "  inode %u: deleted or invalid (mode %o), will be freed", ino, in.i_mode);
                continue;
            }
            c->iflag[ino] |= IF_INUSE;
            c->imode[ino] = in.i_mode; c->ilinks[ino] = in.i_links_count;
            c->rep->inodes_used++;
            if (type == 0x4000u) { c->iflag[ino] |= IF_DIR; c->rep->dirs++; }
            else if (type == 0x8000u) c->rep->files++;
            check_inode_blocks(c, ino, &in);
        }
    }
    kfree(bm);
    if (!(c->iflag[EXT2_ROOT_INODE] & IF_INUSE) || !(c->iflag[EXT2_ROOT_INODE] & IF_DIR)) {
        say(c, "root inode is missing or not a directory"); return -1;
    }
    return 0;
}

/* ── pass 2: directories ──────────────────────────────────────────────────── */
static u32 bmap(ctx_t *c, const ext2_inode_t *in, u32 lbn) {
    u32 ptrs = c->bs / 4;
    if (lbn < 12) return in->i_block[lbn];
    lbn -= 12;
    u32 depth, root;
    if (lbn < ptrs) { depth = 1; root = in->i_block[12]; }
    else if (lbn - ptrs < ptrs * ptrs) { depth = 2; root = in->i_block[13]; lbn -= ptrs; }
    else { lbn -= ptrs + ptrs * ptrs; depth = 3; root = in->i_block[14]; }
    u32 cur = root;
    u32 *tbl = (u32*)kmalloc(c->bs);
    if (!tbl) return 0;
    for (u32 lvl = depth; lvl > 0 && cur; lvl--) {
        u32 span = 1;
        for (u32 k = 1; k < lvl; k++) span *= ptrs;
        if (!in_blocks(c, cur) || rd(c, cur, tbl) != 0) { cur = 0; break; }
        cur = tbl[(lbn / span) % ptrs];
    }
    kfree(tbl);
    return in_blocks(c, cur) ? cur : 0;
}

static u8 want_ftype(u16 mode) {
    switch (mode & 0xF000u) {
    case 0x8000u: return 1; case 0x4000u: return 2; case 0x2000u: return 3;
    case 0x6000u: return 4; case 0x1000u: return 5; case 0xC000u: return 6;
    case 0xA000u: return 7; default: return 0;
    }
}

static void pass2_dir(ctx_t *c, u32 dino) {
    ext2_inode_t in;
    if (rd_inode(c, dino, &in) != 0) return;
    u8 *buf = (u8*)kmalloc(c->bs);
    if (!buf) return;
    u32 nblk = (in.i_size + c->bs - 1) / c->bs;
    if (nblk == 0) { PROBLEM(c, "directory %u has no blocks", dino); kfree(buf); return; }
    for (u32 lb = 0; lb < nblk; lb++) {
        u32 phys = bmap(c, &in, lb);
        if (!phys) { PROBLEM(c, "directory %u: hole at block %u", dino, lb); continue; }
        if (rd(c, phys, buf) != 0) continue;
        bool dirty = false;
        u32 pos = 0, prev = 0xFFFFFFFFu, idx = 0;
        while (pos < c->bs) {
            ext2_dirent_t *de = (ext2_dirent_t*)(buf + pos);
            u32 rl = de->de_rec_len;
            if (rl < 8 || (rl & 3) || pos + rl > c->bs || 8u + de->de_name_len > rl) {
                PROBLEM(c, "directory %u block %u: corrupt entry at offset %u", dino, lb, pos);
                if (c->repair) {
                    if (prev == 0xFFFFFFFFu) {
                        de->de_inode = 0; de->de_rec_len = (u16)(c->bs - pos); de->de_name_len = 0; de->de_file_type = 0;
                    } else {
                        ext2_dirent_t *p = (ext2_dirent_t*)(buf + prev);
                        p->de_rec_len = (u16)(c->bs - prev);
                    }
                    dirty = true; fixed(c, "truncated directory block at corrupt entry");
                }
                break;
            }
            if (de->de_inode) {
                u32 ci = de->de_inode;
                bool dot = de->de_name_len == 1 && de->de_name[0] == '.';
                bool dotdot = de->de_name_len == 2 && de->de_name[0] == '.' && de->de_name[1] == '.';
                bool clear = false;
                if (ci > c->ninodes || !(c->iflag[ci] & IF_INUSE)) {
                    PROBLEM(c, "directory %u: entry (%.*s) -> unused inode %u", dino,
                            (int)de->de_name_len, de->de_name, ci);
                    clear = true;
                } else if (dot && lb == 0 && idx == 0 && ci != dino) {
                    PROBLEM(c, "directory %u: '.' points to %u", dino, ci);
                    if (c->repair) { de->de_inode = dino; ci = dino; dirty = true; fixed(c, "'.' entry"); }
                } else if (!dot && !dotdot && (c->iflag[ci] & IF_DIR)) {
                    if (c->aparent[ci]) {
                        PROBLEM(c, "directory %u: second link to directory %u", dino, ci);
                        clear = true;
                    } else c->aparent[ci] = dino;
                }
                if (!clear && !dot && !dotdot && ci == dino) { /* entry loops to itself */ }
                if (clear) {
                    if (c->repair) { de->de_inode = 0; dirty = true; fixed(c, "cleared entry"); }
                } else {
                    c->lcount[ci] = c->lcount[ci] == 0xFFFF ? 0xFFFF : (u16)(c->lcount[ci] + 1);
                    if (dotdot && lb == 0) c->dotdot[dino] = ci;
                    if (c->filetype && c->repair == false) {
                        if (de->de_file_type != want_ftype(c->imode[ci])) {
                            PROBLEM(c, "directory %u: entry for inode %u has wrong file type", dino, ci);
                        }
                    } else if (c->filetype && de->de_file_type != want_ftype(c->imode[ci])) {
                        PROBLEM(c, "directory %u: entry for inode %u has wrong file type", dino, ci);
                        de->de_file_type = want_ftype(c->imode[ci]); dirty = true; fixed(c, "file type");
                    }
                }
            }
            prev = pos; pos += rl; idx++;
        }
        if (dirty) wr(c, phys, buf);
    }
    kfree(buf);
}

/* ── lost+found ───────────────────────────────────────────────────────────── */
static u32 get_lostfound(ctx_t *c) {
    if (c->lf) return c->lf;
    u32 ino = ext2_lookup(EXT2_ROOT_INODE, "lost+found");
    if (!ino) ino = ext2_mkdir(EXT2_ROOT_INODE, "lost+found");
    c->lf = ino;
    ic_invalidate(c);
    return ino;
}

static bool reconnect(ctx_t *c, u32 ino, bool is_dir) {
    u32 lf = get_lostfound(c);
    if (!lf) { say(c, "    cannot create /lost+found"); return false; }
    char name[24];
    ksprintf(name, "#%u", ino);
    int r = ext2_link(lf, name, ino, is_dir ? EXT2_FT_DIR : EXT2_FT_REG_FILE);
    ic_invalidate(c);
    if (r != 0) { say(c, "    reconnect failed (%d)", r); return false; }
    return true;
}

/* Rewrite ".." of directory `d` to point at `parent`. */
static void set_dotdot(ctx_t *c, u32 d, u32 parent) {
    ext2_inode_t in;
    if (rd_inode(c, d, &in) != 0) return;
    u32 phys = bmap(c, &in, 0);
    u8 *buf = (u8*)kmalloc(c->bs);
    if (!buf) return;
    if (phys && rd(c, phys, buf) == 0) {
        ext2_dirent_t *dd = (ext2_dirent_t*)(buf + 12);
        if (dd->de_name_len == 2 && dd->de_name[0] == '.') { dd->de_inode = parent; wr(c, phys, buf); }
    }
    kfree(buf);
}

/* ── pass 3 / 4 ───────────────────────────────────────────────────────────── */
static void pass3_4(ctx_t *c) {
    /* Reachability of directories from the root. */
    c->iflag[EXT2_ROOT_INODE] |= IF_REACHED;
    c->aparent[EXT2_ROOT_INODE] = EXT2_ROOT_INODE;
    for (u32 d = EXT2_ROOT_INODE; d <= c->ninodes; d++) {
        if (!(c->iflag[d] & IF_DIR) || (c->iflag[d] & IF_REACHED)) continue;
        u32 p = d, steps = 0;
        while (p && !(c->iflag[p] & IF_REACHED) && steps++ < 4096) p = c->aparent[p];
        if (p && (c->iflag[p] & IF_REACHED)) {          /* chain leads to root: mark it */
            for (u32 q = d; q && !(c->iflag[q] & IF_REACHED); q = c->aparent[q]) c->iflag[q] |= IF_REACHED;
            continue;
        }
        PROBLEM(c, "directory %u is not reachable from /", d);
        c->rep->orphans++;
        if (c->repair && reconnect(c, d, true)) {
            c->aparent[d] = c->lf;
            set_dotdot(c, d, c->lf);
            c->iflag[d] |= IF_REACHED;
            fixed(c, "reconnected to /lost+found");
        }
    }
    /* Unreferenced non-directories, link counts, and '..' consistency. */
    for (u32 ino = 1; ino <= c->ninodes; ino++) {
        if (!(c->iflag[ino] & IF_INUSE) || c->lcount[ino] == 0xFFFF) continue;
        bool dir = (c->iflag[ino] & IF_DIR) != 0;
        if (!dir && c->lcount[ino] == 0) {
            ext2_inode_t in; rd_inode(c, ino, &in);
            PROBLEM(c, "inode %u is allocated but not referenced by any directory", ino);
            c->rep->orphans++;
            if (c->repair) {
                if (in.i_size == 0 && in.i_blocks == 0) {
                    in.i_links_count = 0; in.i_dtime = EXT2_DTIME_DELETED; wr_inode(c, ino, &in);
                    c->iflag[ino] &= (u8)~IF_INUSE;
                    fixed(c, "freed empty inode");
                } else if (reconnect(c, ino, false)) {
                    c->lcount[ino] = 1;
                    fixed(c, "reconnected to /lost+found");
                }
            }
            continue;
        }
        if (dir && ino != EXT2_ROOT_INODE && c->aparent[ino] && c->dotdot[ino] != c->aparent[ino]) {
            PROBLEM(c, "directory %u: '..' is %u, should be %u", ino, c->dotdot[ino], c->aparent[ino]);
            if (c->repair) { set_dotdot(c, ino, c->aparent[ino]); fixed(c, "'..' entry"); }
        }
        if (c->ilinks[ino] != c->lcount[ino] && c->lcount[ino] != 0) {
            PROBLEM(c, "inode %u: link count is %u, should be %u", ino, c->ilinks[ino], c->lcount[ino]);
            if (c->repair) {
                ext2_inode_t in;
                if (rd_inode(c, ino, &in) == 0) { in.i_links_count = c->lcount[ino]; wr_inode(c, ino, &in); }
                fixed(c, "link count");
            }
        }
    }
}

/* ── pass 5: bitmaps and counters ─────────────────────────────────────────── */
static void pass5(ctx_t *c) {
    u8 *bm = (u8*)kmalloc(c->bs);
    u8 *want = (u8*)kmalloc(c->bs);
    if (!bm || !want) { if (bm) kfree(bm); if (want) kfree(want); return; }
    u64 tot_fb = 0, tot_fi = 0;
    bool gd_dirty = false;

    for (u32 g = 0; g < c->groups; g++) {
        /* block bitmap */
        u32 base = c->first_data + g * c->bpg;
        u32 span = c->nblocks - base < c->bpg ? c->nblocks - base : c->bpg;
        kmemset(want, 0, c->bs);
        u32 freeb = 0;
        for (u32 i = 0; i < c->bpg; i++) {
            if (i >= span) { bs_(want, i); continue; }       /* padding past the end */
            if (bt(c->used, base + i - c->first_data)) bs_(want, i); else freeb++;
        }
        if (rd(c, c->gd[g].bg_block_bitmap, bm) == 0 && kmemcmp(bm, want, c->bs) != 0) {
            u32 extra = 0, miss = 0;
            for (u32 i = 0; i < span; i++) {
                if (bt(bm, i) && !bt(want, i)) extra++;
                if (!bt(bm, i) && bt(want, i)) miss++;
            }
            PROBLEM(c, "group %u block bitmap: %u marked free but used, %u marked used but free", g, miss, extra);
            if (c->repair) { wr(c, c->gd[g].bg_block_bitmap, want); fixed(c, "block bitmap"); }
        }
        if (c->gd[g].bg_free_blocks_count != freeb) {
            PROBLEM(c, "group %u free blocks %u, counted %u", g, c->gd[g].bg_free_blocks_count, freeb);
            if (c->repair) { c->gd[g].bg_free_blocks_count = (u16)freeb; gd_dirty = true; fixed(c, "group free blocks"); }
        }
        tot_fb += freeb;

        /* inode bitmap */
        kmemset(want, 0, c->bs);
        u32 freei = 0, dirs = 0;
        for (u32 i = 0; i < c->ipg; i++) {
            u32 ino = g * c->ipg + i + 1;
            if (c->iflag[ino] & IF_INUSE) { bs_(want, i); if (c->iflag[ino] & IF_DIR) dirs++; }
            else if (ino < c->first_ino) { bs_(want, i); }    /* reserved */
            else freei++;
        }
        for (u32 i = c->ipg; i < c->bs * 8; i++) bs_(want, i);
        if (rd(c, c->gd[g].bg_inode_bitmap, bm) == 0 && kmemcmp(bm, want, c->bs) != 0) {
            PROBLEM(c, "group %u inode bitmap differs from inode usage", g);
            if (c->repair) { wr(c, c->gd[g].bg_inode_bitmap, want); fixed(c, "inode bitmap"); }
        }
        if (c->gd[g].bg_free_inodes_count != freei) {
            PROBLEM(c, "group %u free inodes %u, counted %u", g, c->gd[g].bg_free_inodes_count, freei);
            if (c->repair) { c->gd[g].bg_free_inodes_count = (u16)freei; gd_dirty = true; fixed(c, "group free inodes"); }
        }
        if (c->gd[g].bg_used_dirs_count != dirs) {
            PROBLEM(c, "group %u directory count %u, counted %u", g, c->gd[g].bg_used_dirs_count, dirs);
            if (c->repair) { c->gd[g].bg_used_dirs_count = (u16)dirs; gd_dirty = true; fixed(c, "group dir count"); }
        }
        tot_fi += freei;
    }
    if (gd_dirty)
        for (u32 i = 0; i < c->gd_blocks; i++) wr(c, c->first_data + 1 + i, (u8*)c->gd + i * c->bs);

    bool sb_dirty = false;
    if (c->sb.s_free_blocks_count != (u32)tot_fb) {
        PROBLEM(c, "superblock free blocks %u, counted %u", c->sb.s_free_blocks_count, (u32)tot_fb);
        if (c->repair) { c->sb.s_free_blocks_count = (u32)tot_fb; sb_dirty = true; fixed(c, "superblock free blocks"); }
    }
    if (c->sb.s_free_inodes_count != (u32)tot_fi) {
        PROBLEM(c, "superblock free inodes %u, counted %u", c->sb.s_free_inodes_count, (u32)tot_fi);
        if (c->repair) { c->sb.s_free_inodes_count = (u32)tot_fi; sb_dirty = true; fixed(c, "superblock free inodes"); }
    }
    if (sb_dirty) ata_write_sectors(2, 2, &c->sb);
    kfree(bm); kfree(want);
}

/* ── driver ───────────────────────────────────────────────────────────────── */
static void free_ctx(ctx_t *c) {
    if (c->gd) kfree(c->gd);
    if (c->used) kfree(c->used);
    if (c->iflag) kfree(c->iflag);
    if (c->imode) kfree(c->imode);
    if (c->ilinks) kfree(c->ilinks);
    if (c->lcount) kfree(c->lcount);
    if (c->aparent) kfree(c->aparent);
    if (c->dotdot) kfree(c->dotdot);
    if (c->ibuf) kfree(c->ibuf);
    c->gd = NULL; c->used = NULL; c->iflag = NULL; c->imode = NULL; c->ilinks = NULL;
    c->lcount = NULL; c->aparent = NULL; c->dotdot = NULL; c->ibuf = NULL;
}

/* One full scan. Returns 0 ok, -1 fatal. */
static int scan(ctx_t *c) {
    c->scan_errors = c->scan_fixed = 0;
    c->changed = false;
    ic_invalidate(c);
    int r = pass0(c);
    if (r != 0) return -1;
    u32 n = c->ninodes + 1;
    c->used   = (u8*)kmalloc((c->nblocks - c->first_data + 7) / 8 + 8);
    c->iflag  = (u8*)kmalloc(n);
    c->imode  = (u16*)kmalloc(n * 2);
    c->ilinks = (u16*)kmalloc(n * 2);
    c->lcount = (u16*)kmalloc(n * 2);
    c->aparent = (u32*)kmalloc(n * 4);
    c->dotdot = (u32*)kmalloc(n * 4);
    c->ibuf   = (u8*)kmalloc(c->bs);
    if (!c->used || !c->iflag || !c->imode || !c->ilinks || !c->lcount || !c->aparent ||
        !c->dotdot || !c->ibuf) { say(c, "out of memory"); return -1; }
    kmemset(c->used, 0, (c->nblocks - c->first_data + 7) / 8 + 8);
    kmemset(c->iflag, 0, n); kmemset(c->imode, 0, n * 2); kmemset(c->ilinks, 0, n * 2);
    kmemset(c->lcount, 0, n * 2); kmemset(c->aparent, 0, n * 4); kmemset(c->dotdot, 0, n * 4);
    c->rep->inodes_used = c->rep->dirs = c->rep->files = c->rep->blocks_used = 0;

    mark_metadata(c);
    if (pass1(c) != 0) return -1;
    for (u32 d = 1; d <= c->ninodes; d++)
        if ((c->iflag[d] & IF_INUSE) && (c->iflag[d] & IF_DIR)) pass2_dir(c, d);
    pass3_4(c);
    pass5(c);
    return 0;
}

int fsck_run(u32 flags, fsck_out_fn out, fsck_report_t *rep) {
    static ctx_t cx;
    ctx_t *c = &cx;
    fsck_report_t dummy;
    if (!rep) rep = &dummy;
    kmemset(rep, 0, sizeof(*rep));
    kmemset(c, 0, sizeof(*c));
    c->flags = flags; c->out = out; c->rep = rep;
    c->repair = (flags & FSCK_REPAIR) != 0;
    c->rep = rep;

    if (!ata_is_present()) { rep->fatal = true; return -1; }
    if (ext2_is_mounted()) ext2_reload();   /* flush in-memory view before reading raw */

    for (u32 attempt = 0; attempt < 4; attempt++) {
        c->lf = 0;
        free_ctx(c);
        say(c, attempt == 0 ? "fsck: pass 1-5 scan%s" : "fsck: verification scan%s #%u",
            c->repair ? " (repair)" : " (read-only)", attempt);
        if (scan(c) != 0) { rep->fatal = true; free_ctx(c); return -1; }
        rep->scans++;
        if (attempt == 0) rep->errors_found = c->scan_errors;
        rep->errors_fixed += c->scan_fixed;
        rep->errors_remaining = c->scan_errors - (c->scan_fixed < c->scan_errors ? c->scan_fixed : c->scan_errors);
        if (c->repair && c->changed) ext2_reload();
        if (!c->repair || !c->changed) {
            /* Last scan made no changes: whatever it found is what remains. */
            rep->errors_remaining = c->scan_errors;
            break;
        }
    }
    free_ctx(c);
    say(c, "fsck: %u inodes (%u dirs, %u files), %u blocks in use", rep->inodes_used, rep->dirs,
        rep->files, rep->blocks_used);
    if (rep->errors_found == 0)
        say(c, "fsck: filesystem is clean");
    else
        say(c, "fsck: %u problem(s) found, %u fixed, %u remaining", rep->errors_found,
            rep->errors_fixed, rep->errors_remaining);
    return rep->errors_remaining ? 1 : 0;
}
