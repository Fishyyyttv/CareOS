/* CareOS kernel/linux/lx_exec.c -- start a Linux program from a VFS file.
 * Only pages holding file bytes and the initial stack image get frames here;
 * everything else is filled on first touch (lx_vm.c). */
#include "lx.h"

#define LX_STACK_IMG   (64u * 1024u)

const char *lx_exec_error(int code) {
    switch (code) {
    case LX_E_NOTELF:  return "not an x86-64 Linux program";
    case LX_E_CAREOS:  return "this is a CareOS program; use `native run`";
    case LX_E_INTERP:  return "its dynamic loader is missing (is the CareOS-Linux disk attached?)";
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

/* The dynamic loader a program names, from the guest root; held. */
static lx_node_t *interp_node(const char *interp) {
    char *canon = (char *)kmalloc(LX_PATH_MAX);
    if (!canon) return 0;
    lx_node_t *n = 0;
    int rc = lx_walk(0, "/", interp, 0, &n, canon, 0);
    kfree(canon);
    if (rc) return 0;
    if (n->type != LX_NT_REG) { lx_node_put(n); return 0; }
    return n;
}

/* The whole file in the heap (the ELF loader reads headers and segment bytes
 * from it). Task 5 of phase 3 maps file pages from the page cache instead. */
static u8 *slurp(lx_node_t *n) {
    if (!n || n->type != LX_NT_REG || !n->ops || !n->ops->read || n->size < 64 || n->size > LX_IMAGE_MAX) return 0;
    u8 *b = (u8 *)kmalloc((u32)n->size);
    if (!b) return 0;
    u64 done = 0;
    while (done < n->size) {
        i64 r = n->ops->read(n, done, b + done, n->size - done);
        if (r <= 0) { kfree(b); return 0; }
        done += (u64)r;
    }
    return b;
}

static void map_plan(lx_vm_t *vm, const lx_plan_t *p) {
    for (u32 i = 0; i < p->nseg; i++)
        lx_mm_insert(&vm->mm, p->seg[i].vaddr & ~0xFFFULL, (p->seg[i].vaddr + p->seg[i].memsz + 0xFFFULL) & ~0xFFFULL,
                     p->seg[i].prot, 0);
}

static u32 cpuid1_edx(void) { u32 a = 1, b, c = 0, d; __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); return d; }

/* Build a program image in a fresh address space: segments, stack, auxv. */
int lx_image_build(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp,
                   u32 uid, lx_vm_t **vm_out, u64 *entry, u64 *rsp_out) {
    u8 *fdata = slurp(f), *idata = 0;
    if (!fdata) return LX_E_NOTELF;
    lx_plan_t plan, iplan;
    lx_plan_t *pl = &plan, *ip = &iplan;
    int rc = lx_elf_plan(fdata, f->size, pl);
    lx_node_t *in = 0;
    if (!rc && pl->interp[0]) {                         /* a dynamic program: its loader runs first */
        in = interp_node(pl->interp);
        idata = slurp(in);
        rc = idata ? lx_elf_plan(idata, in->size, ip) : LX_E_INTERP;
        if (!rc && (ip->base == 0 || ip->interp[0])) rc = LX_E_BAD;   /* the loader: ET_DYN, itself static */
    }
    if (!rc) {   /* refuse up front what would eat the memory CareOS keeps for itself */
        u64 need = LX_STACK_IMG;
        for (u32 i = 0; i < pl->nseg; i++) need += pl->seg[i].filesz + PAGE_SIZE;
        if (in) for (u32 i = 0; i < ip->nseg; i++) need += ip->seg[i].filesz + PAGE_SIZE;
        if (!lx_can_commit(need)) rc = -LX_ENOMEM;
    }
    lx_vm_t *vm = rc ? 0 : lx_vm_new();
    if (!rc && !vm) rc = -LX_ENOMEM;
    if (!rc) {
        map_plan(vm, pl);
        lx_mm_insert(&vm->mm, LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_TOP, LX_PROT_R | LX_PROT_W, 0);
        vm->mm.brk_start = vm->mm.brk_cur = pl->brk_start;
        rc = load_segments(vm, pl, fdata);
    }
    u64 ibase = 0;
    if (!rc && in) {                                    /* the loader goes below the mmap area */
        u64 span = 0;
        for (u32 i = 0; i < ip->nseg; i++) {
            u64 e = ip->seg[i].vaddr + ip->seg[i].memsz - ip->base;
            if (e > span) span = e;
        }
        ibase = lx_mm_pick(&vm->mm, 0, span, false);
        if (ibase == LX_MAP_FAIL) rc = -LX_ENOMEM;
        if (!rc) rc = lx_elf_plan_base(idata, in->size, ibase, ip);
        if (!rc) { map_plan(vm, ip); rc = load_segments(vm, ip, idata); }
    }
    u64 ientry = in ? ip->entry : 0;
    kfree(fdata);
    if (idata) kfree(idata);
    if (in) lx_node_put(in);
    if (rc) { if (vm) lx_vm_put(vm); return rc; }

    const user_t *u = user_get_by_uid(uid);
    u32 gid = u ? u->gid : uid;
    lx_auxv_t aux[] = {
        {3, plan.phdr_vaddr}, {4, plan.phentsize}, {5, plan.phnum}, {6, PAGE_SIZE},
        {7, ibase}, {8, 0}, {9, plan.entry}, {11, uid}, {12, uid}, {13, gid}, {14, gid},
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
    *vm_out = vm; *entry = ientry ? ientry : plan.entry; *rsp_out = rsp;
    return 0;
}

int lx_exec_vfs(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp, int session,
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
