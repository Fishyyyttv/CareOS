/* kernel/fs/mkfs.c -- ext2 on a disk nothing is on yet.
 *
 * Every place that will be written is looked at first, and so is a sample of all the others:
 * one byte that is not zero, and the disk is left alone. Then a mark goes into sector 1 (ext2
 * leaves it free): should the power go, the next try knows that what it finds is its own.
 * The superblock on the disk has no magic number yet; ext2_reveal() writes it when the files
 * are there too. Until then the disk is, for everybody, one that was never set up. */
#include "kernel.h"
#include "../ext2.h"

#define BS    4096u
#define SPB   (BS / 512u)
#define BPG   (BS * 8u)
static const char MARK[24] = "CareOS is setting up 01";

static bool backup(u32 g) {                                  /* sparse_super: 0, 1 and the powers of 3, 5 and 7 */
    if (g < 2) return true;
    for (u32 b = 3; b < 8; b += 2) { u32 p = b; while (p < g) p *= b; if (p == g) return true; }
    return false;
}
static u32 blocks_in(const mkfs_t *m, u32 g) { u32 left = m->sb.s_blocks_count - g * BPG; return left < BPG ? left : BPG; }
static int get(u32 blk, u32 n, void *b) { return ata_read_sectors(blk * SPB, (u8)(n * SPB), b); }
static int put(u32 blk, const void *b) { return ata_write_sectors(blk * SPB, SPB, b); }
static bool zeros(const u8 *b, u32 n) { const u64 *p = (const u64 *)(const void *)b; for (u32 i = 0; i < n / 8; i++) if (p[i]) return false; return true; }

int mkfs_begin(mkfs_t *m, u32 sectors) {
    kmemset(m, 0, sizeof *m);
    ext2_superblock_t *s = &m->sb;
    u32 blocks = sectors / SPB;
    if (blocks < 2048) return -1;                            /* under 8 MB it is not worth it */
    u32 groups = (blocks + BPG - 1) / BPG;
    u32 ipg = groups <= 8 ? 8192 : groups <= 32 ? 4096 : 2048;
    m->itb = ipg * 128 / BS;
    u32 gdb = (groups * 32 + BS - 1) / BS;
    if (blocks % BPG && blocks % BPG < 1 + gdb + 2 + m->itb + 64) { blocks -= blocks % BPG; groups--; }      /* the last one would hold next to nothing */
    if (!groups) return -1;
    m->ovh = 1 + gdb;                                        /* superblock and descriptors, where a group has them */
    m->gd = (ext2_bgd_t *)kmalloc(gdb * BS); m->buf = (u8 *)kmalloc(16 * BS);
    if (!m->gd || !m->buf) { mkfs_end(m); return -2; }
    kmemset(m->gd, 0, gdb * BS);
    u32 fr = 0;
    s->s_blocks_count = blocks;
    for (u32 g = 0; g < groups; g++) {
        u32 at = g * BPG + (backup(g) ? m->ovh : 0);
        ext2_bgd_t *d = &m->gd[g];
        d->bg_block_bitmap = at; d->bg_inode_bitmap = at + 1; d->bg_inode_table = at + 2;
        d->bg_free_blocks_count = (u16)(blocks_in(m, g) - (at - g * BPG) - 2 - m->itb - (g ? 0 : 2));      /* 2: the root folder, lost+found */
        d->bg_free_inodes_count = (u16)(ipg - (g ? 0 : 11));
        d->bg_used_dirs_count = g ? 0 : 2;
        fr += d->bg_free_blocks_count;
    }
    s->s_inodes_count = groups * ipg; s->s_free_blocks_count = fr; s->s_free_inodes_count = groups * ipg - 11;
    s->s_log_block_size = s->s_log_frag_size = 2;
    s->s_blocks_per_group = s->s_frags_per_group = BPG; s->s_inodes_per_group = ipg;
    s->s_wtime = s->s_lastcheck = vfs_now(); s->s_max_mnt_count = 0xFFFF; s->s_magic = EXT2_MAGIC; s->s_state = EXT2_VALID_FS; s->s_errors = 1;
    s->s_rev_level = 1; s->s_first_ino = 11; s->s_inode_size = 128;
    s->s_feature_incompat = 2; s->s_feature_ro_compat = 1;   /* types in folders; sparse_super */
    u64 x = ((u64)timer_ms() << 32 ^ s->s_wtime ^ blocks) | 1;
    for (u32 i = 0; i < 16; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; s->s_uuid[i] = (u8)(x >> 24); }
    s->s_uuid[6] = (u8)((s->s_uuid[6] & 15) | 0x40); s->s_uuid[8] = (u8)((s->s_uuid[8] & 63) | 0x80);
    kstrcpy((char *)s->s_volume_name, "CareOS");

    if (get(0, 1, m->buf)) { mkfs_end(m); return -3; }
    m->again = !kmemcmp(m->buf + 512, MARK, sizeof MARK) && zeros(m->buf, 512);
    if (!m->again && !zeros(m->buf, BS)) { mkfs_end(m); return -4; }
    if (m->again && *(u16 *)(void *)(m->buf + 1024 + 56)) { mkfs_end(m); return -4; }      /* a magic number: it is in use */
    return 1;
}
static u32 groups_of(const mkfs_t *m) { return m->sb.s_inodes_count / m->sb.s_inodes_per_group; }

/* Is group g empty? All that will be written; the first 16 MB; elsewhere a block of each MB. */
static int look(mkfs_t *m, u32 g) {
    u32 at = g * BPG, end = at + blocks_in(m, g), full = m->gd[g].bg_inode_table + m->itb + 2;
    if (!g && full < 4096) full = 4096;
    if (full > end) full = end;
    for (u32 b = at; b < end;) {
        u32 n = b < full ? (full - b < 16 ? full - b : 16) : 1;
        if (get(b, n, m->buf)) return -3;
        if (!zeros(m->buf, n * BS)) return -4;
        b += b < full ? n : 256;
    }
    return 0;
}
static void bits(u8 *b, u32 from, u32 to) { for (; from < to; from++) b[from >> 3] |= (u8)(1u << (from & 7)); }
static int entry(u8 *b, u32 at, u32 ino, u32 len, const char *name) {
    ext2_dirent_t *e = (ext2_dirent_t *)(void *)(b + at);
    e->de_inode = ino; e->de_rec_len = (u16)len; e->de_name_len = (u8)kstrlen(name); e->de_file_type = EXT2_FT_DIR;
    kmemcpy(e->de_name, name, e->de_name_len);
    return (int)(at + len);
}
static int make(mkfs_t *m, u32 g) {
    const ext2_bgd_t *d = &m->gd[g];
    u32 at = g * BPG, gdb = m->ovh - 1; u8 *b = m->buf;
    if (backup(g)) {
        if (g) {
            kmemset(b, 0, BS); ext2_superblock_t *s = (ext2_superblock_t *)(void *)b;
            *s = m->sb; s->s_block_group_nr = (u16)g;
            if (put(at, b)) return -3;
        }
        for (u32 i = 0; i < gdb; i++) if (put(at + 1 + i, (const u8 *)m->gd + i * BS)) return -3;
    }
    u32 tab = d->bg_inode_table, used = tab + m->itb + (g ? 0 : 2);
    kmemset(b, 0, BS); bits(b, 0, used - at); bits(b, blocks_in(m, g), BPG);
    if (put(d->bg_block_bitmap, b)) return -3;
    kmemset(b, 0, BS); bits(b, 0, g ? 0 : 11); bits(b, m->sb.s_inodes_per_group, BPG);
    if (put(d->bg_inode_bitmap, b)) return -3;
    if (m->again) { kmemset(b, 0, BS); for (u32 i = 0; i < m->itb; i++) if (put(tab + i, b)) return -3; }      /* else they are zeros: look() saw it */
    if (g) return 0;
    u32 now = m->sb.s_wtime;
    kmemset(b, 0, BS);                                       /* inodes 2 and 11 */
    for (u32 k = 0; k < 2; k++) {
        ext2_inode_t *in = (ext2_inode_t *)(void *)(b + (k ? 10 : 1) * 128);
        in->i_mode = (u16)(EXT2_S_IFDIR | (k ? 0700 : 0755)); in->i_size = BS; in->i_blocks = SPB; in->i_links_count = k ? 2 : 3;
        in->i_atime = in->i_ctime = in->i_mtime = now; in->i_block[0] = tab + m->itb + k;
    }
    if (put(tab, b)) return -3;
    kmemset(b, 0, BS); entry(b, 0, 2, 12, "."); entry(b, 12, 2, 12, ".."); entry(b, 24, 11, BS - 24, "lost+found");
    if (put(tab + m->itb, b)) return -3;
    kmemset(b, 0, BS); entry(b, 0, 11, 12, "."); entry(b, 12, 2, BS - 12, "..");
    return put(tab + m->itb + 1, b) ? -3 : 0;
}

/* One group a step: all are looked at, the mark, all are made. */
int mkfs_step(mkfs_t *m) {
    u32 n = groups_of(m); int rc = 0;
    if (m->step == 0) {
        if (m->again) m->step = 1;
        else { rc = look(m, m->at); if (!rc && ++m->at == n) { m->step = 1; m->at = 0; } }
    } else if (m->step == 1) {
        if (!m->again) { kmemset(m->buf, 0, 512); kmemcpy(m->buf, MARK, sizeof MARK); if (ata_write_sectors(1, 1, m->buf) || ata_flush()) rc = -3; }
        m->step = 2;
    } else { rc = make(m, m->at); if (!rc && ++m->at == n) return 0; }
    return rc ? rc : 1;
}
u32 mkfs_percent(const mkfs_t *m) { u32 n = groups_of(m); return n ? (m->step == 2 ? 50 + m->at * 50 / n : m->step ? 50 : m->at * 50 / n) : 0; }
void mkfs_end(mkfs_t *m) { if (m->gd) kfree(m->gd); if (m->buf) kfree(m->buf); m->gd = 0; m->buf = 0; }
