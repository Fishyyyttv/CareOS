/* CareOS kernel/linux/lx_exec.c -- start a Linux program from a VFS file.
 * Only pages holding file bytes and the initial stack image get frames here;
 * everything else is filled on first touch (lx_vm.c). */
#include "lx.h"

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

/* Task teardown (task_reap): the thread goes, the process when its last thread does. */
void lx_proc_free(void *p) {
    lx_thread_t *t = (lx_thread_t *)p;
    if (!t) return;
    lx_proc_put(t->proc);
    kfree(t);
}

/* Pages that carry file bytes get frames now; the rest of each segment (bss)
 * is filled with zeroes on first touch. */
static int load_segments(lx_vm_t *vm, const lx_plan_t *p, const u8 *data) {
    for (u32 i = 0; i < p->nseg; i++) {
        const lx_seg_t *s = &p->seg[i];
        if (s->filesz == 0) continue;
        u64 first = s->vaddr & ~0xFFFULL, end = (s->vaddr + s->filesz + 0xFFFULL) & ~0xFFFULL;
        for (u64 va = first; va < end; va += PAGE_SIZE) {
            u8 *kva = lx_vm_map_new(vm, va, (s->prot & LX_PROT_W) != 0);
            if (!kva) return -LX_ENOMEM;
            u64 lo = va > s->vaddr ? va : s->vaddr;                 /* file bytes on this page */
            u64 hi = va + PAGE_SIZE < s->vaddr + s->filesz ? va + PAGE_SIZE : s->vaddr + s->filesz;
            if (hi > lo) kmemcpy(kva + (lo - va), data + s->offset + (lo - s->vaddr), (size_t)(hi - lo));
        }
    }
    return 0;
}

static u32 cpuid1_edx(void) { u32 a = 1, b, c = 0, d; __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); return d; }

/* Build a program image in a fresh address space: segments, stack, auxv. */
int lx_image_build(fs_node_t *f, const char *path, const char *const *argv, const char *const *envp,
                   u32 uid, lx_vm_t **vm_out, u64 *entry, u64 *rsp_out) {
    if (!f || f->type != FS_FILE || !f->data) return LX_E_NOTELF;
    lx_plan_t plan;
    int rc = lx_elf_plan((const u8 *)f->data, f->size, &plan);
    if (rc) return rc;
    {   /* refuse up front what would eat the memory CareOS keeps for itself */
        u64 need = LX_STACK_IMG;
        for (u32 i = 0; i < plan.nseg; i++) need += plan.seg[i].filesz + PAGE_SIZE;
        if (!lx_can_commit(need)) return -LX_ENOMEM;
    }

    lx_vm_t *vm = lx_vm_new();
    if (!vm) return -LX_ENOMEM;
    for (u32 i = 0; i < plan.nseg; i++)
        lx_mm_insert(&vm->mm, plan.seg[i].vaddr & ~0xFFFULL, (plan.seg[i].vaddr + plan.seg[i].memsz + 0xFFFULL) & ~0xFFFULL,
                     plan.seg[i].prot, 0);
    lx_mm_insert(&vm->mm, LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_TOP, LX_PROT_R | LX_PROT_W, 0);
    vm->mm.brk_start = vm->mm.brk_cur = plan.brk_start;
    rc = load_segments(vm, &plan, (const u8 *)f->data);
    if (rc) { lx_vm_put(vm); return rc; }

    const user_t *u = user_get_by_uid(uid);
    u32 gid = u ? u->gid : uid;
    lx_auxv_t aux[] = {
        {3, plan.phdr_vaddr}, {4, plan.phentsize}, {5, plan.phnum}, {6, PAGE_SIZE},
        {7, 0}, {8, 0}, {9, plan.entry}, {11, uid}, {12, uid}, {13, gid}, {14, gid},
        {15, 0}, {16, cpuid1_edx()}, {17, 100}, {23, 0}, {26, 0},
    };
    u8 rnd[16]; net_random(rnd, sizeof rnd);
    u8 *img = (u8 *)kmalloc(LX_STACK_IMG);
    if (!img) { lx_vm_put(vm); return -LX_ENOMEM; }
    kmemset(img, 0, LX_STACK_IMG);
    u64 rsp = 0;
    if (lx_stack_build(img, LX_STACK_IMG, LX_STACK_TOP, argv, envp, aux, sizeof aux / sizeof aux[0],
                       rnd, path, &rsp) != 0) {
        kfree(img); lx_vm_put(vm); return -LX_E2BIG_;
    }
    for (u64 off = 0; off < LX_STACK_IMG; off += PAGE_SIZE) {
        u64 va = LX_STACK_TOP - LX_STACK_IMG + off;
        u8 *kva = lx_vm_map_new(vm, va, true);
        if (!kva) { kfree(img); lx_vm_put(vm); return -LX_ENOMEM; }
        kmemcpy(kva, img + off, PAGE_SIZE);
    }
    kfree(img);
    *vm_out = vm; *entry = plan.entry; *rsp_out = rsp;
    return 0;
}

int lx_exec_vfs(fs_node_t *f, const char *path, const char *const *argv, const char *const *envp, int session,
                lx_console_t *con, void (*ready)(int tid, void *ctx), void *ctx) {
    lx_vm_t *vm; u64 entry, rsp;
    int rc = lx_image_build(f, path, argv, envp, (u32)session, &vm, &entry, &rsp);
    if (rc) return rc;

    lx_proc_t *lx = lx_proc_new();
    lx_thread_t *th = (lx_thread_t *)kmalloc(sizeof *th);
    if (!lx || !th) { if (th) kfree(th); if (lx) lx_proc_put(lx); lx_vm_put(vm); return -LX_ENOMEM; }
    kmemset(th, 0, sizeof *th);
    th->proc = lx;
    kstrncpy(lx->exe, path, sizeof lx->exe - 1);
    lx_fd_init(lx);
    lx->vm = vm;
    lx->con = con; if (con) con->refs++;
    lx->nthreads = 1; lx->ppid = 1; lx->root = true;

    const char *name = path;
    for (const char *s = path; *s; s++) if (*s == '/' && s[1]) name = s + 1;
    u64 fl; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    int tid = task_create_user(name, entry, vm->dir, session);
    if (tid >= 0) { task_set_linux(tid, rsp, th); lx->pid = (u32)tid + 1; lx_proc_register(lx); }
    if (tid >= 0 && ready) ready(tid, ctx);         /* before it can be scheduled */
    if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (tid < 0) { lx_proc_free(th); return -LX_ENOMEM; }
    serial_write("[linux] started "); serial_write(path); serial_write("\n");
    return tid;
}
