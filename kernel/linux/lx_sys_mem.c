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

static void unmap(void *ctx, u64 start, u64 end) { lx_vm_unmap((lx_vm_t *)ctx, start, end); }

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
        lx_mm_remove(mm, new_top, old_top, unmap, vm);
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
    if (low_has((u64)vm->dir) && addr < LOW_FIRST) { if (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) return -LX_EPERM; addr = 0; }
    if (addr) addr = lx_addr(vm, addr);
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
    } else if (flags & MAP_SHARED) {                    /* memory for this process and its children: a file without a name */
        if (too_big(len)) return -LX_ENOMEM;
        if (!(file = lx_fs_tmp_file(0, 0))) return -LX_ENOMEM;
        file->size = (len + PG - 1) & ~(PG - 1);
        flags |= LX_REGION_MAYWRITE; off = 0;
    }
    i64 rc = map_at(vm, addr, len, prot, flags, file, off);
    if (file) lx_node_put(file);
    return rc < 0 ? rc : (i64)lx_addr_out(vm, (u64)rc);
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
        if ((flags & MAP_SHARED) && (flags & LX_REGION_MAYWRITE)) file->shmap = true;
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
    if (prot && !(flags & 0x4000) && too_big(len)) return -LX_ENOMEM;      /* address space alone (PROT_NONE, MAP_NORESERVE) costs nothing */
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
    if (fixed && lx_mm_remove(mm, a, end, unmap, vm) != 0) rc = -LX_ENOMEM;
    else if (lx_mm_insert_file(mm, a, end, (u32)prot & 7u, (u32)flags & (MAP_SHARED | LX_REGION_MAYWRITE), file, off) != 0) rc = -LX_ENOMEM;
out:
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_munmap(u64 addr, u64 len, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    addr = lx_addr(vm, addr);
    if ((addr & (PG - 1)) || len == 0 || addr < LX_USER_MIN || addr + len < addr || addr + len > LX_USER_MAX) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    int rc = lx_mm_remove(&vm->mm, addr, addr + ((len + PG - 1) & ~(PG - 1)), unmap, vm);
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_mprotect(u64 addr, u64 len, u64 prot, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    if (addr & (PG - 1)) return -LX_EINVAL;
    if (len == 0) return 0;
    addr = lx_addr(vm, addr);
    u64 end = addr + ((len + PG - 1) & ~(PG - 1));
    if (end < addr) return -LX_ENOMEM;
    u64 irq = lx_irq_save();
    int rc = lx_mm_protect(&vm->mm, addr, end, (u32)prot & 7u);
    if (!rc) lx_vm_set_prot(vm, addr, end, (u32)prot & 7u);
    lx_irq_restore(irq);
    return rc;
}

i64 lx_sys_msync(u64 addr, u64 len, u64 flags, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (vm) addr = lx_addr(vm, addr);
    u64 end = addr + ((len + PG - 1) & ~(PG - 1)), at = addr;
    if (!vm || (addr & (PG - 1)) || (flags & ~7ULL) || (flags & 5) == 5) return -LX_EINVAL;       /* ASYNC 1, INVALIDATE 2, SYNC 4 */
    if (end < addr) return -LX_ENOMEM;
    lx_node_t *n = 0;
    u64 irq = lx_irq_save();
    for (u32 i = lx_mm_first(&vm->mm, at); i < vm->mm.n && at < end; i++) {
        const lx_region_t *r = &vm->mm.r[i];
        if (r->start > at) break;
        at = r->end;
        lx_node_t *file = (lx_node_t *)r->file;
        if (!n && (r->flags & 1u) && file && file->ops && file->ops->sync) n = lx_node_hold(file);
    }
    lx_irq_restore(irq);
    i64 rc = at < end ? -LX_ENOMEM : 0;
    if (n && !rc && (flags & 4)) rc = n->ops->sync(n);       /* writes all that waits, so one file is enough */
    if (n) lx_node_put(n);
    return rc;
}

/* Memory never goes to a disk here, so all of it is locked. What is asked for is
 * looked at, and brought in when that is little: keys, mostly. */
i64 lx_sys_mlock(u64 addr, u64 len, u64 flags, u64 d, u64 e, u64 f) {       /* mlock, munlock, mlock2 */
    (void)flags; (void)d; (void)e; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (vm) addr = lx_addr(vm, addr);
    u64 at = addr & ~(PG - 1), end = (addr + len + PG - 1) & ~(PG - 1);
    if (!vm || end < addr) return -LX_EINVAL;
    bool few = end - at <= 64 * PG;
    u64 irq = lx_irq_save();
    for (u64 p = at; p < end;) { const lx_region_t *r = lx_vm_region(vm, p); if (!r) { lx_irq_restore(irq); return -LX_ENOMEM; } p = r->end; }
    lx_irq_restore(irq);
    return few && at < end && lx_fault_in(at, end - at, false) ? -LX_ENOMEM : 0;
}
i64 lx_sys_mlockall(u64 flags, u64 b, u64 c, u64 d, u64 e, u64 f) { (void)b; (void)c; (void)d; (void)e; (void)f; return !flags || flags > 7 || flags == 4 ? -LX_EINVAL : 0; }
i64 lx_sys_munlockall(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0; }
i64 lx_sys_madvise(u64 addr, u64 len, u64 how, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    /* What is only a hint is taken and ignored. MADV_WIPEONFORK, REMOVE and
     * the like promise something: a program that hears "no" does it itself. */
    bool hint = how <= 3 || (how >= 10 && how <= 17) || how == 20 || how == 21, give = how == 4 || how == 8;    /* DONTNEED, FREE */
    if (!hint && !give) return -LX_EINVAL;
    lx_vm_t *vm = lx_vm_current();
    if (vm) addr = lx_addr(vm, addr);
    u64 end = addr + ((len + PG - 1) & ~(PG - 1));
    if (!vm || (addr & (PG - 1)) || end < addr) return -LX_EINVAL;
    if (hint) return 0;
    u64 irq = lx_irq_save();
    i64 rc = 0; u64 at = addr;
    for (u32 i = lx_mm_first(&vm->mm, at); i < vm->mm.n && at < end; i++) {
        const lx_region_t *r = &vm->mm.r[i];
        if (r->start > at) { rc = -LX_ENOMEM; if (r->start >= end) { at = end; break; } at = r->start; }
        u64 to = r->end < end ? r->end : end;
        if (how == 8 && (r->file || (r->flags & 1u))) { rc = -LX_EINVAL; break; }
        lx_vm_unmap(vm, at, to);
        at = to;
    }
    if (!rc && at < end) rc = -LX_ENOMEM;
    lx_irq_restore(irq);
    return rc;
}

/* mremap(old, old_size, new_size, flags, new): shrinking unmaps the tail;
 * growing extends the region in place when the pages after it are free.
 * Moving is not done: with MREMAP_MAYMOVE the answer is ENOMEM, and glibc's
 * realloc then allocates, copies and frees, as it does on any failure. */
/* There is no room behind it: the same pages at a new address. Interrupts off. */
static i64 move(lx_vm_t *vm, lx_region_t g, u64 addr, u64 olen, u64 nlen) {
    u64 a = lx_mm_pick(&vm->mm, 0, nlen, false), foff = g.foff + (addr - g.start);
    if (a == LX_MAP_FAIL) return -LX_ENOMEM;
    if (g.file ? lx_mm_insert_file(&vm->mm, a, a + nlen, g.prot, g.flags, g.file, foff) : lx_mm_insert(&vm->mm, a, a + nlen, g.prot, g.flags)) return -LX_ENOMEM;
    for (u64 at = 0; at < olen; at += PG) {
        u64 *pte = paging_pte(vm->dir, addr + at);
        if (!pte || !(*pte & 1u)) continue;
        if (paging_map(vm->dir, a + at, *pte & 0x000FFFFFFFFFF000ULL, (u32)(*pte & 0xFFFu))) {      /* no page for the table: back as it was */
            for (u64 k = 0; k < at; k += PG) {
                u64 *n = paging_pte(vm->dir, a + k), *o = paging_pte(vm->dir, addr + k);
                if (n && o && (*n & 1u)) { *o = *n; *n = 0; }
            }
            lx_mm_remove(&vm->mm, a, a + nlen, unmap, vm);
            return -LX_ENOMEM;
        }
        *pte = 0;
        __asm__ volatile ("invlpg (%0)" :: "r"(addr + at) : "memory");
    }
    return lx_mm_remove(&vm->mm, addr, addr + olen, unmap, vm) ? -LX_ENOMEM : (i64)a;
}
i64 lx_sys_mremap(u64 addr, u64 olen, u64 nlen, u64 flags, u64 naddr, u64 f) {
    (void)naddr; (void)f;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_ENOMEM;
    addr = lx_addr(vm, addr);
    if ((addr & (PG - 1)) || (flags & ~3ULL) || nlen == 0) return -LX_EINVAL;
    if (flags & 2) return -LX_EINVAL;                       /* MREMAP_FIXED needs moving */
    olen = (olen + PG - 1) & ~(PG - 1); nlen = (nlen + PG - 1) & ~(PG - 1);
    if (olen == 0 || addr + olen < addr || addr + nlen < addr || addr + nlen > LX_USER_MAX) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    i64 rc = -LX_EFAULT;
    u32 i = lx_mm_first(&vm->mm, addr);
    lx_region_t *r = i < vm->mm.n ? &vm->mm.r[i] : 0;
    if (r && r->start <= addr && addr + olen <= r->end) {
        if (nlen <= olen) {
            rc = nlen < olen ? lx_mm_remove(&vm->mm, addr + nlen, addr + olen, unmap, vm) : 0;
            if (!rc) rc = (i64)addr;
        } else if (addr + olen == r->end && (i + 1 >= vm->mm.n || vm->mm.r[i + 1].start >= addr + nlen)) {
            lx_region_t g = *r;
            rc = g.file ? lx_mm_insert_file(&vm->mm, addr + olen, addr + nlen, g.prot, g.flags, g.file, g.foff + (addr + olen - g.start))
                        : lx_mm_insert(&vm->mm, addr + olen, addr + nlen, g.prot, g.flags);
            if (!rc) rc = (i64)addr;
        } else if (!(flags & 1) || too_big(nlen) || (r->flags & LX_REGION_BRK)) rc = -LX_ENOMEM;
        else { lx_region_t g = *r; u32 who = smp_vm_stop((u64)vm->dir); rc = move(vm, g, addr, olen, nlen); smp_vm_go(who); }
    }
    lx_irq_restore(irq);
    return rc < 0 ? rc : (i64)lx_addr_out(vm, (u64)rc);
}
