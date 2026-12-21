/* CareOS kernel/linux/lx_sys_mem.c -- brk, mmap, munmap, mprotect, madvise.
 * Phase 1: anonymous private memory only, frames allocated when a range
 * becomes accessible (never for PROT_NONE reservations). */
#include "lx.h"

#define MAP_SHARED          0x01
#define MAP_PRIVATE         0x02
#define MAP_FIXED           0x10
#define MAP_ANONYMOUS       0x20
#define MAP_FIXED_NOREPLACE 0x100000
#define PG 0x1000ULL

static pde_t *cur_dir(void) { return (pde_t *)(uintptr_t)task_current_cr3(); }
static lx_mm_t *cur_mm(void) { lx_proc_t *p = (lx_proc_t *)task_lx(); return p ? &p->mm : 0; }

static void free_page(void *ctx, u64 va) {
    pde_t *dir = (pde_t *)ctx;
    u64 phys = paging_translate(dir, va);
    if (phys == ~0ULL) return;
    paging_unmap_user(dir, va);
    pmm_free_frame((u32)((phys & ~0xFFFULL) / PAGE_SIZE));
}

/* Give [s,e) frames (zeroed) where it has none, with the protection's RW bit. */
static int populate(pde_t *dir, u64 s, u64 e, u32 prot) {
    if (!(prot & (LX_PROT_R | LX_PROT_W | LX_PROT_X))) return 0;
    if (!lx_can_commit(e - s)) return -LX_ENOMEM;          /* upper bound: some pages may exist */
    u32 flags = PTE_PRESENT | PTE_USER | ((prot & LX_PROT_W) ? PTE_RW : 0u);
    for (u64 va = s; va < e; va += PG) {
        u64 phys = paging_translate(dir, va);
        bool fresh = phys == ~0ULL;
        if (fresh) {
            u32 f = pmm_alloc_frame();
            if (f == (u32)~0u) return -LX_ENOMEM;
            kmemset((void *)((u64)f * PAGE_SIZE), 0, PAGE_SIZE);
            phys = (u64)f * PAGE_SIZE;
        }
        if (paging_map(dir, va, phys & ~0xFFFULL, flags) != 0) {
            if (fresh) pmm_free_frame((u32)(phys / PAGE_SIZE));
            return -LX_ENOMEM;
        }
    }
    return 0;
}

i64 lx_sys_brk(u64 addr, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    lx_mm_t *mm = cur_mm();
    if (!mm) return -LX_ENOMEM;
    if (addr < mm->brk_start) return (i64)mm->brk_cur;
    if (addr > LX_USER_MAX) return (i64)mm->brk_cur;           /* would wrap when rounded up */
    u64 old_top = (mm->brk_cur + PG - 1) & ~(PG - 1), new_top = (addr + PG - 1) & ~(PG - 1);
    if (new_top > old_top) {
        for (u32 i = 0; i < mm->n; i++)            /* must not run into another mapping */
            if (mm->r[i].start < new_top && old_top < mm->r[i].end) return (i64)mm->brk_cur;
        if (new_top > LX_USER_MAX || lx_mm_insert(mm, old_top, new_top, LX_PROT_R | LX_PROT_W, 1) != 0)
            return (i64)mm->brk_cur;
        if (populate(cur_dir(), old_top, new_top, LX_PROT_R | LX_PROT_W) != 0) {
            lx_mm_remove(mm, old_top, new_top, free_page, cur_dir());
            return (i64)mm->brk_cur;
        }
    } else if (new_top < old_top) {
        lx_mm_remove(mm, new_top, old_top, free_page, cur_dir());
    }
    mm->brk_cur = addr;
    return (i64)addr;
}

i64 lx_sys_mmap(u64 addr, u64 len, u64 prot, u64 flags, u64 fd, u64 off) {
    (void)fd; (void)off;
    lx_mm_t *mm = cur_mm();
    if (!mm) return -LX_ENOMEM;
    if (len == 0) return -LX_EINVAL;
    if (!(flags & MAP_ANONYMOUS)) return -LX_ENODEV;           /* file mappings: phase 3 */
    if ((flags & (MAP_SHARED | MAP_PRIVATE)) == 0) return -LX_EINVAL;
    bool fixed = (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) != 0;
    u64 a = lx_mm_pick(mm, addr, len, fixed);
    if (a == LX_MAP_FAIL) return fixed ? -LX_EINVAL : -LX_ENOMEM;
    u64 end = a + ((len + PG - 1) & ~(PG - 1));
    if (flags & MAP_FIXED_NOREPLACE) {
        for (u32 i = 0; i < mm->n; i++) if (mm->r[i].start < end && a < mm->r[i].end) return -LX_EEXIST;
    }
    if (fixed && lx_mm_remove(mm, a, end, free_page, cur_dir()) != 0) return -LX_ENOMEM;
    u32 p = (u32)prot & 7u;
    if (lx_mm_insert(mm, a, end, p, (u32)flags & MAP_SHARED) != 0) return -LX_ENOMEM;
    if (populate(cur_dir(), a, end, p) != 0) { lx_mm_remove(mm, a, end, free_page, cur_dir()); return -LX_ENOMEM; }
    return (i64)a;
}

i64 lx_sys_munmap(u64 addr, u64 len, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_mm_t *mm = cur_mm();
    if (!mm) return -LX_ENOMEM;
    if ((addr & (PG - 1)) || len == 0 || addr < LX_USER_MIN || addr + len < addr || addr + len > LX_USER_MAX) return -LX_EINVAL;
    return lx_mm_remove(mm, addr, addr + ((len + PG - 1) & ~(PG - 1)), free_page, cur_dir());
}

/* PROT_NONE after a page was accessible keeps it mapped read-only (phase 1:
 * contents must survive a later mprotect back; guard pages are not enforced). */
i64 lx_sys_mprotect(u64 addr, u64 len, u64 prot, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_mm_t *mm = cur_mm();
    if (!mm) return -LX_ENOMEM;
    if (addr & (PG - 1)) return -LX_EINVAL;
    if (len == 0) return 0;
    u64 end = addr + ((len + PG - 1) & ~(PG - 1));
    if (end < addr) return -LX_ENOMEM;
    int rc = lx_mm_protect(mm, addr, end, (u32)prot & 7u);
    if (rc) return rc;
    pde_t *dir = cur_dir();
    if (prot & 7u) return populate(dir, addr, end, (u32)prot & 7u);
    for (u64 va = addr; va < end; va += PG) {            /* NONE: drop write access only */
        u64 phys = paging_translate(dir, va);
        if (phys != ~0ULL) paging_map(dir, va, phys & ~0xFFFULL, PTE_PRESENT | PTE_USER);
    }
    return 0;
}

i64 lx_sys_madvise(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return 0;
}

/* Exit: give every frame back is done by paging_free_dir; nothing else to do. */
