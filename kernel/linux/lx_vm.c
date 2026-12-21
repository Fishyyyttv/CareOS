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

#define PG 0x1000ULL
#define FRAME_OF(pte) ((u32)(((pte) & 0x000FFFFFFFFFF000ULL) / PAGE_SIZE))

lx_vm_t *lx_vm_current(void) {
    lx_proc_t *p = (lx_proc_t *)task_lx();
    return p ? p->vm : 0;
}

lx_vm_t *lx_vm_new(void) {
    lx_vm_t *vm = (lx_vm_t *)kmalloc(sizeof *vm);
    if (!vm) return 0;
    kmemset(vm, 0, sizeof *vm);
    vm->dir = paging_create_dir();
    if (!vm->dir) { kfree(vm); return 0; }
    lx_mm_reset(&vm->mm);
    vm->refs = 1;
    return vm;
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
    paging_free_user(vm->dir, put_leaf);
    kfree(vm);
}

static const lx_region_t *region_at(const lx_mm_t *mm, u64 va) {
    for (u32 i = 0; i < mm->n; i++)
        if (mm->r[i].start <= va && va < mm->r[i].end) return &mm->r[i];
    return 0;
}

static bool oom_logged;
static u32 new_frame(void) {
    if (!lx_can_commit(PAGE_SIZE)) {
        if (!oom_logged) {
            oom_logged = true;
            serial_write("[linux] out of memory: "); serial_write(task_current()->name); serial_write(" killed\n");
        }
        return (u32)~0u;
    }
    u32 fr = pmm_alloc_frame();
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

void lx_vm_unmap(lx_vm_t *vm, u64 va) {
    u64 *pte = paging_pte(vm->dir, va);
    if (!pte || !(*pte & PTE_PRESENT)) return;
    u32 fr = FRAME_OF(*pte);
    *pte = 0;
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    page_ref_put(fr);
}

/* PROT_NONE keeps the page readable (phase-1 ruling: contents survive a later
 * mprotect back; guard pages are not enforced). A COW page stays read-only. */
void lx_vm_set_prot(lx_vm_t *vm, u64 va, u32 prot) {
    u64 *pte = paging_pte(vm->dir, va);
    if (!pte || !(*pte & PTE_PRESENT)) return;
    bool rw = (prot & LX_PROT_W) && !(*pte & PTE_LX_COW);
    *pte = rw ? (*pte | PTE_RW) : (*pte & ~(u64)PTE_RW);
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
}

/* Make page va (inside a region allowing the access) usable; 0 or -LX_EFAULT/-LX_ENOMEM. */
static int resolve(lx_vm_t *vm, u64 va, bool write) {
    const lx_region_t *rg = region_at(&vm->mm, va);
    if (!rg) return -LX_EFAULT;
    if (write ? !(rg->prot & LX_PROT_W) : !(rg->prot & (LX_PROT_R | LX_PROT_W | LX_PROT_X))) return -LX_EFAULT;
    u64 *pte = paging_pte(vm->dir, va);
    if (!pte || !(*pte & PTE_PRESENT))
        return lx_vm_map_new(vm, va, (rg->prot & LX_PROT_W) != 0) ? 0 : -LX_ENOMEM;
    if (!write || (*pte & PTE_RW)) return 0;           /* already fine (stale TLB entry) */
    if (!(*pte & PTE_LX_COW)) return -LX_EFAULT;
    u32 old = FRAME_OF(*pte);
    if (page_ref_count(old) > 1) {                      /* still shared: take a private copy */
        u32 fr = new_frame();
        if (fr == (u32)~0u) return -LX_ENOMEM;
        kmemcpy((void *)((u64)fr * PAGE_SIZE), (void *)((u64)old * PAGE_SIZE), PAGE_SIZE);
        *pte = ((u64)fr * PAGE_SIZE) | (*pte & 0xFFFULL & ~(u64)PTE_LX_COW) | PTE_RW;
        __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
        page_ref_put(old);
    } else {                                             /* last owner: just make it writable */
        *pte = (*pte & ~(u64)PTE_LX_COW) | PTE_RW;
        __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    }
    return 0;
}

bool lx_fault(registers_t *r, u64 addr, u64 err) {
    (void)r;
    lx_vm_t *vm = lx_vm_current();
    if (!vm || addr < LX_USER_MIN || addr >= LX_USER_MAX) return false;
    return resolve(vm, addr & ~(PG - 1), (err & 2) != 0) == 0;
}

int lx_fault_in(u64 addr, u64 len, bool write) {
    if (len == 0) return 0;
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_EFAULT;
    if (addr < LX_USER_MIN || addr + len < addr || addr + len > LX_USER_MAX) return -LX_EFAULT;
    for (u64 va = addr & ~(PG - 1); va < addr + len; va += PG) {
        int rc = resolve(vm, va, write);
        if (rc) return -LX_EFAULT;
    }
    return 0;
}
