/* =============================================================================
 * CareOS - kernel/smp.c
 * x86-64 SMP bring-up and a small multicore job dispatcher.
 *
 *  1. ACPI: locate RSDP -> RSDT/XSDT -> MADT, collect enabled local-APIC ids.
 *  2. Local APIC (xAPIC MMIO): software-enable, send INIT / SIPI / SIPI.
 *  3. A real-mode trampoline copied to physical 0x8000 takes each AP through
 *     16-bit -> 32-bit PAE -> long mode using the BSP's CR3/CR4/EFER, then
 *     enters smp_ap_main() on a private stack with the BSP's GDT/IDT/PAT.
 *  4. APs run a lock-protected job ring. Interrupts stay disabled on APs
 *     (the PIC/PIT/GUI live on the BSP); the existing preemptive scheduler
 *     therefore still runs on the BSP, and CPU-bound work is offloaded to the
 *     APs through smp_submit()/smp_parallel_for().
 * Built only with `make SMP=1` (-DCAREOS_SMP).
 * ============================================================================= */
#include "smp.h"
#include "kfmt.h"
#include <stdarg.h>

#ifndef CAREOS_SMP
void smp_init(void) {}
u32  smp_cpu_count(void) { return 1; }
u32  smp_cpu_id(void) { return 0; }
int  smp_submit(smp_job_fn fn, void *arg) { (void)fn; (void)arg; return -1; }
void smp_wait_all(void) {}
void smp_parallel_for(u32 n, void (*fn)(void *, u32), void *arg) { for (u32 i = 0; i < n; i++) fn(arg, i); }
u32  smp_jobs_run_on(u32 cpu) { (void)cpu; return 0; }
void smp_selftest(void) {}
#else

#define TRAMP_PHYS   0x8000u
#define AP_STACK_SZ  16384
#define LAPIC_BASE   0xFEE00000u

#define L_ID    0x020
#define L_SVR   0x0F0
#define L_ICRL  0x300
#define L_ICRH  0x310
#define L_LINT0 0x350
#define L_LINT1 0x360

extern void cpu_load_tables(void);

/* ---- trampoline (assembled into .rodata, copied to TRAMP_PHYS) ------------ */
#define TD(off) "(0x8000 + (smp_tramp_data - smp_tramp_start) + " #off ")"
__asm__(
    ".section .rodata\n"
    ".balign 16\n"
    ".global smp_tramp_start\n.global smp_tramp_end\n.global smp_tramp_data\n"
    "smp_tramp_start:\n"
    ".code16\n"
    "    cli\n"
    "    cld\n"
    "    xorw %ax, %ax\n"
    "    movw %ax, %ds\n"
    "    lgdtl (0x8000 + (smp_tramp_gdtr - smp_tramp_start))\n"
    "    movl %cr0, %eax\n"
    "    orl  $1, %eax\n"
    "    movl %eax, %cr0\n"
    "    ljmpl $0x08, $(0x8000 + (smp_tramp_pm - smp_tramp_start))\n"
    ".code32\n"
    "smp_tramp_pm:\n"
    "    movw $0x10, %ax\n"
    "    movw %ax, %ds\n"
    "    movw %ax, %es\n"
    "    movw %ax, %ss\n"
    "    movl " TD(8) ", %eax\n"          /* cr4 */
    "    movl %eax, %cr4\n"
    "    movl " TD(0) ", %eax\n"          /* cr3 */
    "    movl %eax, %cr3\n"
    "    movl $0xC0000080, %ecx\n"
    "    movl " TD(12) ", %eax\n"         /* efer (low) */
    "    xorl %edx, %edx\n"
    "    orl  $0x100, %eax\n"             /* LME */
    "    wrmsr\n"
    "    movl %cr0, %eax\n"
    "    orl  $0x80000001, %eax\n"        /* PG | PE */
    "    movl %eax, %cr0\n"
    "    ljmpl $0x18, $(0x8000 + (smp_tramp_lm - smp_tramp_start))\n"
    ".code64\n"
    "smp_tramp_lm:\n"
    "    movw $0x10, %ax\n"
    "    movw %ax, %ds\n"
    "    movw %ax, %es\n"
    "    movw %ax, %ss\n"
    "    movl " TD(4) ", %eax\n"          /* stack top (< 4 GiB) */
    "    movq %rax, %rsp\n"
    "    xorq %rbp, %rbp\n"
    "    movl " TD(16) ", %eax\n"         /* entry (< 4 GiB) */
    "    callq *%rax\n"
    "1:  hlt\n"
    "    jmp 1b\n"
    ".balign 8\n"
    "smp_tramp_gdt:\n"
    "    .quad 0\n"
    "    .quad 0x00CF9A000000FFFF\n"      /* 0x08 32-bit code */
    "    .quad 0x00CF92000000FFFF\n"      /* 0x10 data */
    "    .quad 0x00AF9A000000FFFF\n"      /* 0x18 64-bit code */
    "smp_tramp_gdtr:\n"
    "    .word 31\n"
    "    .long 0x8000 + (smp_tramp_gdt - smp_tramp_start)\n"
    ".balign 8\n"
    "smp_tramp_data:\n"
    "    .long 0, 0, 0, 0, 0, 0, 0, 0\n"  /* cr3, stack, cr4, efer, entry */
    "smp_tramp_end:\n"
    ".text\n");

extern const u8 smp_tramp_start[], smp_tramp_end[], smp_tramp_data[];

/* ---- state ---------------------------------------------------------------- */
static u8   cpu_lapic_id[SMP_MAX_CPUS];
static u32  n_madt_cpus;
static volatile u32 n_online = 1;
static volatile u32 ap_started_flag;
static u8   ap_stacks[SMP_MAX_CPUS][AP_STACK_SZ] __attribute__((aligned(16)));
static volatile u8 *lapic;
static u32  bsp_lapic_id;
static u64  bsp_pat;
static volatile u32 jobs_on[SMP_MAX_CPUS];
static u8   lapic_to_cpu[256];

static void smp_log(const char *fmt, ...) {    char b[160]; va_list ap; va_start(ap, fmt);    kfmt_vformat(b, sizeof b, fmt, ap); va_end(ap);    serial_write(b);}
static inline u32 lrd(u32 r) { return *(volatile u32 *)(lapic + r); }
static inline void lwr(u32 r, u32 v) { *(volatile u32 *)(lapic + r) = v; }
static inline u64 rdmsr64(u32 m) { u32 l, h; __asm__ volatile("rdmsr" : "=a"(l), "=d"(h) : "c"(m)); return ((u64)h << 32) | l; }
static inline void wrmsr64(u32 m, u64 v) { __asm__ volatile("wrmsr" : : "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

u32 smp_cpu_id(void) {
    if (!lapic || n_online == 1) return 0;
    return lapic_to_cpu[(lrd(L_ID) >> 24) & 0xFF];
}
u32 smp_cpu_count(void) { return n_online; }
u32 smp_jobs_run_on(u32 cpu) { return cpu < SMP_MAX_CPUS ? jobs_on[cpu] : 0; }

/* ---- job ring ------------------------------------------------------------- */
#define RING 64
typedef struct { smp_job_fn fn; void *arg; } job_t;
static job_t ring[RING];
static volatile u32 r_head, r_tail;      /* guarded by ring_lock */
static volatile int ring_lock;
static volatile u32 jobs_pending;        /* submitted - completed */

static inline void rl_lock(void)   { while (__sync_lock_test_and_set(&ring_lock, 1)) __asm__ volatile("pause"); }
static inline void rl_unlock(void) { __sync_lock_release(&ring_lock); }

int smp_submit(smp_job_fn fn, void *arg) {
    if (n_online < 2 || !fn) return -1;
    int rc = -1;
    rl_lock();
    if (r_head - r_tail < RING) {
        ring[r_head % RING].fn = fn; ring[r_head % RING].arg = arg;
        r_head++;
        __sync_fetch_and_add(&jobs_pending, 1);
        rc = 0;
    }
    rl_unlock();
    return rc;
}

static int take_job(job_t *out) {
    int got = 0;
    if (r_head == r_tail) return 0;
    rl_lock();
    if (r_head != r_tail) { *out = ring[r_tail % RING]; r_tail++; got = 1; }
    rl_unlock();
    return got;
}

void smp_wait_all(void) {
    job_t j;
    /* the BSP helps drain the queue rather than idling */
    while (jobs_pending) {
        if (take_job(&j)) { j.fn(j.arg); __sync_fetch_and_add(&jobs_on[0], 1); __sync_fetch_and_sub(&jobs_pending, 1); }
        else __asm__ volatile("pause");
    }
}

typedef struct { void (*fn)(void *, u32); void *arg; u32 lo, hi; } pfor_t;
static void pfor_job(void *p) { pfor_t *c = p; for (u32 i = c->lo; i < c->hi; i++) c->fn(c->arg, i); }

void smp_parallel_for(u32 n, void (*fn)(void *, u32), void *arg) {
    u32 cpus = n_online;
    if (cpus < 2 || n < 2) { for (u32 i = 0; i < n; i++) fn(arg, i); return; }
    static pfor_t chunks[SMP_MAX_CPUS];
    u32 per = (n + cpus - 1) / cpus, used = 0;
    for (u32 lo = 0; lo < n; lo += per, used++) {
        chunks[used].fn = fn; chunks[used].arg = arg;
        chunks[used].lo = lo; chunks[used].hi = lo + per < n ? lo + per : n;
        if (smp_submit(pfor_job, &chunks[used])) pfor_job(&chunks[used]);
    }
    smp_wait_all();
}

/* ---- AP entry (runs on the AP stack, 64-bit, IF=0) ------------------------- */
void smp_ap_main(void) {
    cpu_load_tables();
    wrmsr64(0x277, bsp_pat);
    lwr(L_SVR, lrd(L_SVR) | 0x1FF);                   /* enable local APIC, spurious vector 0xFF */
    u32 me = lapic_to_cpu[(lrd(L_ID) >> 24) & 0xFF];
    __sync_fetch_and_add(&n_online, 1);
    ap_started_flag = 1;
    job_t j;
    { extern void cpustat_ap_start(u32, u64); u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); cpustat_ap_start(me, ((u64)hi << 32) | lo); }
    for (;;) {
        if (take_job(&j)) {
            u32 l0, h0, l1, h1;
            __asm__ volatile("rdtsc" : "=a"(l0), "=d"(h0));
            j.fn(j.arg);
            __asm__ volatile("rdtsc" : "=a"(l1), "=d"(h1));
            { extern void cpustat_ap_busy(u32, u64); cpustat_ap_busy(me, (((u64)h1 << 32) | l1) - (((u64)h0 << 32) | l0)); }
            __sync_fetch_and_add(&jobs_on[me], 1);
            __sync_fetch_and_sub(&jobs_pending, 1);
        } else {
            __asm__ volatile("pause");
        }
    }
}

/* ---- ACPI ----------------------------------------------------------------- */
typedef struct { char sig[4]; u32 len; u8 rev, csum; char oem[6], oemt[8]; u32 oemrev, cid, crev; } __attribute__((packed)) sdt_t;

static int mem_eq(const void *a, const void *b, u32 n) {
    const u8 *x = a, *y = b; for (u32 i = 0; i < n; i++) if (x[i] != y[i]) return 0; return 1;
}
static int sum_ok(const void *p, u32 n) { u8 s = 0; for (u32 i = 0; i < n; i++) s += ((const u8 *)p)[i]; return s == 0; }

static const u8 *find_rsdp(void) {
    u32 ebda = (u32)(*(volatile u16 *)0x40E) << 4;
    u32 lo[2] = { ebda, 0xE0000 }, hi[2] = { ebda + 1024, 0x100000 };
    for (int r = 0; r < 2; r++) {
        if (r == 0 && (ebda < 0x80000 || ebda >= 0xA0000)) continue;
        for (u32 a = lo[r]; a + 20 <= hi[r]; a += 16)
            if (mem_eq((const void *)(uintptr_t)a, "RSD PTR ", 8) && sum_ok((const void *)(uintptr_t)a, 20))
                return (const u8 *)(uintptr_t)a;
    }
    return NULL;
}

static const sdt_t *find_table(const u8 *rsdp, const char *sig) {
    u8 rev = rsdp[15];
    u32 rsdt = *(const u32 *)(rsdp + 16);
    if (rev >= 2) {
        u64 x = *(const u64 *)(rsdp + 24);
        if (x && x < 0x100000000ULL) {
            const sdt_t *h = (const sdt_t *)(uintptr_t)x;
            u32 n = (h->len - sizeof(sdt_t)) / 8;
            const u64 *e = (const u64 *)(h + 1);
            for (u32 i = 0; i < n; i++)
                if (e[i] < 0x100000000ULL && mem_eq((const void *)(uintptr_t)e[i], sig, 4)) return (const sdt_t *)(uintptr_t)e[i];
            return NULL;
        }
    }
    if (!rsdt) return NULL;
    const sdt_t *h = (const sdt_t *)(uintptr_t)rsdt;
    u32 n = (h->len - sizeof(sdt_t)) / 4;
    const u32 *e = (const u32 *)(h + 1);
    for (u32 i = 0; i < n; i++)
        if (mem_eq((const void *)(uintptr_t)e[i], sig, 4)) return (const sdt_t *)(uintptr_t)e[i];
    return NULL;
}

static void parse_madt(const sdt_t *m) {
    const u8 *p = (const u8 *)(m + 1) + 8, *end = (const u8 *)m + m->len;
    while (p + 2 <= end) {
        u8 type = p[0], len = p[1];
        if (len < 2) break;
        if (type == 0 && len >= 8 && (p[4] & 3) && n_madt_cpus < SMP_MAX_CPUS)   /* enabled | online-capable */
            cpu_lapic_id[n_madt_cpus++] = p[3];
        p += len;
    }
}

static void icr_send(u32 apic_id, u32 low) {
    lwr(L_ICRH, apic_id << 24);
    lwr(L_ICRL, low);
    for (u32 i = 0; i < 1000000 && (lrd(L_ICRL) & (1u << 12)); i++) __asm__ volatile("pause");
}

static void delay_us(u32 us) {                 /* interrupt-independent delay: port 0x80 write ~1us */
    for (u32 i = 0; i < us; i++) __asm__ volatile("outb %%al, $0x80" : : "a"(0));
}

void smp_init(void) {
    const u8 *rsdp = find_rsdp();
    if (!rsdp) { serial_write("[smp] no ACPI RSDP, staying single-core\n"); return; }
    const sdt_t *madt = find_table(rsdp, "APIC");
    if (!madt) { serial_write("[smp] no MADT, staying single-core\n"); return; }
    parse_madt(madt);
    smp_log("[smp] MADT: %u CPU(s)\n", n_madt_cpus);
    /* VirtualBox runs a machine's clocks on its last processor: busy there, time
     * stands still. It does not always say that it is one, so the last processor
     * is left alone wherever there are more than two. */
    if (n_madt_cpus > 2) n_madt_cpus--;
    if (n_madt_cpus < 2) return;

    paging_map_mmio(LAPIC_BASE, 0x1000);
    lapic = (volatile u8 *)(uintptr_t)LAPIC_BASE;
    bsp_lapic_id = (lrd(L_ID) >> 24) & 0xFF;
    smp_log("[smp] as the firmware left it: svr %x lint0 %x lint1 %x\n", lrd(L_SVR), lrd(L_LINT0), lrd(L_LINT1));
    /* The old interrupt controller keeps reaching this processor, through its
     * local one ("virtual wire"): not every firmware sets that up. */
    lwr(L_SVR, lrd(L_SVR) | 0x1FF);
    lwr(L_LINT0, 0x700);                              /* ExtINT */
    lwr(L_LINT1, 0x400);                              /* NMI */
    bsp_pat = rdmsr64(0x277);

    for (u32 i = 0; i < n_madt_cpus; i++) lapic_to_cpu[cpu_lapic_id[i]] = (u8)i;
    /* give the BSP index 0 regardless of its position in the MADT */
    u32 bi = lapic_to_cpu[bsp_lapic_id];
    if (bi != 0) {
        u8 other = cpu_lapic_id[0];
        cpu_lapic_id[bi] = other; cpu_lapic_id[0] = (u8)bsp_lapic_id;
        lapic_to_cpu[bsp_lapic_id] = 0; lapic_to_cpu[other] = (u8)bi;
    }

    u32 tlen = (u32)(smp_tramp_end - smp_tramp_start);
    kmemcpy((void *)(uintptr_t)TRAMP_PHYS, smp_tramp_start, tlen);
    u32 *td = (u32 *)(uintptr_t)(TRAMP_PHYS + (u32)(smp_tramp_data - smp_tramp_start));
    u64 cr3, cr4;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    td[0] = (u32)cr3; td[2] = (u32)cr4;
    td[3] = (u32)rdmsr64(0xC0000080);
    td[4] = (u32)(uintptr_t)smp_ap_main;

    for (u32 c = 1; c < n_madt_cpus; c++) {
        u32 id = cpu_lapic_id[c];
        td[1] = (u32)(uintptr_t)(ap_stacks[c] + AP_STACK_SZ);
        ap_started_flag = 0;
        __sync_synchronize();
        icr_send(id, 0x00004500);              /* INIT, level assert */
        delay_us(10000);
        icr_send(id, 0x00000600 | (TRAMP_PHYS >> 12));   /* SIPI */
        delay_us(300);
        icr_send(id, 0x00000600 | (TRAMP_PHYS >> 12));   /* SIPI (second) */
        for (u32 t = 0; t < 200000 && !ap_started_flag; t++) delay_us(1);
        if (!ap_started_flag) smp_log("[smp] CPU %u (apic %u) did not start\n", c, id);
        else smp_log("[smp] CPU %u (apic %u) online\n", c, id);
    }
    smp_log("[smp] %u CPU(s) online\n", n_online);
}

#ifdef CAREOS_QA_WL
/* What handing work to another processor costs on this machine (QA). */
static volatile u64 pr_hit, pr_back; static volatile u32 pr_go, pr_mode;
u64 smp_probe_eoi;
static inline u64 rdtsc64(void) { u32 l, h; __asm__ volatile("rdtsc" : "=a"(l), "=d"(h)); return ((u64)h << 32) | l; }
void smp_probe_wake(void); void smp_probe_bsp(void);
__asm__(".global smp_probe_wake\nsmp_probe_wake:\n push %rax; push %rdx\n rdtsc\n shl $32,%rdx\n or %rdx,%rax\n mov %rax,pr_hit(%rip)\n movabs $0xFEE000B0,%rax\n movl $0,(%rax)\n pop %rdx; pop %rax\n iretq\n"
        ".global smp_probe_bsp\nsmp_probe_bsp:\n push %rax; push %rdx\n rdtsc\n shl $32,%rdx\n or %rdx,%rax\n mov %rax,pr_back(%rip)\n movabs $0xFEE000B0,%rax\n movl $0,(%rax)\n pop %rdx; pop %rax\n iretq\n");
static void probe_ap(void *arg) {
    (void)arg;
    for (u32 seen = 0;;) {
        while (pr_go == seen) { if (pr_mode == 1) __asm__ volatile("sti; hlt; cli"); else __asm__ volatile("pause"); }
        seen = pr_go;
        if (pr_mode == 9) return;
        if (pr_mode == 0) pr_hit = rdtsc64();
        if (pr_mode == 2) icr_send(bsp_lapic_id, 0x40F1);
    }
}
static void probe_say(const char *what, u64 *v, u32 n, u64 mhz) {
    for (u32 i = 1; i < n; i++) for (u32 k = i; k && v[k - 1] > v[k]; k--) { u64 x = v[k]; v[k] = v[k - 1]; v[k - 1] = x; }
    smp_log("[smp-probe] %s: %u.%u us half the time, %u us nine in ten, %u us at worst\n", what, (u32)(v[n / 2] / mhz), (u32)(v[n / 2] * 10 / mhz % 10), (u32)(v[n * 9 / 10] / mhz), (u32)(v[n - 1] / mhz));
}
void smp_probe(void) {
    if (n_online < 2) { smp_log("[smp-probe] one processor\n"); return; }
    static u64 a[200], b[200];
    idt_set_gate(0xF0, (u32)(uintptr_t)smp_probe_wake, 0x08, 0x8E); idt_set_gate(0xF1, (u32)(uintptr_t)smp_probe_bsp, 0x08, 0x8E);
    u64 t0 = rdtsc64(); u32 m0 = timer_ms(); while (timer_ms() - m0 < 200) __asm__ volatile("pause");
    u64 mhz = (rdtsc64() - t0) / 200000; if (!mhz) mhz = 1;
    smp_submit(probe_ap, 0);
    u32 ap = 0; while (r_head != r_tail) __asm__ volatile("pause");
    (void)ap;
    { u64 s = rdtsc64(); for (u32 i = 0; i < 10000; i++) (void)rdtsc64(); s = rdtsc64() - s; smp_log("[smp-probe] reading the counter: %u ns, %u MHz\n", (u32)(s / 10 / mhz), (u32)mhz); }
    { i64 lo = -(1LL << 60), hi = 1LL << 60;                /* the other core's counter lies within [hi, lo] of this one */
      for (u32 i = 0; i < 20000; i++) { pr_mode = 0; pr_hit = 0; u64 s = rdtsc64(); pr_go++; while (!pr_hit) __asm__ volatile("pause"); u64 e = rdtsc64(), h = pr_hit; if ((i64)(h - e) > lo) lo = (i64)(h - e); if ((i64)(h - s) < hi) hi = (i64)(h - s); }
      smp_log("[smp-probe] the other core's counter is off by %d to %d cycles\n", (int)lo, (int)hi); }
    for (u32 mode = 0; mode < 3; mode++) {
        pr_mode = mode; u32 n = 0;
        for (u32 i = 0; i < 200; i++) {
            u32 w = timer_ms(); while (timer_ms() - w < 4) __asm__ volatile("pause");       /* it is asleep by now */
            pr_hit = pr_back = 0; u64 s = rdtsc64();
            pr_go++;
            if (mode == 1) { lwr(L_ICRL, 0xC40F0); a[n] = rdtsc64() - s; }                   /* to all but this one */
            volatile u64 *f = mode == 2 ? &pr_back : &pr_hit;
            for (u32 e = timer_ms(); !*f && timer_ms() - e < 100;) __asm__ volatile("pause");
            if (!*f) { smp_log("[smp-probe] mode %u: no answer\n", mode); break; }
            b[n++] = *f > s ? *f - s : 0;
        }
        if (n < 10) continue;
        probe_say(mode == 0 ? "a core that spins sees a word" : mode == 1 ? "a core asleep is woken" : "the main core is interrupted", b, n, mhz);
        if (mode == 1) probe_say("sending that costs", a, n, mhz);
        if (mode == 1) { pr_mode = 2; lwr(L_ICRL, 0xC40F0); }
    }
    pr_mode = 9; pr_go++; lwr(L_ICRL, 0xC40F0);
}
#endif

#ifdef CAREOS_BLK_SELFTEST
static u64 st_part[64];
static void st_work(void *arg, u32 i) {
    (void)arg; u64 s = 0;
    for (u32 k = 0; k < 200000; k++) s += (u64)k * (i + 1);
    st_part[i] = s;
}
void smp_selftest(void) {
    u64 want = 0;
    for (u32 i = 0; i < 32; i++) { u64 s = 0; for (u32 k = 0; k < 200000; k++) s += (u64)k * (i + 1); want += s; }
    kmemset(st_part, 0, sizeof st_part);
    smp_parallel_for(32, st_work, 0);
    u64 got = 0; for (u32 i = 0; i < 32; i++) got += st_part[i];
    smp_log("[smp-test] cpus=%u parallel sum %s\n", smp_cpu_count(), got == want ? "MATCH" : "MISMATCH");
    for (u32 c = 0; c < smp_cpu_count(); c++) smp_log("[smp-test] cpu%u ran %u job(s)\n", c, smp_jobs_run_on(c));
}
#else
void smp_selftest(void) {}
#endif
#endif
