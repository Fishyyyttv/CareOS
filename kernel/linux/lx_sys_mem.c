/* CareOS kernel/linux/lx_sys_mem.c -- brk, mmap, munmap, mprotect, madvise.
 * Anonymous private memory only. These calls only reserve or release
 * regions; pages get frames when first touched (lx_vm.c). */
#include "lx.h"

#define MAP_SHARED          0x01
#define MAP_PRIVATE         0x02
#define MAP_FIXED           0x10
#define MAP_ANONYMOUS       0x20
#define MAP_FIXED_NOREPLACE 0x100000
#define PG 0x1000ULL

static void unmap_page(void *ctx, u64 va) { lx_vm_unmap((lx_vm_t *)ctx, va); }

/* Linux's overcommit heuristic, roughly: one mapping may not exceed all RAM. */
static bool too_big(u64 len) { return len > ((u64)pmm_ram_mib() << 20); }

static i64 brk_locked(lx_vm_t *vm, u64 addr) {
    lx_mm_t *mm = &vm->mm;
    if (addr < mm->brk_start) return (i64)mm->brk_cur;
    if (addr > LX_USER_MAX) return (i64)mm->brk_cur;           /* would wrap when rounded up */
    u64 old_top = (mm->brk_cur + PG - 1) & ~(PG - 1), new_top = (addr + PG - 1) & ~(PG - 1);
    if (new_top > old_top) {
        if (too_big(new_top - mm->brk_start)) return (i64)mm->brk_cur;
        for (u32 i = 0; i < mm->n; i++)            /* must not run into another mapping */
            if (mm->r[i].start < new_top && old_top < mm->r[i].end) return (i64)mm->brk_cur;
        if (new_top > LX_USER_MAX || lx_mm_insert(mm, old_top, new_top, LX_PROT_R | LX_PROT_W, LX_REGION_BRK) != 0)
            return (i64)mm->brk_cur;
    } else if (new_top < old_top) {
        lx_mm_remove(mm, new_top, old_top, unmap_page, vm);
    }
    mm->brk_cur = addr;
    return (i64)addr;
}

/* Every region-table change runs with interrupts off (lx.h lx_irq_save): a
 * sibling thread's mmap or fault must not see it half done. */
i64 lx_sys_brk(u64 addr, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    u64 irq = lx_irq_save();
    i64 rc = brk_locked(vm, addr);
    lx_irq_restore(irq);
    return rc;
}

/* File mappings fault in from the file's pages (lx_vm.c): read faults share
 * the page cache's frames copy-on-write. MAP_SHARED reaches the file only on a
 * shared_ok node (tmpfs); elsewhere a read-only one behaves as private and a
 * writable one is refused. The region holds the node while it maps it. */
static i64 map_file_checks(lx_node_t *file, u64 *pflags, u64 prot, u32 oflags);
static i64 map_at(lx_vm_t *vm, u64 addr, u64 len, u64 prot, u64 flags, lx_node_t *file, u64 off);
i64 lx_sys_mmap(u64 addr, u64 len, u64 prot, u64 flags, u64 fd, u64 off) {
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    if (len == 0) return -LX_EINVAL;
    if ((flags & (MAP_SHARED | MAP_PRIVATE)) == 0) return -LX_EINVAL;
    lx_node_t *file = 0;
    if (!(flags & MAP_ANONYMOUS)) {
        if (off & (PG - 1)) return -LX_EINVAL;
        u64 irq0 = lx_irq_save();                      /* a sibling may close fd meanwhile */
        lx_fd_t *x = lx_fd_get(fd);
        u8 kind = x ? x->kind : 0;
        u32 oflags = x ? x->flags : 0;
        if (kind == LX_FD_FILE) file = lx_node_hold(((lx_file_t *)x->obj)->node);   /* the region takes its own */
        lx_irq_restore(irq0);
        if (!x) return -LX_EBADF;
        if (oflags & 0x200000) { if (file) lx_node_put(file); return -LX_EBADF; }   /* O_PATH: names a file, nothing more */
        if (kind != LX_FD_FILE) return -LX_EACCES;
        i64 r = map_file_checks(file, &flags, prot, oflags);
        if (r) { lx_node_put(file); return r; }
    }
    i64 rc = map_at(vm, addr, len, prot, flags, file, off);
    if (file) lx_node_put(file);
    return rc;
}

/* What the fd was opened for bounds the mapping: it must be readable, and a
 * shared writable mapping (now or by a later mprotect) needs O_RDWR. */
static i64 map_file_checks(lx_node_t *file, u64 *pflags, u64 prot, u32 oflags) {
    u64 flags = *pflags;
    u32 acc = oflags & 3u;
    if (acc == 1u) return -LX_EACCES;                   /* O_WRONLY */
    flags &= ~(u64)LX_REGION_MAYWRITE;
    {
        if (!file->ops || !file->ops->getpage) return -LX_ENODEV;
        if ((flags & MAP_SHARED) && (prot & LX_PROT_W) && acc != 2u) return -LX_EACCES;
        if ((flags & MAP_SHARED) && (prot & LX_PROT_W) && (file->seals & (LX_SEAL_WRITE | LX_SEAL_FUTURE))) return -LX_EPERM;
        if ((flags & MAP_SHARED) && acc == 2u && file->shared_ok && !(file->seals & (LX_SEAL_WRITE | LX_SEAL_FUTURE))) flags |= LX_REGION_MAYWRITE;
        if ((flags & MAP_SHARED) && !file->shared_ok) {
            if (prot & LX_PROT_W) return -LX_EACCES;    /* no write-back to this file */
            flags &= ~(u64)MAP_SHARED;
        }
    }
    *pflags = flags;
    return 0;
}

static i64 map_at(lx_vm_t *vm, u64 addr, u64 len, u64 prot, u64 flags, lx_node_t *file, u64 off) {
    lx_mm_t *mm = &vm->mm;
    if (too_big(len)) return -LX_ENOMEM;
    bool fixed = (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) != 0;
    u64 irq = lx_irq_save();                           /* pick and insert as one step */
    i64 rc;
    u64 a = lx_mm_pick(mm, addr, len, fixed);
    if (a == LX_MAP_FAIL) { rc = fixed ? -LX_EINVAL : -LX_ENOMEM; goto out; }
    u64 end = a + ((len + PG - 1) & ~(PG - 1));
    rc = (i64)a;
    if (flags & MAP_FIXED_NOREPLACE) {
        for (u32 i = 0; i < mm->n; i++) if (mm->r[i].start < end && a < mm->r[i].end) { rc = -LX_EEXIST; goto out; }
    }
    if (fixed && lx_mm_remove(mm, a, end, unmap_page, vm) != 0) rc = -LX_ENOMEM;
    else if (lx_mm_insert_file(mm, a, end, (u32)prot & 7u, (u32)flags & (MAP_SHARED | LX_REGION_MAYWRITE), file, off) != 0) rc = -LX_ENOMEM;
out:
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_munmap(u64 addr, u64 len, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    if ((addr & (PG - 1)) || len == 0 || addr < LX_USER_MIN || addr + len < addr || addr + len > LX_USER_MAX) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    int rc = lx_mm_remove(&vm->mm, addr, addr + ((len + PG - 1) & ~(PG - 1)), unmap_page, vm);
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_mprotect(u64 addr, u64 len, u64 prot, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    if (addr & (PG - 1)) return -LX_EINVAL;
    if (len == 0) return 0;
    u64 end = addr + ((len + PG - 1) & ~(PG - 1));
    if (end < addr) return -LX_ENOMEM;
    u64 irq = lx_irq_save();
    int rc = lx_mm_protect(&vm->mm, addr, end, (u32)prot & 7u);
    if (!rc) for (u64 va = addr; va < end; va += PG) lx_vm_set_prot(vm, va, (u32)prot & 7u);
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_madvise(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return 0;
}

/* mremap(old, old_size, new_size, flags, new): shrinking unmaps the tail;
 * growing extends the region in place when the pages after it are free.
 * Moving is not done: with MREMAP_MAYMOVE the answer is ENOMEM, and glibc's
 * realloc then allocates, copies and frees, as it does on any failure. */
i64 lx_sys_mremap(u64 addr, u64 olen, u64 nlen, u64 flags, u64 naddr, u64 f) {
    (void)naddr; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    if ((addr & (PG - 1)) || (flags & ~3ULL) || nlen == 0) return -LX_EINVAL;
    if (flags & 2) return -LX_EINVAL;                       /* MREMAP_FIXED needs moving */
    olen = (olen + PG - 1) & ~(PG - 1); nlen = (nlen + PG - 1) & ~(PG - 1);
    if (olen == 0 || addr + olen < addr || addr + nlen < addr || addr + nlen > LX_USER_MAX) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    i64 rc = -LX_EFAULT;
    u32 i = 0;
    while (i < vm->mm.n && vm->mm.r[i].end <= addr) i++;
    lx_region_t *r = i < vm->mm.n ? &vm->mm.r[i] : 0;
    if (r && r->start <= addr && addr + olen <= r->end) {
        if (nlen <= olen) {
            rc = nlen < olen ? lx_mm_remove(&vm->mm, addr + nlen, addr + olen, unmap_page, vm) : 0;
            if (!rc) rc = (i64)addr;
        } else if (addr + olen == r->end && (i + 1 >= vm->mm.n || vm->mm.r[i + 1].start >= addr + nlen)) {
            lx_region_t g = *r;
            rc = g.file ? lx_mm_insert_file(&vm->mm, addr + olen, addr + nlen, g.prot, g.flags, g.file, g.foff + (addr + olen - g.start))
                        : lx_mm_insert(&vm->mm, addr + olen, addr + nlen, g.prot, g.flags);
            if (!rc) rc = (i64)addr;
        } else rc = -LX_ENOMEM;
    }
    lx_irq_restore(irq);
    return rc;
}
