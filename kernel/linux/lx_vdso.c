/* CareOS kernel/linux/lx_vdso.c -- puts the vDSO (kernel/linux/vdso/) into Linux
 * programs and keeps its clock. The frames are the same in every program and
 * belong to the kernel for good. */
#include "lx.h"
#include "lx_vdso.h"
#include "pageref.h"

extern const u8 lx_vdso_start[], lx_vdso_end[];
#define PAGES 2u                                             /* room for the library */
static u8 s_page[(1 + PAGES) * PAGE_SIZE] __attribute__((aligned(4096)));
#define VV ((lx_vvar_t *)s_page)
static bool s_ok;

/* drivers/timer.c, at every tick, interrupts off. */
void lx_vdso_tick(u64 tsc, u64 us, u32 per_us, u32 tick_us) {
    lx_vvar_t *v = VV;
    v->seq++; __asm__ volatile ("" ::: "memory");
    v->tsc = tsc; v->us = us; v->per_us = per_us; v->tick_us = tick_us;
    __asm__ volatile ("" ::: "memory"); v->seq++;
}
void lx_vdso_init(void) {
    u32 n = (u32)(lx_vdso_end - lx_vdso_start);
    if (n > PAGES * PAGE_SIZE) { serial_write("[linux] the vDSO is too large\n"); return; }
    kmemcpy(s_page + PAGE_SIZE, lx_vdso_start, n);
    for (u32 i = 0; i <= PAGES; i++) page_ref_get((u32)((u64)(uintptr_t)s_page / PAGE_SIZE) + i);        /* ours: never the last */
    s_ok = true;
}
/* Into a new address space; where the library begins (AT_SYSINFO_EHDR), or 0: it does without. */
u64 lx_vdso_map(lx_vm_t *vm) {
    if (!s_ok) return 0;
    if (!VV->epoch_us) {
        (void)lx_realtime_ms();                              /* the first call reads the clock chip */
        u64 f = lx_irq_save(), e = lx_realtime_ms() - timer_ms();
        VV->seq++; __asm__ volatile ("" ::: "memory"); VV->epoch_us = e * 1000; __asm__ volatile ("" ::: "memory"); VV->seq++;
        lx_irq_restore(f);
    }
    u64 at = lx_mm_pick(&vm->mm, 0, (1 + PAGES) * PAGE_SIZE, false);
    if (at == LX_MAP_FAIL || lx_mm_insert(&vm->mm, at, at + PAGE_SIZE, LX_PROT_R, 0)) return 0;
    if (lx_mm_insert(&vm->mm, at + PAGE_SIZE, at + (1 + PAGES) * PAGE_SIZE, LX_PROT_R | LX_PROT_X, 0)) return 0;
    for (u32 i = 0; i <= PAGES; i++) {
        u64 pa = (u64)(uintptr_t)s_page + i * PAGE_SIZE;
        if (paging_map(vm->dir, at + i * PAGE_SIZE, pa, PTE_PRESENT | PTE_USER | PTE_LX_COW)) return 0;
        page_ref_get((u32)(pa / PAGE_SIZE));
    }
    return at + PAGE_SIZE;
}
/* For /proc/<pid>/maps. Interrupts off. */
const char *lx_vdso_name(lx_vm_t *vm, u64 va) {
    u64 *pte = paging_pte(vm->dir, va), pa = pte && (*pte & PTE_PRESENT) ? *pte & 0x000FFFFFFFFFF000ULL : 0;
    return pa == (u64)(uintptr_t)s_page ? "[vvar]" : pa == (u64)(uintptr_t)s_page + PAGE_SIZE ? "[vdso]" : 0;
}
