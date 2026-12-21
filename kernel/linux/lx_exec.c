/* CareOS kernel/linux/lx_exec.c -- start a Linux program from a VFS file.
 * Phase 1: frames are allocated eagerly; the stack gets LX_STACK_EAGER of
 * its LX_STACK_SIZE (demand paging arrives in phase 2). */
#include "lx.h"

#define LX_STACK_EAGER (1ULL << 20)
#define LX_STACK_IMG   (64u * 1024u)

const char *lx_exec_error(int code) {
    switch (code) {
    case LX_E_NOTELF:  return "not an x86-64 Linux program";
    case LX_E_CAREOS:  return "this is a CareOS program; use `native run`";
    case LX_E_INTERP:  return "dynamic programs need phase 2 (not supported yet)";
    case LX_E_LOWADDR: return "non-PIE binary at 0x400000 not supported yet";
    case LX_E_BAD:     return "damaged or unsupported ELF file";
    case -LX_ENOMEM:   return "out of memory";
    case -LX_E2BIG_:   return "too many arguments";
    case -LX_EACCES:   return "permission denied";
    default:           return "could not start the program";
    }
}

void lx_proc_free(void *lx) { if (lx) kfree(lx); }

/* Map (or reuse) the user page at va; returns its kernel address or NULL. */
static u8 *map_page(pde_t *dir, u64 va, bool rw) {
    u64 phys = paging_translate(dir, va);
    u32 flags = PTE_PRESENT | PTE_USER | (rw ? PTE_RW : 0u);
    if (phys != ~0ULL) {                          /* page shared by two segments */
        phys &= ~0xFFFULL;
        if (rw && paging_map(dir, va, phys, flags) != 0) return NULL;
        return (u8 *)(uintptr_t)phys;
    }
    u32 frame = pmm_alloc_frame();
    if (frame == (u32)~0u) return NULL;
    u8 *kva = (u8 *)((u64)frame * PAGE_SIZE);
    kmemset(kva, 0, PAGE_SIZE);
    if (paging_map(dir, va, (u64)frame * PAGE_SIZE, flags) != 0) { pmm_free_frame(frame); return NULL; }
    return kva;
}

static int load_segments(pde_t *dir, const lx_plan_t *p, const u8 *data) {
    for (u32 i = 0; i < p->nseg; i++) {
        const lx_seg_t *s = &p->seg[i];
        u64 first = s->vaddr & ~0xFFFULL, end = (s->vaddr + s->memsz + 0xFFFULL) & ~0xFFFULL;
        for (u64 va = first; va < end; va += PAGE_SIZE) {
            u8 *kva = map_page(dir, va, (s->prot & LX_PROT_W) != 0);
            if (!kva) return -LX_ENOMEM;
            u64 lo = va > s->vaddr ? va : s->vaddr;                 /* file bytes on this page */
            u64 hi = va + PAGE_SIZE < s->vaddr + s->filesz ? va + PAGE_SIZE : s->vaddr + s->filesz;
            if (hi > lo) kmemcpy(kva + (lo - va), data + s->offset + (lo - s->vaddr), (size_t)(hi - lo));
        }
    }
    return 0;
}

static u32 cpuid1_edx(void) { u32 a = 1, b, c = 0, d; __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); return d; }

int lx_exec_vfs(fs_node_t *f, const char *path, const char *const *argv, const char *const *envp, int session,
                void (*ready)(int tid, void *ctx), void *ctx) {
    if (!f || f->type != FS_FILE || !f->data) return LX_E_NOTELF;
    lx_plan_t plan;
    int rc = lx_elf_plan((const u8 *)f->data, f->size, &plan);
    if (rc) return rc;
    {   /* refuse up front what would eat the memory CareOS keeps for itself */
        u64 need = LX_STACK_EAGER;
        for (u32 i = 0; i < plan.nseg; i++) need += plan.seg[i].memsz + PAGE_SIZE;
        if (!lx_can_commit(need)) return -LX_ENOMEM;
    }

    pde_t *dir = paging_create_dir();
    if (!dir) return -LX_ENOMEM;
    rc = load_segments(dir, &plan, (const u8 *)f->data);
    for (u64 va = LX_STACK_TOP - LX_STACK_EAGER; rc == 0 && va < LX_STACK_TOP; va += PAGE_SIZE)
        if (!map_page(dir, va, true)) rc = -LX_ENOMEM;
    if (rc) { paging_free_dir(dir); return rc; }

    u32 uid = (u32)session;                          /* the user the program runs as */
    const user_t *u = user_get_by_uid(uid);
    u32 gid = u ? u->gid : uid;
    lx_auxv_t aux[] = {
        {3, plan.phdr_vaddr}, {4, plan.phentsize}, {5, plan.phnum}, {6, PAGE_SIZE},
        {7, 0}, {8, 0}, {9, plan.entry}, {11, uid}, {12, uid}, {13, gid}, {14, gid},
        {15, 0}, {16, cpuid1_edx()}, {17, 100}, {23, 0}, {26, 0},
    };
    u8 rnd[16]; net_random(rnd, sizeof rnd);
    u8 *img = (u8 *)kmalloc(LX_STACK_IMG);
    if (!img) { paging_free_dir(dir); return -LX_ENOMEM; }
    kmemset(img, 0, LX_STACK_IMG);
    u64 rsp = 0;
    if (lx_stack_build(img, LX_STACK_IMG, LX_STACK_TOP, argv, envp, aux, sizeof aux / sizeof aux[0],
                       rnd, path, &rsp) != 0) {
        kfree(img); paging_free_dir(dir); return -LX_E2BIG_;
    }
    for (u64 off = 0; off < LX_STACK_IMG; off += PAGE_SIZE) {
        u64 va = LX_STACK_TOP - LX_STACK_IMG + off;
        kmemcpy((void *)(uintptr_t)(paging_translate(dir, va) & ~0xFFFULL), img + off, PAGE_SIZE);
    }
    kfree(img);

    lx_proc_t *lx = (lx_proc_t *)kmalloc(sizeof *lx);
    if (!lx) { paging_free_dir(dir); return -LX_ENOMEM; }
    kmemset(lx, 0, sizeof *lx);
    kstrncpy(lx->exe, path, sizeof lx->exe - 1);
    lx_fd_init(lx);
    lx_mm_reset(&lx->mm);
    for (u32 i = 0; i < plan.nseg; i++)
        lx_mm_insert(&lx->mm, plan.seg[i].vaddr & ~0xFFFULL, (plan.seg[i].vaddr + plan.seg[i].memsz + 0xFFFULL) & ~0xFFFULL,
                     plan.seg[i].prot, 0);
    lx_mm_insert(&lx->mm, LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_TOP, LX_PROT_R | LX_PROT_W, 0);
    lx->mm.brk_start = lx->mm.brk_cur = plan.brk_start;

    const char *name = path;
    for (const char *s = path; *s; s++) if (*s == '/' && s[1]) name = s + 1;
    u64 fl; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    int tid = task_create_user(name, plan.entry, dir, session);
    if (tid >= 0) task_set_linux(tid, rsp, lx);
    if (tid >= 0 && ready) ready(tid, ctx);         /* before it can be scheduled */
    if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (tid < 0) { kfree(lx); paging_free_dir(dir); return -LX_ENOMEM; }
    serial_write("[linux] started "); serial_write(path); serial_write("\n");
    return tid;
}
