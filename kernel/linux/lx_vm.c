/* CareOS kernel/linux/lx_vm.c -- Linux address spaces: demand paging and
 * copy-on-write.
 *
 * A region in vm->mm says what may be mapped; a page gets a frame the first
 * time it is touched (by the program, through lx_fault, or by the kernel,
 * through lx_fault_in before a user copy). Every user frame is owned through
 * pageref.h; a page marked PTE_LX_COW is shared read-only until a write
 * copies it (or, when it has a single owner left, simply makes it writable). */
#include "lx.h"
#include "pageref.h"
#include "pcache.h"
#include "lx_vfs.h"

#define PG 0x1000ULL
#define FRAME_OF(pte) ((u32)(((pte) & 0x000FFFFFFFFFF000ULL) / PAGE_SIZE))

lx_vm_t *lx_vm_current(void) {
    lx_proc_t *p = lx_proc_current();
    return p ? p->vm : 0;
}

/* A region pointing at a file holds the node (lx_mm.c calls this). */
static void file_ref(void *file, int delta) {
    if (delta > 0) lx_node_hold((lx_node_t *)file); else lx_node_put((lx_node_t *)file);
}

lx_vm_t *lx_vm_new(void) {
    lx_vm_t *vm = (lx_vm_t *)kmalloc(sizeof *vm);
    if (!vm) return 0;
    kmemset(vm, 0, sizeof *vm);
    vm->dir = paging_create_dir();
    if (!vm->dir) { kfree(vm); return 0; }
    lx_mm_reset(&vm->mm);
    vm->mm.file_ref = file_ref;
    vm->refs = 1;
    return vm;
}

bool lx_vm_low(lx_vm_t *vm) {
    u32 fr = pmm_alloc_frame();
    if (fr == (u32)~0u) return false;
    u64 *dir = (u64 *)vm->dir, *twin = (u64 *)((u64)fr * PAGE_SIZE);
    kmemset(twin, 0, PAGE_SIZE);
    twin[ALIAS_SLOT] = dir[ALIAS_SLOT];
    twin[LOW_TWIN] = (u64)dir | 2;                       /* the rest: smp.c, each time it is used */
    dir[LOW_TWIN] = (u64)twin;
    return true;
}

lx_vm_t *lx_vm_get(lx_vm_t *vm) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    vm->refs++;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return vm;
}

static void put_leaf(u64 pte) { page_ref_put(FRAME_OF(pte)); }

void lx_vm_put(lx_vm_t *vm) {
    if (!vm) return;
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    u32 left = --vm->refs;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (left) return;
    if (low_has((u64)vm->dir)) pmm_free_frame((u32)(((u64 *)vm->dir)[LOW_TWIN] / PAGE_SIZE));
    paging_free_user(vm->dir, put_leaf);
    lx_mm_release(&vm->mm);
    kfree(vm);
}

#define region_at lx_mm_at

/* Not again and again when there is nothing left to give. */
bool lx_reclaim(u64 frames) {
    static u32 s_dry; static bool dry;
    if (frames > pmm_ram_mib() * 256ULL || (dry && timer_ms() - s_dry < 200)) return false;
    u32 got = pc_shrink((u32)frames + 4096);
    if (got < frames + 4096) got += lx_home_shrink();
    if ((dry = got < 256)) s_dry = timer_ms();
    u64 left = pmm_free_count();
    return left > LX_RESERVE_FRAMES && frames <= left - LX_RESERVE_FRAMES;
}

static u32 new_frame(void) {
    if (!lx_can_commit(PAGE_SIZE)) return (u32)~0u;
    u32 fr = pmm_alloc_frame_high();
    if (fr == (u32)~0u) return fr;
    kmemset((void *)((u64)fr * PAGE_SIZE), 0, PAGE_SIZE);
    page_ref_get(fr);
    return fr;
}

u8 *lx_vm_map_new(lx_vm_t *vm, u64 va, bool rw) {
    va &= ~(PG - 1);
    u64 *pte = paging_pte(vm->dir, va);
    if (pte && (*pte & PTE_PRESENT)) {                 /* page shared by two segments */
        if (rw) { *pte |= PTE_RW; __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory"); }
        return (u8 *)(uintptr_t)(*pte & 0x000FFFFFFFFFF000ULL);
    }
    u32 fr = new_frame();
    if (fr == (u32)~0u) return 0;
    if (paging_map(vm->dir, va, (u64)fr * PAGE_SIZE, PTE_PRESENT | PTE_USER | (rw ? PTE_RW : 0u)) != 0) {
        page_ref_put(fr);
        return 0;
    }
    return (u8 *)(uintptr_t)((u64)fr * PAGE_SIZE);
}

/* Address space nothing was ever put in is passed over a table at a time: programs reserve gigabytes. */
/* No page table at va: the next address that may have one. */
static u64 skip(lx_vm_t *vm, u64 va) {
    u64 l = ((const u64 *)vm->dir)[va >> 39 & 511], step = 1ULL << 39;
    if (l & PTE_PRESENT) step = ((const u64 *)(l & 0x000FFFFFFFFFF000ULL))[va >> 30 & 511] & PTE_PRESENT ? 1ULL << 21 : 1ULL << 30;
    return (va & ~(step - 1)) + step;
}
void lx_vm_unmap(lx_vm_t *vm, u64 va, u64 end) {
    u64 irq = lx_irq_save(); u32 who = 0; bool still = false;       /* threads of it on other processors wait meanwhile */
    while (va < end) {
        u64 *pte = paging_pte(vm->dir, va);
        if (!pte) { va = skip(vm, va); continue; }
        if (*pte & PTE_PRESENT) {
            if (!still) { still = true; who = smp_vm_stop((u64)vm->dir); }
            u32 fr = FRAME_OF(*pte);
            *pte = 0;
            __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
            page_ref_put(fr);
        }
        va += PG;
    }
    smp_vm_go(who);
    lx_irq_restore(irq);
}

/* PROT_NONE keeps the page readable (phase-1 ruling: contents survive a later
 * mprotect back; guard pages are not enforced). A COW page stays read-only. */
void lx_vm_set_prot(lx_vm_t *vm, u64 va, u64 end, u32 prot) {
    u64 irq = lx_irq_save(); u32 who = 0; bool still = false;
    while (va < end) {
        u64 *pte = paging_pte(vm->dir, va);
        if (!pte) { va = skip(vm, va); continue; }
        if (*pte & PTE_PRESENT) {
            bool rw = (prot & LX_PROT_W) && !(*pte & PTE_LX_COW);
            if (!rw && (*pte & PTE_RW) && !still) { still = true; who = smp_vm_stop((u64)vm->dir); }
            *pte = rw ? (*pte | PTE_RW) : (*pte & ~(u64)PTE_RW);
            __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
        }
        va += PG;
    }
    smp_vm_go(who);
    lx_irq_restore(irq);
}

const lx_region_t *lx_vm_region(lx_vm_t *vm, u64 va) { return region_at(&vm->mm, lx_addr(vm, va)); }

#define NEED_PAGE 1

/* Make page va (inside a region allowing the access) usable; 0 or -LX_EFAULT/-LX_ENOMEM.
 * A file page not yet in hand returns NEED_PAGE with *node / *index set: the
 * caller fetches it with interrupts on (it may read the disk) and calls again
 * with *have holding that frame. A read fault maps that frame itself (the page
 * cache's: read-only and copy-on-write, or as the region allows for MAP_SHARED
 * on a shared_ok node), taking over the caller's reference (*have = ~0u);
 * a write fault on a private mapping gets its own copy. */
static int resolve_locked(lx_vm_t *vm, u64 va, bool write, lx_node_t **node, u64 *index, u32 *have) {
    const lx_region_t *rg = region_at(&vm->mm, va);
    if (!rg) return -LX_EFAULT;
    if (write ? !(rg->prot & LX_PROT_W) : !(rg->prot & (LX_PROT_R | LX_PROT_W | LX_PROT_X))) return -LX_EFAULT;
    u64 *pte = paging_pte(vm->dir, va);
    if (!pte || !(*pte & PTE_PRESENT)) {
        lx_node_t *n = (lx_node_t *)rg->file;
        u64 off = rg->foff + (va - rg->start);
        bool want = n && off < n->size;
        if (want && (*have == ~0u || *node != n || *index != off / PG)) {   /* none yet, or the region changed */
            *node = n; *index = off / PG;
            return NEED_PAGE;
        }
        bool shared = want && (rg->flags & 1u) && n->shared_ok;
        if (want && (shared || !write)) {
            u32 fl = PTE_PRESENT | PTE_USER | (shared ? ((rg->prot & LX_PROT_W) ? PTE_RW : 0u) : PTE_LX_COW);
            if (paging_map(vm->dir, va, (u64)*have * PAGE_SIZE, fl) != 0) return -LX_ENOMEM;
            *have = ~0u;                                 /* the page table holds it now */
            return 0;
        }
        u8 *k = lx_vm_map_new(vm, va, (rg->prot & LX_PROT_W) != 0);
        if (!k) return -LX_ENOMEM;
        if (want) {                                      /* a private copy: its bytes, zeroes past EOF */
            u64 len = n->size - off < PG ? n->size - off : PG;
            kmemcpy(k, (const u8 *)((u64)*have * PAGE_SIZE), (size_t)len);
        }
        return 0;
    }
    if (!write || (*pte & PTE_RW)) return 0;           /* already fine (stale TLB entry) */
    if (!(*pte & PTE_LX_COW)) return -LX_EFAULT;
    u32 old = FRAME_OF(*pte);
    if (page_ref_count(old) > 1) {                      /* still shared: take a private copy */
        u32 fr = new_frame();
        if (fr == (u32)~0u) return -LX_ENOMEM;
        kmemcpy((void *)((u64)fr * PAGE_SIZE), (void *)((u64)old * PAGE_SIZE), PAGE_SIZE);
        u32 who = smp_vm_stop((u64)vm->dir);                /* others still read the old one */
        *pte = ((u64)fr * PAGE_SIZE) | (*pte & 0xFFFULL & ~(u64)PTE_LX_COW) | PTE_RW;
        __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
        smp_vm_go(who);
        page_ref_put(old);
    } else {                                             /* last owner: just make it writable */
        *pte = (*pte & ~(u64)PTE_LX_COW) | PTE_RW;
        __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    }
    return 0;
}

/* While the lock is dropped for getpage the region may go, and with it the
 * last reference to its file (an unlinked tmpfs file): the fault holds the
 * node it is reading until it is done with it. */
static int resolve_once(lx_vm_t *vm, u64 va, bool write) {
    lx_node_t *node = 0, *held = 0; u64 index = 0; u32 have = ~0u;
    int rc;
    for (int tries = 0; ; tries++) {
        u64 f = lx_irq_save();
        rc = resolve_locked(vm, va, write, &node, &index, &have);
        if (rc == NEED_PAGE) lx_node_hold(node);         /* taken while the region still holds it */
        lx_irq_restore(f);
        if (held) lx_node_put(held);                     /* the previous round's, compared above */
        held = rc == NEED_PAGE ? node : 0;
        if (rc != NEED_PAGE) break;
        if (have != ~0u) page_ref_put(have);
        have = ~0u;
        if (tries > 8) { rc = -LX_EFAULT; break; }       /* the mapping keeps changing under us */
        if (!node->ops || !node->ops->getpage || (have = node->ops->getpage(node, index)) == ~0u) { rc = lx_can_commit(2 * PAGE_SIZE) ? -LX_EFAULT : -LX_ENOMEM; break; }
    }
    if (have != ~0u) page_ref_put(have);
    if (held) lx_node_put(held);
    return rc;
}
/* No memory left: a program ends to make room (lx_oom) and the page is tried again. */
static int resolve(lx_vm_t *vm, u64 va, bool write) {
    for (;;) {
        int rc = resolve_once(vm, va, write);
        if (rc != -LX_ENOMEM || !lx_oom()) return rc;
    }
}

/* Pages only this address space holds: what its end would give back. Interrupts are off. */
u32 lx_vm_own(lx_vm_t *vm) {
    const u64 at = 0x000FFFFFFFFFF000ULL; u32 n = 0;
    u64 *pml4 = (u64 *)vm->dir;
    for (u64 li = 1; li < 256; li++) {
        if (!(pml4[li] & PTE_PRESENT)) continue;
        u64 *pdpt = (u64 *)(pml4[li] & at);
        for (u64 pi = 0; pi < 512; pi++) {
            if (!(pdpt[pi] & PTE_PRESENT) || (pdpt[pi] & 0x80)) continue;
            u64 *pd = (u64 *)(pdpt[pi] & at);
            for (u64 di = 0; di < 512; di++) {
                if (!(pd[di] & PTE_PRESENT) || (pd[di] & 0x80)) continue;
                u64 *pt = (u64 *)(pd[di] & at);
                for (u64 ti = 0; ti < 512; ti++) if ((pt[ti] & PTE_PRESENT) && page_ref_count(FRAME_OF(pt[ti])) == 1) n++;
            }
        }
    }
    return n;
}

bool lx_fault(registers_t *r, u64 addr, u64 err) {
    (void)r;
    lx_vm_t *vm = lx_vm_current();
    lx_thread_t *t = lx_thread_current();
    if (vm) addr = lx_addr(vm, addr);
    if (!vm || !t || addr < LX_USER_MIN || addr >= LX_USER_MAX) return false;
    t->faults++;                                         /* killed meanwhile, it ends below, with nothing in its hands */
    bool ok = resolve(vm, addr & ~(PG - 1), (err & 2) != 0) == 0;
    t->faults--;
    if (t->doomed && !t->frame && !t->faults) lx_doomed_exit();
    return ok;
}

int lx_fault_in(u64 addr, u64 len, bool write) {
    if (len == 0) return 0;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_EFAULT;
    addr = lx_addr(vm, addr);
    if (addr < LX_USER_MIN || addr + len < addr || addr + len > LX_USER_MAX) return -LX_EFAULT;
    for (u64 va = addr & ~(PG - 1); va < addr + len; va += PG) {
        int rc = resolve(vm, va, write);
        if (rc) return -LX_EFAULT;
    }
    return 0;
}

/* fork: the child gets the same regions and the same frames. Private
 * every private page becomes read-only + COW in both (also one that is
 * read-only now: a later mprotect back to RW must not share writes);
 * MAP_SHARED pages stay writable and shared. Runs with interrupts off so a
 * sibling thread cannot fault or remap pages under the walk. */
lx_vm_t *lx_vm_fork(lx_vm_t *pv) {
    lx_vm_t *c = lx_vm_new();
    if (!c) return 0;
    if (low_has((u64)pv->dir) && !lx_vm_low(c)) { lx_vm_put(c); return 0; }
    u64 irq = lx_irq_save();
    u32 who = smp_vm_stop((u64)pv->dir);
    if (lx_mm_copy(&c->mm, &pv->mm)) { smp_vm_go(who); lx_irq_restore(irq); lx_vm_put(c); return 0; }
    u64 *pml4 = (u64 *)pv->dir;
    for (u64 li = 1; li < 256; li++) {
        if (!(pml4[li] & PTE_PRESENT)) continue;
        u64 *pdpt = (u64 *)(pml4[li] & 0x000FFFFFFFFFF000ULL);
        for (u64 pi = 0; pi < 512; pi++) {
            if (!(pdpt[pi] & PTE_PRESENT) || (pdpt[pi] & 0x80)) continue;
            u64 *pd = (u64 *)(pdpt[pi] & 0x000FFFFFFFFFF000ULL);
            for (u64 di = 0; di < 512; di++) {
                if (!(pd[di] & PTE_PRESENT) || (pd[di] & 0x80)) continue;
                u64 *pt = (u64 *)(pd[di] & 0x000FFFFFFFFFF000ULL);
                for (u64 ti = 0; ti < 512; ti++) {
                    u64 e = pt[ti];
                    if (!(e & PTE_PRESENT)) continue;
                    u64 va = (li << 39) | (pi << 30) | (di << 21) | (ti << 12);
                    const lx_region_t *rg = region_at(&pv->mm, va);
                    bool shared = rg && (rg->flags & 1u) && !(rg->flags & LX_REGION_BRK);   /* MAP_SHARED */
                    if (!shared) { e = (e & ~(u64)PTE_RW) | PTE_LX_COW; pt[ti] = e; }
                    page_ref_get(FRAME_OF(e));
                    if (paging_map(c->dir, va, e & 0x000FFFFFFFFFF000ULL, (u32)(e & 0xFFFu)) != 0) {
                        page_ref_put(FRAME_OF(e));
                        paging_switch_dir((pde_t *)task_current_cr3());
                        smp_vm_go(who);
                        lx_irq_restore(irq);
                        lx_vm_put(c);
                        return 0;
                    }
                }
            }
        }
    }
    paging_switch_dir((pde_t *)task_current_cr3());     /* the parent's PTEs lost RW: flush */
    smp_vm_go(who);
    lx_irq_restore(irq);
    return c;
}

/* Write into an address space that is not the current one (CLONE_CHILD_SETTID). */
int lx_vm_copy_out(lx_vm_t *vm, u64 uaddr, const void *src, u32 len) {
    const u8 *s = (const u8 *)src;
    uaddr = lx_addr(vm, uaddr);
    while (len) {
        u64 va = uaddr & ~(PG - 1);
        if (uaddr < LX_USER_MIN || uaddr >= LX_USER_MAX) return -LX_EFAULT;
        u64 f = 0, *pte = 0;
        for (int tries = 0; ; tries++) {              /* resolved (maybe reading the file), then checked and copied as one step */
            if (tries > 8 || resolve(vm, va, true)) return -LX_EFAULT;
            f = lx_irq_save();
            pte = paging_pte(vm->dir, va);
            if (pte && (*pte & PTE_PRESENT) && (*pte & PTE_RW)) break;
            lx_irq_restore(f);
        }
        u32 n = (u32)(PG - (uaddr & (PG - 1)));
        if (n > len) n = len;
        kmemcpy((u8 *)(uintptr_t)((*pte & 0x000FFFFFFFFFF000ULL) + (uaddr & (PG - 1))), s, n);
        lx_irq_restore(f);
        uaddr += n; s += n; len -= n;
    }
    return 0;
}

/* Present user pages (VmRSS). Interrupts off: a sibling may be faulting. */
u64 lx_vm_rss_pages(lx_vm_t *vm) {
    u64 n = 0, irq = lx_irq_save();
    u64 *pml4 = (u64 *)vm->dir;
    for (u64 li = 1; li < 256; li++) {
        if (!(pml4[li] & PTE_PRESENT)) continue;
        u64 *pdpt = (u64 *)(pml4[li] & 0x000FFFFFFFFFF000ULL);
        for (u64 pi = 0; pi < 512; pi++) {
            if (!(pdpt[pi] & PTE_PRESENT) || (pdpt[pi] & 0x80)) continue;
            u64 *pd = (u64 *)(pdpt[pi] & 0x000FFFFFFFFFF000ULL);
            for (u64 di = 0; di < 512; di++) {
                if (!(pd[di] & PTE_PRESENT) || (pd[di] & 0x80)) continue;
                u64 *pt = (u64 *)(pd[di] & 0x000FFFFFFFFFF000ULL);
                for (u64 ti = 0; ti < 512; ti++) if (pt[ti] & PTE_PRESENT) n++;
            }
        }
    }
    lx_irq_restore(irq);
    return n;
}
