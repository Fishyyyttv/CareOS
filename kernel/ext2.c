/* =============================================================================
 * CareOS - kernel/ext2.c
 * ext2 filesystem driver: mount, inode read, data read, directory lookup,
 * and path resolution.
 * ============================================================================= */
#include "kernel.h"
#include "ext2.h"

static ext2_superblock_t sb;
static u32 block_size;
static u32 sectors_per_block;
static u32 inodes_per_group;
static u32 blocks_per_group;
static u32 num_groups;
static bool ext2_ready = false;

static int write_block(u32 block_num, const void *buf);      /* metadata (journaled) */
static int write_block_raw(u32 block_num, const void *buf);  /* data / journal: never journaled */
static int write_sb(void);
static int journal_replay(void);
static void txn_drop(u32 bn);
static int txn_lookup(u32 bn, void *buf);
static int map_block(ext2_inode_t *ino, u32 logical, bool alloc,
                     u32 *out_phys, bool *dirty);

/* Mount-state bookkeeping for the clean/dirty flag (see ext2_mark_clean). */
static u16  mount_prev_state = EXT2_VALID_FS;
static bool mount_was_clean  = true;
static bool sticky_error     = false;

static int read_sectors(u32 lba, u32 count, void *buf) {
    /* ata_read_sectors takes u8 count — split if > 255 */
    u32 done = 0;
    while (done < count) {
        u32 chunk = count - done;
        if (chunk > 255) chunk = 255;
        if (ata_read_sectors(lba + done, (u8)chunk, (u8*)buf + done * 512) != 0)
            return -1;
        done += chunk;
    }
    return 0;
}

/* What blocks held when last read or written: the driver looks at a few of them (bitmaps,
 * descriptors, inode tables, folders) again and again. Whole pieces of files go past it. */
#define BC_N 1024u
static struct { u32 tag; u8 *d; } s_bc[BC_N];                /* tag: the block's number + 1 */
static void bc_drop(u32 bn) { if (s_bc[bn % BC_N].tag == bn + 1) s_bc[bn % BC_N].tag = 0; }
static void bc_empty(void) { for (u32 i = 0; i < BC_N; i++) s_bc[i].tag = 0; }
static void bc_keep(u32 bn, const void *buf) {
    u32 i = bn % BC_N;
    s_bc[i].tag = 0;
    if (!s_bc[i].d && !(s_bc[i].d = (u8 *)kmalloc(4096))) return;
    kmemcpy(s_bc[i].d, buf, block_size); s_bc[i].tag = bn + 1;
}
void ext2_forget(u32 bn) { bc_drop(bn); }

static int read_block(u32 bn, void *buf) {
    /* Read-your-writes: blocks changed by the open transaction are served
     * from its buffer, not from the (stale) disk copy. */
    if (txn_lookup(bn, buf)) return 0;
    if (s_bc[bn % BC_N].tag == bn + 1) { kmemcpy(buf, s_bc[bn % BC_N].d, block_size); return 0; }
    int r = read_sectors(bn * sectors_per_block, sectors_per_block, buf);
    if (r == 0) bc_keep(bn, buf);
    return r;
}

/* The volume CareOS is preparing has no magic number on the disk before all else is there. */
static bool s_hidden;
static int geometry(void) {
    block_size        = 1024u << sb.s_log_block_size;
    sectors_per_block = block_size / 512;
    inodes_per_group  = sb.s_inodes_per_group;
    blocks_per_group  = sb.s_blocks_per_group;
    if (sb.s_log_block_size > 2 || inodes_per_group == 0 || blocks_per_group == 0) return -3;
    num_groups        = (sb.s_blocks_count + blocks_per_group - 1) / blocks_per_group;
    bc_empty();
    return 0;
}

int ext2_mount(void) {
    /* Superblock at byte offset 1024 = LBA 2 */
    if (read_sectors(2, 2, &sb) != 0) {
        serial_write("[ext2] superblock read failed\n"); return -1;
    }
    if (sb.s_magic != EXT2_MAGIC) {
        serial_write("[ext2] bad magic -- run make format-disk\n"); return -2;
    }
    {   /* The Linux guest disk is read only by the Linux layer, whichever
         * controller it sits on (legacy IDE is not in the block registry
         * that blk_pick_primary filters): never mount it as CareOS's disk. */
        static const char lx[] = "CareOS-Linux";
        bool same = true;
        for (u32 k = 0; k < sizeof lx; k++) if (sb.s_volume_name[k] != (u8)lx[k]) { same = false; break; }
        if (same) { serial_write("[ext2] refusing the CareOS-Linux guest disk as the system disk\n"); return -4; }
    }
    if (geometry() != 0) {
        serial_write("[ext2] unsupported geometry\n");
        return -3;
    }
    ext2_ready        = true;

    /* Crash recovery first: finish (or discard) the last transaction, then
     * record whether the previous session shut down cleanly and mark the
     * volume "in use" so an unclean power-off is detectable next boot. */
    journal_replay();
    mount_prev_state = sb.s_state;
    mount_was_clean  = (sb.s_state & EXT2_VALID_FS) && !(sb.s_state & EXT2_ERROR_FS);
    sb.s_mnt_count++;
    sb.s_state = (u16)(sb.s_state & ~EXT2_VALID_FS);
    write_sb();
    serial_write("[ext2] mounted, block_size=");
    char buf[12]; kutoa(block_size, buf, 10); serial_write(buf);
    serial_write(" groups="); kutoa(num_groups, buf, 10); serial_write(buf);
    serial_write("\n");
    return 0;
}

static int read_bgd(u32 group, ext2_bgd_t *out) {
    u32 bgds_per_block = block_size / sizeof(ext2_bgd_t);
    u32 bgdt_block = sb.s_first_data_block + 1 + (group / bgds_per_block);
    u32 bgdt_off = (group % bgds_per_block) * sizeof(ext2_bgd_t);
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -1;
    int r = read_block(bgdt_block, blk);
    if (r == 0) kmemcpy(out, blk + bgdt_off, sizeof(ext2_bgd_t));
    kfree(blk);
    return r;
}

static int write_bgd(u32 group, const ext2_bgd_t *src) {
    u32 bgds_per_block = block_size / sizeof(ext2_bgd_t);
    u32 bgdt_block = sb.s_first_data_block + 1 + (group / bgds_per_block);
    u32 bgdt_off = (group % bgds_per_block) * sizeof(ext2_bgd_t);
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -1;
    if (read_block(bgdt_block, blk) != 0) {
        kfree(blk);
        return -2;
    }
    kmemcpy(blk + bgdt_off, src, sizeof(*src));
    int r = write_block(bgdt_block, blk);
    kfree(blk);
    return r;
}

int ext2_read_inode(u32 ino, ext2_inode_t *out) {
    if (!ext2_ready || ino == 0) return -1;
    u32 group = (ino - 1) / inodes_per_group;
    u32 index = (ino - 1) % inodes_per_group;
    ext2_bgd_t bgd;
    if (read_bgd(group, &bgd) != 0) return -2;
    u32 inode_size       = sb.s_inode_size ? sb.s_inode_size : 128;
    u32 inodes_per_block = block_size / inode_size;
    u32 block_num        = bgd.bg_inode_table + index / inodes_per_block;
    u32 block_off        = (index % inodes_per_block) * inode_size;
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -3;
    int r = read_block(block_num, blk);
    if (r == 0) kmemcpy(out, blk + block_off, sizeof(ext2_inode_t));
    kfree(blk);
    return r;
}

/* Forward decls: the block map below is shared by the read and write paths,
 * so it needs the allocator that is defined further down with the rest of
 * the write helpers. */
static u32 alloc_block(void);

/* Allocate a block and zero it on disk, so a freshly linked data block reads
 * back as zeros and a freshly linked indirect block contains only null
 * pointers. Returns 0 on failure. */
static u32 alloc_zeroed_block(void) {                         /* for a table of blocks */
    u8 *zero = (u8*)kmalloc(block_size);
    if (!zero) return 0;
    u32 b = alloc_block();
    if (b == 0) { kfree(zero); return 0; }
    kmemset(zero, 0, block_size);
    int r = write_block(b, zero);
    kfree(zero);
    return r == 0 ? b : 0;
}

/* A block for data: what is on it is not a file's yet. The caller writes all of it. */
static bool s_fresh;
static u32 alloc_leaf(void) {
    u32 b = alloc_block();
    if (b) { txn_drop(b); bc_drop(b); s_fresh = true; }
    return b;
}

/* Read entry `index` out of indirect block `ind_block`. When `alloc` is set
 * and the slot is empty, allocate a block, link it in and write the indirect
 * block back. *allocated reports whether a new block was consumed so the
 * caller can keep i_blocks accurate. */
static int ind_entry(u32 ind_block, u32 index, bool alloc, bool leaf,
                     u32 *out, bool *allocated) {
    u32 *tbl = (u32*)kmalloc(block_size);
    if (!tbl) return -1;
    if (read_block(ind_block, tbl) != 0) { kfree(tbl); return -1; }

    u32 v = tbl[index];
    if (v == 0 && alloc) {
        v = leaf ? alloc_leaf() : alloc_zeroed_block();
        if (v == 0) { kfree(tbl); return -1; }
        tbl[index] = v;
        if (write_block(ind_block, tbl) != 0) { kfree(tbl); return -1; }
        if (allocated) *allocated = true;
    }
    kfree(tbl);
    *out = v;
    return 0;
}

/*
 * Map a file-logical block number onto its physical block, walking the
 * direct, single-, double- and triple-indirect chains.
 *
 * alloc == false  read path: a missing block yields *out_phys == 0, i.e. a
 *                 sparse hole. Never mutates *ino.
 * alloc == true   write path: missing data blocks *and* the indirect blocks
 *                 needed to reach them are allocated and linked in. i_blocks
 *                 is updated for every block consumed (indirect blocks
 *                 included, as ext2 requires) and *dirty is set so the caller
 *                 knows the inode must be written back.
 *
 * Returns 0 on success, negative on I/O failure, allocation failure, or a
 * logical block beyond the triple-indirect limit.
 */
static int map_block(ext2_inode_t *ino, u32 logical, bool alloc,
                     u32 *out_phys, bool *dirty) {
    const u32 ptrs = block_size / 4;
    *out_phys = 0;

    /* [0,12) direct */
    if (logical < 12) {
        u32 b = ino->i_block[logical];
        if (b == 0 && alloc) {
            b = alloc_leaf();
            if (b == 0) return -1;
            ino->i_block[logical] = b;
            ino->i_blocks += sectors_per_block;
            if (dirty) *dirty = true;
        }
        *out_phys = b;
        return 0;
    }
    logical -= 12;

    /* Pick the indirection level and rebase `logical` within it. */
    u32 slot, depth;
    if (logical < ptrs) {
        slot = 12; depth = 1;
    } else if (logical - ptrs < ptrs * ptrs) {
        slot = 13; depth = 2; logical -= ptrs;
    } else {
        logical -= ptrs + ptrs * ptrs;
        if (logical >= ptrs * ptrs * ptrs) return -1;  /* past triple-indirect */
        slot = 14; depth = 3;
    }

    /* Root of the chain lives in i_block[slot]. */
    u32 cur = ino->i_block[slot];
    if (cur == 0) {
        if (!alloc) return 0;                  /* sparse: no chain at all */
        cur = alloc_zeroed_block();
        if (cur == 0) return -1;
        ino->i_block[slot] = cur;
        ino->i_blocks += sectors_per_block;
        if (dirty) *dirty = true;
    }

    /* Descend one indirect block per level. At level L each entry covers
     * ptrs^(L-1) logical blocks, so the index at that level is
     * (logical / span) % ptrs; at the last level span == 1 and `cur` ends up
     * holding the data block itself. */
    for (u32 level = depth; level > 0; level--) {
        u32 span = 1;
        for (u32 k = 1; k < level; k++) span *= ptrs;
        u32 index = (logical / span) % ptrs;

        u32 next = 0;
        bool allocated = false;
        if (ind_entry(cur, index, alloc, level == 1, &next, &allocated) != 0) return -1;
        if (allocated) {
            ino->i_blocks += sectors_per_block;
            if (dirty) *dirty = true;
        }
        if (next == 0) return 0;               /* sparse hole (alloc == false) */
        cur = next;
    }

    *out_phys = cur;
    return 0;
}

/* Read-only block lookup. map_block with alloc == false never writes through
 * the pointer, so dropping const here is safe. */
static u32 resolve_block(const ext2_inode_t *ino, u32 logical) {
    u32 phys = 0;
    if (map_block((ext2_inode_t*)ino, logical, false, &phys, NULL) != 0) return 0;
    return phys;
}

int ext2_read_data(const ext2_inode_t *ino, u32 off, void *buf, u32 len) {
    if (!ext2_ready || !buf) return -1;
    if (off >= ino->i_size) return 0;
    if (off + len > ino->i_size) len = ino->i_size - off;
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -2;
    u32 written = 0;
    while (written < len) {
        u32 logical   = (off + written) / block_size;
        u32 blk_off   = (off + written) % block_size;
        u32 chunk     = block_size - blk_off;
        if (chunk > len - written) chunk = len - written;
        u32 phys = 0;
        if (map_block((ext2_inode_t*)ino, logical, false, &phys, NULL) != 0) { kfree(blk); return -3; }
        if (phys == 0) { kmemset((u8*)buf + written, 0, chunk); written += chunk; continue; }      /* never written: zeros */
        if (chunk == block_size) {                           /* whole blocks that lie one after the other: at once */
            u32 n = 1;
            while (n < 32 && len - written >= (n + 1) * block_size && resolve_block(ino, logical + n) == phys + n) n++;
            if (read_sectors(phys * sectors_per_block, n * sectors_per_block, (u8*)buf + written) != 0) { kfree(blk); return -3; }
            written += n * block_size;
            continue;
        }
        if (read_block(phys, blk) != 0) { kfree(blk); return -3; }
        kmemcpy((u8*)buf + written, blk + blk_off, chunk);
        written += chunk;
    }
    kfree(blk);
    return (int)written;
}

/* ── Task 8: directory lookup and path resolution ─────────────────────────── */

u32 ext2_lookup(u32 dir_ino, const char *name) {
    ext2_inode_t inode;
    if (ext2_read_inode(dir_ino, &inode) != 0) return 0;
    if ((inode.i_mode & 0xF000u) != EXT2_S_IFDIR) return 0;
    u32 name_len = (u32)kstrlen(name);
    u8 *buf = (u8*)kmalloc(block_size);
    if (!buf) return 0;
    u32 off = 0;
    while (off < inode.i_size) {
        u32 phys = resolve_block(&inode, off / block_size);
        if (phys == 0 || read_block(phys, buf) != 0) break;
        u32 blk_off = 0;
        while (blk_off < block_size) {
            ext2_dirent_t *de = (ext2_dirent_t*)(buf + blk_off);
            if (de->de_rec_len == 0) break;
            if (de->de_inode != 0 && de->de_name_len == name_len &&
                kmemcmp(de->de_name, name, name_len) == 0) {
                u32 result = de->de_inode;
                kfree(buf); return result;
            }
            blk_off += de->de_rec_len;
        }
        off += block_size;
    }
    kfree(buf); return 0;
}

int ext2_list_dir(u32 dir_ino, ext2_dirent_info_t *out, u32 max_entries, u32 *out_count) {
    if (out_count) *out_count = 0;
    if (!out || max_entries == 0) return 0;

    ext2_inode_t inode;
    if (ext2_read_inode(dir_ino, &inode) != 0) return -1;
    if ((inode.i_mode & 0xF000u) != EXT2_S_IFDIR) return -2;

    u8 *buf = (u8*)kmalloc(block_size);
    if (!buf) return -3;

    u32 count = 0;
    u32 off = 0;
    while (off < inode.i_size && count < max_entries) {
        u32 phys = resolve_block(&inode, off / block_size);
        if (phys == 0 || read_block(phys, buf) != 0) {
            kfree(buf);
            return -4;
        }

        u32 blk_off = 0;
        while (blk_off + sizeof(ext2_dirent_t) <= block_size && count < max_entries) {
            ext2_dirent_t *de = (ext2_dirent_t*)(buf + blk_off);
            if (de->de_rec_len < 8 || blk_off + de->de_rec_len > block_size) break;

            if (de->de_inode != 0 && de->de_name_len != 0) {
                u32 copy_len = de->de_name_len;
                if (copy_len > 255) copy_len = 255;

                if (!(copy_len == 1 && de->de_name[0] == '.') &&
                    !(copy_len == 2 && de->de_name[0] == '.' && de->de_name[1] == '.')) {
                    out[count].inode = de->de_inode;
                    out[count].file_type = de->de_file_type;
                    kmemcpy(out[count].name, de->de_name, copy_len);
                    out[count].name[copy_len] = '\0';
                    count++;
                }
            }

            blk_off += de->de_rec_len;
        }

        off += block_size;
    }

    if (out_count) *out_count = count;
    kfree(buf);
    return 0;
}

u32 ext2_path_to_inode(const char *path) {
    if (!path || path[0] != '/') return 0;
    u32 ino = EXT2_ROOT_INODE;
    char component[256];
    const char *p = path + 1;
    while (*p) {
        u32 i = 0;
        while (*p && *p != '/' && i < 255) component[i++] = *p++;
        component[i] = '\0';
        if (*p == '/') p++;
        if (i == 0) continue;
        ino = ext2_lookup(ino, component);
        if (ino == 0) return 0;
    }
    return ino;
}

/* ── Write-path helpers (Task 9) ──────────────────────────────────────────── */

/* The disk may keep what it was given in its own memory, and write it in any order, until this. */
static bool s_unsure;
static int barrier(void) {
    if (!s_unsure) return 0;
    s_unsure = false;
    return ata_flush();
}
static int write_sectors(u32 lba, u32 count, const void *buf) {
    u32 done = 0;
    while (done < count) {
        u32 chunk = count - done;
        if (chunk > 255) chunk = 255;
        s_unsure = true;
        if (ata_write_quick(lba + done, (u8)chunk, (const u8*)buf + done * 512) != 0)
            return -1;
        done += chunk;
    }
    return 0;
}

static int write_block_raw(u32 block_num, const void *buf) {
    int r = write_sectors(block_num * sectors_per_block, sectors_per_block, buf);
    if (r == 0) bc_keep(block_num, buf); else bc_drop(block_num);
    return r;
}

/* ── Metadata journal ─────────────────────────────────────────────────────────
 * A small physical redo journal makes every ext2 operation (create, mkdir,
 * unlink, rename, the allocation side of a write) atomic with respect to power
 * loss. While a transaction is open, metadata block writes (bitmaps, group
 * descriptors, superblock, inode tables, directory and indirect blocks) are
 * buffered in RAM. Commit writes the buffered blocks plus a checksummed header
 * into the journal file, and only then writes them to their home locations;
 * the header is cleared last. Mount replays a complete header and discards an
 * incomplete one, so the filesystem sees either all or none of an operation.
 * File *data* blocks are written in place before the metadata that references
 * them commits ("ordered" mode). The journal lives in an ordinary hidden file
 * (/.careos-journal) so e2fsck still sees a valid ext2 volume. */
#define TXN_MAX      56u
#define JNL_NAME     ".careos-journal"
#define JNL_BLOCKS   (TXN_MAX + 1u)
#define JNL_MAGIC    0x4C4E4A43u   /* "CJNL" */

typedef struct { u32 magic, seq, count, csum; u32 target[TXN_MAX]; } jnl_hdr_t;

static struct { u32 blk; u8 *data; } txn[TXN_MAX];
static u32  txn_n = 0;
static int  txn_depth = 0;
static u32  jnl_phys[JNL_BLOCKS];
static bool jnl_ready = false;
static u32  jnl_seq = 0;

static int txn_lookup(u32 bn, void *buf) {
    for (u32 i = 0; i < txn_n; i++)
        if (txn[i].blk == bn) { kmemcpy(buf, txn[i].data, block_size); return 1; }
    return 0;
}

static void txn_drop(u32 bn) {
    for (u32 i = 0; i < txn_n; i++)
        if (txn[i].blk == bn) {
            kfree(txn[i].data);
            txn[i] = txn[txn_n - 1];
            txn_n--;
            return;
        }
}

static u32 jnl_csum(const jnl_hdr_t *h, u8 *const *blocks) {
    u32 x = 2166136261u ^ h->seq ^ (h->count * 16777619u);
    for (u32 i = 0; i < h->count; i++) { x ^= h->target[i]; x *= 16777619u; }
    for (u32 i = 0; i < h->count; i++)
        for (u32 j = 0; j < block_size; j += 4) {
            u32 w; kmemcpy(&w, blocks[i] + j, 4);
            x ^= w; x *= 16777619u;
        }
    return x;
}

static void txn_free_all(void) {
    for (u32 i = 0; i < txn_n; i++) kfree(txn[i].data);
    txn_n = 0;
}

static int jnl_clear_header(void) {
    u8 *z = (u8*)kmalloc(block_size);
    if (!z) return -1;
    kmemset(z, 0, block_size);
    int r = write_block_raw(jnl_phys[0], z);
    kfree(z);
    return r;
}

static int txn_commit(void) {
    if (txn_n == 0) return 0;
    int r = 0;
    if (jnl_ready) {
        jnl_hdr_t *h = (jnl_hdr_t*)kmalloc(block_size);
        u8 *blocks[TXN_MAX];
        if (h) {
            kmemset(h, 0, block_size);
            h->magic = JNL_MAGIC; h->seq = ++jnl_seq; h->count = txn_n;
            for (u32 i = 0; i < txn_n; i++) { h->target[i] = txn[i].blk; blocks[i] = txn[i].data; }
            h->csum = jnl_csum(h, blocks);
            /* First the files' own data, and the last header's end. Then header and blocks, in
             * any order: the sum in the header tells whether all of them arrived. */
            r = barrier();
            u8 *all = (u8*)kmalloc((txn_n + 1) * block_size);
            for (u32 i = 0, n; i <= txn_n && r == 0; i += n) {      /* as few writes as the journal's own blocks allow */
                for (n = 1; all && i + n <= txn_n && jnl_phys[i + n] == jnl_phys[i] + n; n++) ;
                if (n == 1) { r = write_block_raw(jnl_phys[i], i ? (const void*)txn[i - 1].data : h); continue; }
                for (u32 k = 0; k < n; k++) { kmemcpy(all + k * block_size, i + k ? (const void*)txn[i + k - 1].data : h, block_size); bc_drop(jnl_phys[i + k]); }
                r = write_sectors(jnl_phys[i] * sectors_per_block, n * sectors_per_block, all);
            }
            if (all) kfree(all);
            if (r == 0) r = barrier();                       /* commit point */
            kfree(h);
            if (r != 0) { txn_free_all(); return r; }
        } else {
            jnl_ready = false;   /* out of memory: degrade to unjournaled */
        }
    }
    for (u32 i = 0; i < txn_n; i++)
        if (write_block_raw(txn[i].blk, txn[i].data) != 0) r = -1;
    if (barrier() != 0) r = -1;                              /* in their places, before the header goes */
    if (jnl_ready) { jnl_clear_header(); barrier(); }
    txn_free_all();
    return r;
}

static void txn_begin(void) { txn_depth++; }

static void txn_end(void) {
    if (txn_depth > 0 && --txn_depth == 0) txn_commit();
}

/* Between self-contained steps of a long operation: commit now if the buffer
 * is getting full. Callers guarantee the on-disk state is consistent here. */
static void txn_checkpoint(void) {
    if (txn_depth > 0 && txn_n + 8 >= TXN_MAX) txn_commit();
}

static int write_block(u32 block_num, const void *buf) {
    if (txn_depth == 0 || !jnl_ready) { int r = write_block_raw(block_num, buf); return r ? r : barrier(); }
    for (u32 i = 0; i < txn_n; i++)
        if (txn[i].blk == block_num) { kmemcpy(txn[i].data, buf, block_size); return 0; }
    if (txn_n >= TXN_MAX) {
        /* Oversized operation: flush what we have rather than fail. Loses
         * atomicity for this one operation only; fsck repairs any fallout. */
        serial_write("[ext2] journal full, early commit\n");
        txn_commit();
    }
    u8 *copy = (u8*)kmalloc(block_size);
    if (!copy) return write_block_raw(block_num, buf);
    kmemcpy(copy, buf, block_size);
    txn[txn_n].blk = block_num;
    txn[txn_n].data = copy;
    txn_n++;
    return 0;
}

/* The superblock lives at byte 1024 whatever the block size. */
static int write_sb(void) {
    u32 bn = 1024u / block_size, off = 1024u % block_size;
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -1;
    if (read_block(bn, blk) != 0) { kfree(blk); return -2; }
    kmemcpy(blk + off, &sb, 1024);
    if (s_hidden) ((ext2_superblock_t*)(blk + off))->s_magic = 0;
    int r = write_block(bn, blk);
    kfree(blk);
    return r;
}

static int journal_replay(void) {
    jnl_ready = false;
    u32 ino = ext2_lookup(EXT2_ROOT_INODE, JNL_NAME);
    if (ino == 0) return 0;
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0 || in.i_size < JNL_BLOCKS * block_size) return 0;
    for (u32 i = 0; i < JNL_BLOCKS; i++) {
        u32 phys = 0;
        if (map_block(&in, i, false, &phys, NULL) != 0 || phys == 0) return 0;
        jnl_phys[i] = phys;
    }
    jnl_ready = true;

    jnl_hdr_t *h = (jnl_hdr_t*)kmalloc(block_size);
    if (!h) return -1;
    int result = 0;
    if (read_block(jnl_phys[0], h) == 0 && h->magic == JNL_MAGIC &&
        h->count > 0 && h->count <= TXN_MAX) {
        u8 *blocks[TXN_MAX];
        u32 got = 0;
        bool ok = true;
        for (; got < h->count; got++) {
            blocks[got] = (u8*)kmalloc(block_size);
            if (!blocks[got] || read_block(jnl_phys[1 + got], blocks[got]) != 0) {
                ok = false; got++; break;
            }
        }
        if (ok) {
            jnl_hdr_t tmp = *h;
            ok = (jnl_csum(&tmp, blocks) == h->csum);
        }
        if (ok) {
            for (u32 i = 0; i < h->count; i++) write_block_raw(h->target[i], blocks[i]);
            barrier();                                       /* before the journal lets go of them */
            serial_write("[ext2] journal: replayed committed transaction\n");
            result = 1;
            read_sectors(2, 2, &sb);   /* in-memory superblock may predate it */
        } else {
            serial_write("[ext2] journal: discarded incomplete transaction\n");
        }
        for (u32 i = 0; i < got; i++) if (blocks[i]) kfree(blocks[i]);
        jnl_seq = h->seq;
        jnl_clear_header();
    }
    kfree(h);
    return result;
}

/* Create the journal file on the first mount of a volume, then arm it. */
void ext2_journal_init(void) {
    if (jnl_ready || !ext2_ready) return;
    u32 ino = ext2_lookup(EXT2_ROOT_INODE, JNL_NAME);
    if (ino == 0) {
        ino = ext2_create_file(EXT2_ROOT_INODE, JNL_NAME);
        if (ino == 0) { serial_write("[ext2] journal: cannot create\n"); return; }
        u8 *z = (u8*)kmalloc(block_size);
        if (!z) return;
        kmemset(z, 0, block_size);
        for (u32 i = 0; i < JNL_BLOCKS; i++)
            if (ext2_write_data(ino, i * block_size, z, block_size) != (int)block_size) break;
        kfree(z);
    }
    journal_replay();
    serial_write(jnl_ready ? "[ext2] journal ready\n" : "[ext2] journal unavailable\n");
}
bool ext2_journal_active(void) { return jnl_ready; }

/* Allocate a free block. Returns block number or 0 on failure. */
static u32 s_goal_g, s_goal_byte, s_goal_ig;                 /* where the last ones were found */
static u32 alloc_block(void) {
    u8 *bitmap = (u8*)kmalloc(block_size);
    if (!bitmap) return 0;

    for (u32 t = 0; t <= num_groups; t++) {                  /* the first group twice: from the goal on, then all of it */
        u32 g = (s_goal_g + t) % num_groups;
        ext2_bgd_t bgd;
        if (read_bgd(g, &bgd) != 0) continue;
        if (bgd.bg_free_blocks_count == 0) continue;

        if (read_block(bgd.bg_block_bitmap, bitmap) != 0) continue;
        u32 scan_bytes = (blocks_per_group + 7) / 8;
        for (u32 byte = t ? 0 : s_goal_byte; byte < scan_bytes; byte++) {
            if (bitmap[byte] == 0xFF) continue;
            for (u32 bit = 0; bit < 8; bit++) {
                if (!(bitmap[byte] & (1u << bit))) {
                    /* The last group's bitmap is padded out to a whole block;
                     * those trailing bits address blocks that do not exist.
                     * Refuse to hand one out rather than scribbling past the
                     * end of the filesystem. */
                    u32 blk = sb.s_first_data_block + g * blocks_per_group
                            + byte * 8 + bit;
                    if (blk >= sb.s_blocks_count) { byte = scan_bytes; break; }
                    s_goal_g = g; s_goal_byte = byte;

                    bitmap[byte] |= (1u << bit);
                    write_block(bgd.bg_block_bitmap, bitmap);
                    bgd.bg_free_blocks_count--;
                    sb.s_free_blocks_count--;
                    write_bgd(g, &bgd);
                    write_sb();
                    kfree(bitmap);
                    return blk;
                }
            }
        }
    }
    kfree(bitmap);
    return 0;  /* disk full */
}

/* Allocate a free inode. Returns inode number or 0 on failure. */
static u32 alloc_inode(void) {
    u8 *bitmap = (u8*)kmalloc(block_size);
    if (!bitmap) return 0;

    for (u32 t = 0; t < num_groups; t++) {
        u32 g = (s_goal_ig + t) % num_groups;
        ext2_bgd_t bgd;
        if (read_bgd(g, &bgd) != 0) continue;
        if (bgd.bg_free_inodes_count == 0) continue;

        if (read_block(bgd.bg_inode_bitmap, bitmap) != 0) continue;
        u32 scan_bytes = (inodes_per_group + 7) / 8;
        for (u32 byte = 0; byte < scan_bytes; byte++) {
            if (bitmap[byte] == 0xFF) continue;
            for (u32 bit = 0; bit < 8; bit++) {
                if (!(bitmap[byte] & (1u << bit))) {
                    s_goal_ig = g;
                    bitmap[byte] |= (1u << bit);
                    write_block(bgd.bg_inode_bitmap, bitmap);
                    bgd.bg_free_inodes_count--;
                    sb.s_free_inodes_count--;
                    write_bgd(g, &bgd);
                    write_sb();
                    kfree(bitmap);
                    /* Inode numbers are 1-based; index in group is 0-based */
                    return g * inodes_per_group + byte * 8 + bit + 1;
                }
            }
        }
    }
    kfree(bitmap);
    return 0;
}

static int write_inode(u32 ino, const ext2_inode_t *src) {
    u32 group  = (ino - 1) / inodes_per_group;
    u32 index  = (ino - 1) % inodes_per_group;
    ext2_bgd_t bgd;
    if (read_bgd(group, &bgd) != 0) return -1;

    u32 inode_size       = sb.s_inode_size ? sb.s_inode_size : 128;
    u32 inodes_per_block = block_size / inode_size;
    u32 block_num        = bgd.bg_inode_table + index / inodes_per_block;
    u32 block_off        = (index % inodes_per_block) * inode_size;

    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -2;
    if (read_block(block_num, blk) != 0) { kfree(blk); return -3; }
    kmemcpy(blk + block_off, src, sizeof(ext2_inode_t));
    int r = write_block(block_num, blk);
    kfree(blk);
    return r;
}

/* Add a directory entry to parent directory */
static int add_dirent(u32 parent_ino, u32 child_ino,
                      const char *name, u8 file_type) {
    ext2_inode_t parent;
    if (ext2_read_inode(parent_ino, &parent) != 0) return -1;

    u32 name_len  = (u32)kstrlen(name);
    u32 need_len  = (sizeof(ext2_dirent_t) + name_len + 3) & ~3u;

    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -2;

    /* Walk blocks of the parent directory looking for free space */
    u32 logical = 0;
    while (logical * block_size < parent.i_size) {
        u32 phys = resolve_block(&parent, logical);
        if (phys == 0) break;
        if (read_block(phys, blk) != 0) { logical++; continue; }

        u32 pos = 0;
        while (pos < block_size) {
            ext2_dirent_t *de = (ext2_dirent_t*)(blk + pos);
            if (de->de_rec_len == 0) break;
            u32 real_len = (sizeof(ext2_dirent_t) + de->de_name_len + 3) & ~3u;
            u32 slack    = de->de_rec_len - real_len;
            if (de->de_inode == 0 && de->de_rec_len >= need_len) {
                /* Empty slot — reuse it */
                de->de_inode     = child_ino;
                de->de_name_len  = (u8)name_len;
                de->de_file_type = file_type;
                kmemcpy(de->de_name, name, name_len);
                write_block(phys, blk);
                kfree(blk); return 0;
            } else if (de->de_inode != 0 && slack >= need_len) {
                /* Split the record */
                ext2_dirent_t *new_de = (ext2_dirent_t*)(blk + pos + real_len);
                new_de->de_inode     = child_ino;
                new_de->de_rec_len   = (u16)slack;
                new_de->de_name_len  = (u8)name_len;
                new_de->de_file_type = file_type;
                kmemcpy(new_de->de_name, name, name_len);
                de->de_rec_len = (u16)real_len;
                write_block(phys, blk);
                kfree(blk); return 0;
            }
            pos += de->de_rec_len;
        }
        logical++;
    }

    /* Need a new block for the directory. map_block allocates the block and
     * any indirect blocks needed to reach it, and keeps i_blocks in step. */
    u32 new_block = 0;
    bool dirty = false;
    if (map_block(&parent, logical, true, &new_block, &dirty) != 0 || new_block == 0) {
        kfree(blk); return -3;
    }

    kmemset(blk, 0, block_size);
    ext2_dirent_t *de = (ext2_dirent_t*)blk;
    de->de_inode     = child_ino;
    de->de_rec_len   = (u16)block_size;
    de->de_name_len  = (u8)name_len;
    de->de_file_type = file_type;
    kmemcpy(de->de_name, name, name_len);
    if (write_block(new_block, blk) != 0) { kfree(blk); return -4; }

    parent.i_size += block_size;
    write_inode(parent_ino, &parent);
    kfree(blk);
    return 0;
}

/* ── Write-path implementations (Task 9) ───────────────────────────────────── */

/* Wall-clock time for inode stamps (RTC is UTC). Files shows these dates. */
static u32 ext2_now(void) {
    return vfs_now();
}

/* Whole blocks, one after the other on the disk, not written yet. */
typedef struct { u32 phys, n; const u8 *src; } run_t;
static int run_out(run_t *r) {
    if (!r->n) return 0;
    for (u32 i = 0; i < r->n; i++) bc_drop(r->phys + i);
    int rc = write_sectors(r->phys * sectors_per_block, r->n * sectors_per_block, r->src);
    r->n = 0;
    return rc;
}

static int write_data_impl(u32 ino_num, u32 off, const void *buf, u32 len) {
    if (!ext2_ready) return -1;
    ext2_inode_t inode;
    if (ext2_read_inode(ino_num, &inode) != 0) return -2;

    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -3;

    u32 written = 0;
    int rc = 0;
    bool dirty = false;
    run_t run = { 0, 0, NULL };
    while (written < len) {
        u32 logical   = (off + written) / block_size;
        u32 blk_off   = (off + written) % block_size;
        u32 chunk     = block_size - blk_off;
        if (chunk > len - written) chunk = len - written;

        /* Long writes commit in slices so one transaction never outgrows the
         * journal. The data is out before, the inode goes with each slice:
         * every committed state is consistent. */
        if (txn_depth > 0 && txn_n + 8 >= TXN_MAX) {
            if (run_out(&run) != 0) { rc = -7; break; }
            if (off + written > inode.i_size) { inode.i_size = off + written; dirty = true; }
            if (dirty) { write_inode(ino_num, &inode); dirty = false; }
            txn_commit();
        }

        /* map_block allocates the data block and the tables needed to reach
         * it. A new block holds whatever was there before: all of it is
         * written here. Ordered mode: data goes straight to its place, only
         * the metadata describing it is journaled. */
        u32 phys = 0;
        s_fresh = false;
        if (map_block(&inode, logical, true, &phys, &dirty) != 0 || phys == 0) { rc = -4; break; }
        if (chunk == block_size) {
            if (run.n && (phys != run.phys + run.n || run.n >= 32) && run_out(&run) != 0) { rc = -7; break; }
            if (!run.n) { run.phys = phys; run.src = (const u8*)buf + written; }
            run.n++;
        } else {
            if (s_fresh) kmemset(blk, 0, block_size);
            else if (read_block(phys, blk) != 0) { rc = -6; break; }
            kmemcpy(blk + blk_off, (const u8*)buf + written, chunk);
            if (write_block_raw(phys, blk) != 0) { rc = -7; break; }
        }
        written += chunk;
    }
    if (run_out(&run) != 0) rc = -7;
    kfree(blk);

    /* On a full disk what went before is the file's too: its blocks are taken. */
    if (off + written > inode.i_size && written && rc != -7) inode.i_size = off + written;
    inode.i_mtime = inode.i_ctime = ext2_now();
    write_inode(ino_num, &inode);
    return rc ? rc : (int)written;
}

/* Update permission bits (low 12) and owner of an inode, preserving the type. */
u32 ext2_volume_id(void) {
    if (!ext2_ready) return 0;
    u32 h = 2166136261u ^ sb.s_inodes_count;
    for (u32 i = 0; i < sizeof sb.s_uuid; i++) h = (h ^ sb.s_uuid[i]) * 16777619u;
    return h ? h : 1;
}
int ext2_set_generation(u32 ino_num, u32 gen) {
    ext2_inode_t inode;
    if (ext2_read_inode(ino_num, &inode) != 0) return -1;
    inode.i_generation = gen;
    return write_inode(ino_num, &inode);
}
int ext2_set_attrs(u32 ino_num, u32 mode_bits, u32 uid, u32 gid) {
    ext2_inode_t inode;
    if (ext2_read_inode(ino_num, &inode) != 0) return -1;
    inode.i_mode = (u16)((inode.i_mode & 0xF000u) | (mode_bits & 07777u));
    inode.i_uid  = (u16)uid;
    inode.i_gid  = (u16)gid;
    return write_inode(ino_num, &inode);
}

static u32 create_file_impl(u32 parent_ino, const char *name) {
    u32 ino = alloc_inode();
    if (ino == 0) return 0;

    ext2_inode_t inode;
    kmemset(&inode, 0, sizeof(inode));
    inode.i_mode        = EXT2_S_IFREG | 0644;
    inode.i_links_count = 1;
    inode.i_atime = inode.i_ctime = inode.i_mtime = ext2_now();
    if (write_inode(ino, &inode) != 0) return 0;
    if (add_dirent(parent_ino, ino, name, EXT2_FT_REG_FILE) != 0) return 0;
    return ino;
}

static u32 mkdir_impl(u32 parent_ino, const char *name) {
    u32 ino = alloc_inode();
    if (ino == 0) return 0;

    u32 new_block = alloc_block();
    if (new_block == 0) return 0;

    /* Write . and .. entries */
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return 0;
    kmemset(blk, 0, block_size);

    ext2_dirent_t *dot = (ext2_dirent_t*)blk;
    dot->de_inode = ino; dot->de_rec_len = 12;
    dot->de_name_len = 1; dot->de_file_type = EXT2_FT_DIR;
    dot->de_name[0] = '.';

    ext2_dirent_t *dotdot = (ext2_dirent_t*)(blk + 12);
    dotdot->de_inode     = parent_ino;
    dotdot->de_rec_len   = (u16)(block_size - 12);
    dotdot->de_name_len  = 2; dotdot->de_file_type = EXT2_FT_DIR;
    dotdot->de_name[0]   = '.'; dotdot->de_name[1] = '.';
    write_block(new_block, blk);
    kfree(blk);

    ext2_inode_t inode;
    kmemset(&inode, 0, sizeof(inode));
    inode.i_mode        = EXT2_S_IFDIR | 0755;
    inode.i_links_count = 2;
    inode.i_size        = block_size;
    inode.i_blocks      = sectors_per_block;
    inode.i_block[0]    = new_block;
    inode.i_atime = inode.i_ctime = inode.i_mtime = ext2_now();
    if (write_inode(ino, &inode) != 0) {
        serial_write("[ext2] mkdir: write_inode failed\n"); return 0;
    }
    if (add_dirent(parent_ino, ino, name, EXT2_FT_DIR) != 0) {
        serial_write("[ext2] mkdir: add_dirent failed\n"); return 0;
    }

    ext2_inode_t parent;
    if (ext2_read_inode(parent_ino, &parent) == 0) {
        parent.i_links_count++;
        if (write_inode(parent_ino, &parent) != 0)
            serial_write("[ext2] mkdir: parent link update failed\n");
    }

    u32 group = (ino - 1) / inodes_per_group;
    ext2_bgd_t bgd;
    if (read_bgd(group, &bgd) == 0) {
        bgd.bg_used_dirs_count++;
        if (write_bgd(group, &bgd) != 0)
            serial_write("[ext2] mkdir: bgd dir count update failed\n");
    }

    return ino;
}

static int unlink_dirent_impl(u32 parent_ino, const char *name, u32 *out_ino) {
    (void)out_ino;
    ext2_inode_t parent;
    if (ext2_read_inode(parent_ino, &parent) != 0) return -1;
    if ((parent.i_mode & 0xF000u) != EXT2_S_IFDIR) return -2;

    u32 name_len = (u32)kstrlen(name);
    u8 *blk = (u8*)kmalloc(block_size);
    if (!blk) return -3;

    u32 logical = 0;
    while (logical * block_size < parent.i_size) {
        u32 phys = resolve_block(&parent, logical);
        if (phys == 0) break;
        if (read_block(phys, blk) != 0) {
            logical++;
            continue;
        }

        u32 pos = 0;
        while (pos + sizeof(ext2_dirent_t) <= block_size) {
            ext2_dirent_t *de = (ext2_dirent_t*)(blk + pos);
            if (de->de_rec_len < 8 || pos + de->de_rec_len > block_size) break;

            if (de->de_inode != 0 && de->de_name_len == name_len &&
                kmemcmp(de->de_name, name, name_len) == 0) {
                de->de_inode = 0;
                if (write_block(phys, blk) != 0) {
                    kfree(blk);
                    return -4;
                }
                kfree(blk);
                return 0;
            }

            pos += de->de_rec_len;
        }

        logical++;
    }

    kfree(blk);
    return -5;
}

/* ── Freeing: blocks, inodes, whole files and directory trees ───────────────── */

static int free_block(u32 b) {
    if (b < sb.s_first_data_block || b >= sb.s_blocks_count) return -1;
    u32 g = (b - sb.s_first_data_block) / blocks_per_group;
    u32 bit = (b - sb.s_first_data_block) % blocks_per_group;
    ext2_bgd_t bgd;
    if (read_bgd(g, &bgd) != 0) return -2;
    u8 *bm = (u8*)kmalloc(block_size);
    if (!bm) return -3;
    int r = -4;
    if (read_block(bgd.bg_block_bitmap, bm) == 0 && (bm[bit / 8] & (1u << (bit % 8)))) {
        bm[bit / 8] &= (u8)~(1u << (bit % 8));
        write_block(bgd.bg_block_bitmap, bm);
        bgd.bg_free_blocks_count++;
        sb.s_free_blocks_count++;
        write_bgd(g, &bgd);
        write_sb();
        r = 0;
    }
    kfree(bm);
    return r;
}

static int free_inode_bit(u32 ino, bool was_dir) {
    if (ino == 0 || ino > sb.s_inodes_count) return -1;
    u32 g = (ino - 1) / inodes_per_group, bit = (ino - 1) % inodes_per_group;
    ext2_bgd_t bgd;
    if (read_bgd(g, &bgd) != 0) return -2;
    u8 *bm = (u8*)kmalloc(block_size);
    if (!bm) return -3;
    int r = -4;
    if (read_block(bgd.bg_inode_bitmap, bm) == 0 && (bm[bit / 8] & (1u << (bit % 8)))) {
        bm[bit / 8] &= (u8)~(1u << (bit % 8));
        write_block(bgd.bg_inode_bitmap, bm);
        bgd.bg_free_inodes_count++;
        if (was_dir && bgd.bg_used_dirs_count) bgd.bg_used_dirs_count--;
        sb.s_free_inodes_count++;
        write_bgd(g, &bgd);
        write_sb();
        r = 0;
    }
    kfree(bm);
    return r;
}

/* Free an indirect tree: `depth` 1 = block of data pointers. */
static void free_tree(u32 blk, u32 depth) {
    if (blk == 0) return;
    u32 *tbl = (u32*)kmalloc(block_size);
    if (tbl && read_block(blk, tbl) == 0) {
        for (u32 i = 0; i < block_size / 4; i++) {
            if (tbl[i] == 0) continue;
            if (depth > 1) free_tree(tbl[i], depth - 1);
            else { free_block(tbl[i]); txn_checkpoint(); }
        }
    }
    if (tbl) kfree(tbl);
    free_block(blk);
    txn_checkpoint();
}

/* Release every data/indirect block of an inode and zero its pointers. The
 * caller has already marked the inode deleted (links 0, dtime set), so fsck
 * ignores it if we are interrupted part-way: checkpoints here are safe. */
static void release_blocks(ext2_inode_t *in) {
    for (u32 i = 0; i < 12; i++) {
        if (in->i_block[i]) { free_block(in->i_block[i]); txn_checkpoint(); }
        in->i_block[i] = 0;
    }
    free_tree(in->i_block[12], 1); in->i_block[12] = 0;
    free_tree(in->i_block[13], 2); in->i_block[13] = 0;
    free_tree(in->i_block[14], 3); in->i_block[14] = 0;
    in->i_blocks = 0;
}

static void purge_inode(u32 ino, u32 depth);

/* Drop one reference to `child` (an entry of a directory being destroyed). */
static void purge_child(u32 child, u32 depth) {
    ext2_inode_t in;
    if (child == 0 || child > sb.s_inodes_count || ext2_read_inode(child, &in) != 0) return;
    if (in.i_links_count == 0) return;
    if ((in.i_mode & 0xF000u) == EXT2_S_IFDIR) {
        purge_inode(child, depth + 1);
    } else if (--in.i_links_count == 0) {
        in.i_dtime = EXT2_DTIME_DELETED;
        write_inode(child, &in);
        txn_checkpoint();
        purge_inode(child, depth + 1);
    } else {
        write_inode(child, &in);
    }
}

/* Destroy inode `ino` (already unreferenced by its parent): children first. */
static void purge_inode(u32 ino, u32 depth) {
    ext2_inode_t in;
    if (depth > 48 || ext2_read_inode(ino, &in) != 0) return;
    bool is_dir = (in.i_mode & 0xF000u) == EXT2_S_IFDIR;
    if (is_dir) {
        in.i_links_count = 0; in.i_dtime = EXT2_DTIME_DELETED;
        write_inode(ino, &in);
        txn_checkpoint();
        u8 *buf = (u8*)kmalloc(block_size);
        if (buf) {
            for (u32 off = 0; off < in.i_size; off += block_size) {
                u32 phys = resolve_block(&in, off / block_size);
                if (phys == 0 || read_block(phys, buf) != 0) continue;
                u32 pos = 0;
                while (pos + 8 <= block_size) {
                    ext2_dirent_t *de = (ext2_dirent_t*)(buf + pos);
                    if (de->de_rec_len < 8 || pos + de->de_rec_len > block_size) break;
                    bool dots = de->de_name_len <= 2 && de->de_name[0] == '.' &&
                                (de->de_name_len == 1 || de->de_name[1] == '.');
                    if (de->de_inode && !dots) { purge_child(de->de_inode, depth); txn_checkpoint(); }
                    pos += de->de_rec_len;
                }
            }
            kfree(buf);
        }
    }
    release_blocks(&in);
    in.i_size = 0; in.i_links_count = 0; in.i_dtime = EXT2_DTIME_DELETED;
    write_inode(ino, &in);
    free_inode_bit(ino, is_dir);
    txn_checkpoint();
}

/* ── Public operations: each one is a single journal transaction ──────────── */

int ext2_write_data(u32 ino_num, u32 off, const void *buf, u32 len) {
    txn_begin();
    int r = write_data_impl(ino_num, off, buf, len);
    txn_end();
    return r;
}

u32 ext2_create_file(u32 parent_ino, const char *name) {
    txn_begin();
    u32 r = create_file_impl(parent_ino, name);
    txn_end();
    return r;
}

u32 ext2_mkdir(u32 parent_ino, const char *name) {
    txn_begin();
    u32 r = mkdir_impl(parent_ino, name);
    txn_end();
    return r;
}

/* Link an existing inode into a directory (used by fsck's lost+found). */
int ext2_link(u32 parent_ino, const char *name, u32 ino, u8 file_type) {
    txn_begin();
    int r = add_dirent(parent_ino, ino, name, file_type);
    txn_end();
    return r;
}

/* Remove directory entry `name`; free the inode (and, for a directory, its
 * whole subtree) once its last link is gone. */
int ext2_unlink(u32 parent_ino, const char *name) {
    if (!ext2_ready || !name || !name[0]) return -1;
    if (kstrcmp(name, ".") == 0 || kstrcmp(name, "..") == 0) return -1;
    u32 ino = ext2_lookup(parent_ino, name);
    if (ino == 0) return -5;
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0) return -1;
    bool is_dir = (in.i_mode & 0xF000u) == EXT2_S_IFDIR;

    /* Step 1 (atomic): detach from the parent and mark the inode deleted. */
    txn_begin();
    int r = unlink_dirent_impl(parent_ino, name, NULL);
    bool last = false;
    if (r == 0) {
        if (is_dir) {
            ext2_inode_t parent;
            if (ext2_read_inode(parent_ino, &parent) == 0 && parent.i_links_count > 1) {
                parent.i_links_count--;
                write_inode(parent_ino, &parent);
            }
            last = true;
        } else if (in.i_links_count > 1) {
            in.i_links_count--;
            write_inode(ino, &in);
        } else {
            last = true;
        }
        if (last) {
            in.i_links_count = 0; in.i_dtime = EXT2_DTIME_DELETED;
            write_inode(ino, &in);
        }
    }
    txn_end();
    if (r != 0 || !last) return r;

    /* Step 2: reclaim the storage. Interruptions leave a deleted inode that
     * fsck simply frees. */
    txn_begin();
    purge_inode(ino, 0);
    txn_end();
    return 0;
}

/* Rename/move within the filesystem, atomically. Fails if the target exists. */
int ext2_rename(u32 old_parent, const char *old_name, u32 new_parent, const char *new_name) {
    if (!ext2_ready || !old_name || !new_name || !new_name[0]) return -1;
    if (kstrcmp(old_name, ".") == 0 || kstrcmp(old_name, "..") == 0) return -1;
    u32 ino = ext2_lookup(old_parent, old_name);
    if (ino == 0) return -2;
    if (ext2_lookup(new_parent, new_name) != 0) return -3;
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0) return -4;
    bool is_dir = (in.i_mode & 0xF000u) == EXT2_S_IFDIR;
    if (is_dir && ino == new_parent) return -5;

    txn_begin();
    int r = add_dirent(new_parent, ino, new_name, is_dir ? EXT2_FT_DIR : EXT2_FT_REG_FILE);
    if (r == 0) r = unlink_dirent_impl(old_parent, old_name, NULL);
    if (r == 0 && is_dir && old_parent != new_parent) {
        /* Re-point ".." and move the subdirectory link count. */
        u8 *blk = (u8*)kmalloc(block_size);
        u32 phys = resolve_block(&in, 0);
        if (blk && phys && read_block(phys, blk) == 0) {
            ext2_dirent_t *dd = (ext2_dirent_t*)(blk + 12);
            if (dd->de_name_len == 2) { dd->de_inode = new_parent; write_block(phys, blk); }
        }
        if (blk) kfree(blk);
        ext2_inode_t p;
        if (ext2_read_inode(old_parent, &p) == 0 && p.i_links_count > 1) {
            p.i_links_count--; write_inode(old_parent, &p);
        }
        if (ext2_read_inode(new_parent, &p) == 0) { p.i_links_count++; write_inode(new_parent, &p); }
    }
    txn_end();
    return r;
}

/* Atomic replace in one directory: `tmp_name` takes the place of `name`, and
 * the inode `name` pointed at (if any) is freed. The dirent swap is one
 * journal transaction, so after a crash the directory holds either the old
 * file or the new one, never a half-written mix. File data was written
 * before this call and is not journaled ("ordered" mode), so it is already on
 * disk when the new name becomes visible. Regular files only. */
int ext2_rename_replace(u32 parent, const char *tmp_name, const char *name) {
    if (!ext2_ready || !tmp_name || !name || !name[0]) return -1;
    u32 ino = ext2_lookup(parent, tmp_name);
    if (ino == 0) return -2;
    u32 old = ext2_lookup(parent, name);
    ext2_inode_t oin;
    bool free_old = false;
    if (old) {
        if (ext2_read_inode(old, &oin) != 0) return -4;
        if ((oin.i_mode & 0xF000u) != EXT2_S_IFREG) return -5;
    }
    txn_begin();
    int r = 0;
    if (old) {
        r = unlink_dirent_impl(parent, name, NULL);
        if (r == 0) {
            if (oin.i_links_count > 1) { oin.i_links_count--; write_inode(old, &oin); }
            else { oin.i_links_count = 0; oin.i_dtime = EXT2_DTIME_DELETED; write_inode(old, &oin); free_old = true; }
        }
    }
    if (r == 0) r = add_dirent(parent, ino, name, EXT2_FT_REG_FILE);
    if (r == 0) r = unlink_dirent_impl(parent, tmp_name, NULL);
    txn_end();
    if (r != 0 || !free_old) return r;
    txn_begin();
    purge_inode(old, 0);     /* an interruption leaves a deleted inode fsck frees */
    txn_end();
    return 0;
}

/* Write a whole file atomically: <name>.tmp~ is written, then swapped in.
 * Returns the new inode (0 on failure; the old file is then untouched). */
u32 ext2_put_atomic(u32 parent, const char *name, const void *data, u32 len) {
    if (!ext2_ready || !name || !name[0] || kstrlen(name) > 200) return 0;
    char tmp[220];
    kstrcpy(tmp, name); kstrcat(tmp, ".tmp~");
    if (ext2_lookup(parent, tmp)) ext2_unlink(parent, tmp);
    u32 ino = ext2_create_file(parent, tmp);
    if (!ino) return 0;
    if (len && ext2_write_data(ino, 0, data, len) != (int)len) { ext2_unlink(parent, tmp); return 0; }
    if (ext2_rename_replace(parent, tmp, name) != 0) { ext2_unlink(parent, tmp); return 0; }
    return ino;
}

/* Free what a table of blocks holds at or after its `from`th block of data. The table is put on
 * the disk without them first: cut off in between, blocks are lost until the next check, never
 * in two places. Counts what went; says whether the table itself is needed no more. */
static bool trim_tree(u32 blk, u32 depth, u32 from, u32 *gone) {
    u32 ptrs = block_size / 4, span = 1;
    for (u32 k = 1; k < depth; k++) span *= ptrs;
    u32 *tbl = (u32*)kmalloc(block_size), *cut = (u32*)kmalloc(block_size);
    if (!tbl || !cut || read_block(blk, tbl) != 0) { if (tbl) kfree(tbl); if (cut) kfree(cut); return false; }
    u32 i = from / span;
    if (depth > 1 && from % span && tbl[i]) { trim_tree(tbl[i], depth - 1, from % span, gone); }
    if (from % span) i++;
    kmemcpy(cut, tbl, block_size);
    for (u32 k = i; k < ptrs; k++) tbl[k] = 0;
    write_block(blk, tbl);
    for (u32 k = i; k < ptrs; k++) {
        if (!cut[k]) continue;
        if (depth > 1) trim_tree(cut[k], depth - 1, 0, gone);
        free_block(cut[k]); (*gone)++;
        txn_checkpoint();
    }
    kfree(tbl); kfree(cut);
    return i == 0;
}

/* Shrink a file and free what lay after its new end. Growing is a no-op. */
int ext2_truncate(u32 ino, u32 new_size) {
    ext2_inode_t in;
    if (!ext2_ready || ext2_read_inode(ino, &in) != 0) return -1;
    if (new_size >= in.i_size) return 0;
    u32 rest = new_size % block_size;
    if (rest) {                                              /* the end of the last block: zeros, should it grow again */
        u32 phys = resolve_block(&in, new_size / block_size);
        u8 *blk = phys ? (u8*)kmalloc(block_size) : NULL;
        if (blk && read_block(phys, blk) == 0) {
            txn_begin(); in.i_size = new_size; write_inode(ino, &in); txn_end();      /* shorter first: the zeros are past its end */
            kmemset(blk + rest, 0, block_size - rest);
            write_block_raw(phys, blk);
        }
        if (blk) kfree(blk);
    }
    txn_begin();
    in.i_size = new_size;
    in.i_mtime = in.i_ctime = ext2_now();
    write_inode(ino, &in);
    txn_commit();
    u32 keep = (new_size + block_size - 1) / block_size, ptrs = block_size / 4, base = 12, gone = 0, was[15];
    kmemcpy(was, in.i_block, sizeof was);
    for (u32 i = keep; i < 12; i++) in.i_block[i] = 0;
    for (u32 d = 0, n = ptrs; d < 3; d++, base += n, n *= ptrs) if (keep <= base) in.i_block[12 + d] = 0;
    write_inode(ino, &in);
    for (u32 i = keep; i < 12; i++) if (was[i]) { free_block(was[i]); gone++; txn_checkpoint(); }
    base = 12;
    for (u32 d = 0, n = ptrs; d < 3; d++, base += n, n *= ptrs) {
        u32 t = was[12 + d];
        if (!t || (keep > base && keep - base >= n)) continue;
        trim_tree(t, d + 1, keep > base ? keep - base : 0, &gone);
        if (keep <= base) { free_block(t); gone++; txn_checkpoint(); }
    }
    in.i_blocks -= gone * sectors_per_block;
    write_inode(ino, &in);
    txn_end();
    return 0;
}
int ext2_set_mtime(u32 ino, u32 t) {
    ext2_inode_t in;
    if (!ext2_ready || ext2_read_inode(ino, &in) != 0) return -1;
    in.i_mtime = t;
    return write_inode(ino, &in);
}

/* ── A volume CareOS is preparing (kernel/fs/mkfs.c) ──────────────────────── */

/* Work on it as if it were there; the disk itself does not say so yet. */
/* Everything written so far is on the disk. */
int ext2_sync(void) { return ext2_ready ? barrier() : 0; }
int ext2_mount_hidden(const ext2_superblock_t *made) {
    if (ext2_ready) return -1;
    sb = *made;
    if (geometry() != 0) return -3;
    s_goal_g = s_goal_byte = s_goal_ig = 0;
    s_hidden = ext2_ready = true; jnl_ready = false;
    mount_prev_state = EXT2_VALID_FS; mount_was_clean = true; sticky_error = false;
    sb.s_mnt_count = 1; sb.s_state = 0;
    return write_sb();
}
/* All is there: say so. The sector with the magic number is the last, and one write. */
int ext2_reveal(void) {
    if (!s_hidden) return -1;
    if (ata_flush() != 0) return -1;
    if (write_sectors(3, 1, (const u8*)&sb + 512) != 0 || ata_flush() != 0) return -1;
    if (write_sectors(2, 1, &sb) != 0 || ata_flush() != 0) return -1;
    bc_drop(0); bc_drop(1); s_hidden = false;
    return 0;
}
void ext2_abandon(void) { if (s_hidden) { s_hidden = ext2_ready = jnl_ready = false; bc_empty(); } }

/* ── Clean/dirty mount flag and fsck support ──────────────────────────────── */

bool ext2_was_clean(void)  { return mount_was_clean; }
u16  ext2_prev_state(void) { return mount_prev_state; }
bool ext2_is_mounted(void) { return ext2_ready; }

/* Record that the next mount does not need a check. Called on orderly
 * shutdown/reboot and after a successful repair. If fsck left errors it could
 * not fix (ext2_flag_error), the volume stays marked as having errors. */
int ext2_mark_clean(void) {
    if (!ext2_ready) return -1;
    if (txn_depth == 0) txn_commit();
    sb.s_state = sticky_error ? (u16)EXT2_ERROR_FS : (u16)EXT2_VALID_FS;
    int r = write_sb();
    return r;
}

void ext2_flag_error(bool on) { sticky_error = on; }

/* Re-read the superblock after fsck rewrote on-disk metadata behind our back. */
void ext2_reload(void) {
    if (!ext2_ready) return;
    u16 st = sb.s_state;
    bc_empty();
    read_sectors(2, 2, &sb);
    sb.s_state = st;
}

/* Used share of the mounted filesystem, 0..100, from the live superblock
 * (block allocation keeps s_free_blocks_count current). False if unmounted. */
/* Size and free space of the mounted filesystem in bytes. */
bool ext2_space(u64 *total, u64 *free_bytes) {
    if (!ext2_ready || sb.s_blocks_count == 0) return false;
    u32 fr = sb.s_free_blocks_count > sb.s_blocks_count ? sb.s_blocks_count : sb.s_free_blocks_count;
    if (total) *total = (u64)sb.s_blocks_count * block_size;
    if (free_bytes) *free_bytes = (u64)fr * block_size;
    return true;
}

bool ext2_usage(u32 *used_pct) {
    if (!ext2_ready || !used_pct || sb.s_blocks_count == 0) return false;
    u32 free = sb.s_free_blocks_count > sb.s_blocks_count ? sb.s_blocks_count : sb.s_free_blocks_count;
    *used_pct = (u32)((u64)(sb.s_blocks_count - free) * 100u / sb.s_blocks_count);
    return true;
}
