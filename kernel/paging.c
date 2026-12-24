/* =============================================================================
 * CareOS - kernel/paging.c
 * x86_64 four-level paging: PML4, PDPT, PD, PT
 * ============================================================================= */
#include "kernel.h"
#include "fb_wc.h"
#include "crash.h"
#include "mb2mmap.h"
#include "lowmap.h"

/* ── Physical frame allocator ──────────────────────────────────────────────── */
/* Two pools. Below 4 GiB: for whoever hands a frame to a device or keeps its
 * address in 32 bits (pmm_alloc_frame). Above it: what Linux programs fill,
 * the page cache and page tables (pmm_alloc_frame_high), which take the low
 * ones only when these are gone. Up to 64 GiB of RAM is used. */
#define FRAME_COUNT     (1u << 24)
#define FRAME_LOW       (1u << 20)
#define BITMAP_WORDS    (FRAME_COUNT / 32)

static u32 phys_bitmap[BITMAP_WORDS];
static u32 phys_free_frames = 0;
static u32 s_low_at, s_high_at = FRAME_LOW / 32, s_high_end = FRAME_LOW;     /* no free frame in the words before; the end of RAM */

static void frame_set(u32 frame) {
    phys_bitmap[frame / 32] |= (1u << (frame % 32));
}

static void frame_clear(u32 frame) {
    phys_bitmap[frame / 32] &= ~(1u << (frame % 32));
}

/* Withdraw every free frame the firmware memory map says is not RAM, plus the
 * multiboot info block itself. paging_init() assumes a 4 GiB machine; on a
 * 1 GiB VM it used to hand out ~3.5 GiB of frames that do not exist or that
 * sit on the PCI hole (framebuffer, NIC registers). Call once, right after
 * paging_init() and before anything allocates a frame. */
static u32 s_usable_mib;
/* Usable RAM reported by the firmware memory map (MiB). */
u32 pmm_ram_mib(void) { return s_usable_mib; }

static void high_add(u64 base, u64 end);
u32 pmm_frame_limit(void) { return s_high_end; }
void pmm_apply_map(u64 mbi_addr) {
    static mb2_range_t usable[32];
    mb2_range_t resv[1];
    u32 nu = 0, nr = 0;
    if (mbi_addr) {
        const u8 *mbi = (const u8 *)(uintptr_t)mbi_addr;
        u32 total = *(const u32 *)mbi;
        if (total >= 16 && total <= 0x10000u) {           /* sane MBI sizes only */
            nu = mb2_usable_ranges(mbi, total, usable, 32);
            resv[0].base = mbi_addr; resv[0].end = mbi_addr + total; nr = 1;
        }
    }
    if (nu == 0) {
        /* No usable map (GRUB always provides one): keep the old assumption
         * but never hand out the conventional PCI hole, where device BARs
         * and the framebuffer live. */
        usable[0].base = 0; usable[0].end = 0xC0000000ULL; nu = 1;
        serial_write("[pmm] WARN: no valid memory map; excluding 3-4 GiB PCI hole\n");
    }
    u32 withdrawn = 0, usable_mib = 0;
    for (u32 i = 0; i < nu; i++) usable_mib += (u32)((usable[i].end - usable[i].base) >> 20);
    s_usable_mib = usable_mib;
    for (u32 f = 0; f < FRAME_LOW; f++) {
        if (phys_bitmap[f / 32] & (1u << (f % 32))) continue;          /* already used */
        if (pmm_frame_ok(usable, nu, resv, nr, (u64)f * PAGE_SIZE, PAGE_SIZE)) continue;
        frame_set(f); phys_free_frames--; withdrawn++;
    }
    for (u32 i = 0; i < nu; i++) high_add(usable[i].base, usable[i].end);
    char b[16];
    serial_write("[pmm] memory map: ");
    kutoa(usable_mib, b, 10); serial_write(b);
    serial_write(" MiB RAM, withdrew ");
    kutoa(withdrawn / 256u, b, 10); serial_write(b);
    serial_write(" MiB, ");
    kutoa(phys_free_frames / 256u, b, 10); serial_write(b);
    serial_write(" MiB free\n");
}

/* phys_bitmap/phys_free_frames are shared, unlocked global state. This
 * kernel has no spinlocks, and interrupts are enabled throughout most of
 * kernel-mode execution (including while building a new process's page
 * tables), so a timer tick can preempt mid-allocation and switch to a task
 * whose own exit path calls pmm_free_frame concurrently -- corrupting the
 * bitmap with no synchronization at all. Disable interrupts around the
 * critical section (save/restore, not unconditional sti, so this nests
 * safely if ever called from an already-cli'd context) rather than trying
 * to protect every caller individually. */
static u32 take_frame(u32 *at, u32 words) {             /* the lowest free one of a pool */
    u64 flags;
    __asm__ volatile ("pushfq; cli; pop %0" : "=r"(flags) :: "memory");
    u32 result = (u32)~0u, i = *at;
    while (i < words && phys_bitmap[i] == 0xFFFFFFFF) i++;
    *at = i;
    if (i < words) {
        result = i * 32 + (u32)__builtin_ctz(~phys_bitmap[i]);
        frame_set(result);
        if (phys_free_frames) phys_free_frames--;
    }
    __asm__ volatile ("push %0; popfq" : : "r"(flags) : "memory", "cc");
    return result;
}
u32 pmm_alloc_frame(void) { return take_frame(&s_low_at, FRAME_LOW / 32); }
u32 pmm_alloc_frame_high(void) {
    u32 f = take_frame(&s_high_at, (s_high_end + 31) / 32);
    return f != (u32)~0u ? f : pmm_alloc_frame();
}

/* Declared in kernel.h but never defined until now; nothing referenced it, so
 * it never surfaced as a link error. Useful for spotting frame leaks. */
u32 pmm_free_count(void) {
    return phys_free_frames;
}

void pmm_free_frame(u32 frame) {
    if (frame >= FRAME_COUNT) return;

    u64 flags;
    __asm__ volatile ("pushfq; cli; pop %0" : "=r"(flags) :: "memory");

    frame_clear(frame);
    phys_free_frames++;
    u32 *at = frame < FRAME_LOW ? &s_low_at : &s_high_at;
    if (frame / 32 < *at) *at = frame / 32;

    __asm__ volatile ("push %0; popfq" : : "r"(flags) : "memory", "cc");
}

/* ── Paging structures ─────────────────────────────────────────────────────── */
#define PML4_INDEX(v) (((v) >> 39) & 0x1FF)
#define PDPT_INDEX(v) (((v) >> 30) & 0x1FF)
#define PD_INDEX(v)   (((v) >> 21) & 0x1FF)
#define PT_INDEX(v)   (((v) >> 12) & 0x1FF)

static pml4e_t kernel_pml4[512] __attribute__((aligned(4096)));
static pdpte_t kernel_pdpt[512] __attribute__((aligned(4096)));
static pde_t   kernel_pd1[512]  __attribute__((aligned(4096)));
static pde_t   kernel_pd2[512]  __attribute__((aligned(4096)));
static pde_t   kernel_pd3[512]  __attribute__((aligned(4096)));
static pde_t   kernel_pd4[512]  __attribute__((aligned(4096)));

static void paging_load_cr3(u64 phys_pml4) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(phys_pml4) : "memory");
}

static void page_fault_handler(registers_t *r) {
    u64 fault_addr;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(fault_addr));
    char buf[20];

    serial_write("\n[PAGE FAULT] addr=0x");
    kutoa(fault_addr >> 32, buf, 16); serial_write(buf);
    kutoa(fault_addr & 0xFFFFFFFF, buf, 16); serial_write(buf);
    serial_write(" rip=0x");
    kutoa(r->rip >> 32, buf, 16); serial_write(buf);
    kutoa(r->rip & 0xFFFFFFFF, buf, 16); serial_write(buf);
    serial_write(" err=0x");
    kutoa(r->err_code, buf, 16); serial_write(buf);
    serial_write("\n");

    crash_panic(0x0E, "Unhandled kernel page fault", r, r->rip);
}

/* RAM above 4 GiB: seen by the kernel at its own address like the rest, and
 * free from now on. Every address space shares kernel_pdpt, so once is enough;
 * whole 2 MiB pages only. */
static void high_add(u64 base, u64 end) {
    const u64 big = 0x200000ULL;
    if (base < (u64)FRAME_LOW * PAGE_SIZE) base = (u64)FRAME_LOW * PAGE_SIZE;
    if (end > (u64)FRAME_COUNT * PAGE_SIZE) end = (u64)FRAME_COUNT * PAGE_SIZE;
    base = (base + big - 1) & ~(big - 1); end &= ~(big - 1);
    for (u64 p = base; p < end; p += big) {
        u32 gb = (u32)(p >> 30);
        if (!(kernel_pdpt[gb] & PDE_PRESENT)) {
            u32 f = pmm_alloc_frame();
            if (f == (u32)~0u) return;
            kmemset((void *)((u64)f * PAGE_SIZE), 0, PAGE_SIZE);
            kernel_pdpt[gb] = ((u64)f * PAGE_SIZE) | PDE_PRESENT | PDE_RW;
        }
        ((pde_t *)(kernel_pdpt[gb] & ~0xFFFULL))[PD_INDEX(p)] = p | PDE_PRESENT | PDE_RW | PDE_4MB;
        for (u32 f = (u32)(p / PAGE_SIZE); f < (u32)((p + big) / PAGE_SIZE); f++) { frame_clear(f); phys_free_frames++; }
        if ((u32)((p + big) / PAGE_SIZE) > s_high_end) s_high_end = (u32)((p + big) / PAGE_SIZE);
    }
}

/* Internal map helper for 4K pages */
static int paging_map_internal(pml4e_t *pml4, u64 virt, u64 phys, u32 flags) {
    u32 pml4_i = PML4_INDEX(virt);
    u32 pdpt_i = PDPT_INDEX(virt);
    u32 pd_i   = PD_INDEX(virt);
    u32 pt_i   = PT_INDEX(virt);

    if (!(pml4[pml4_i] & PDE_PRESENT)) {
        u32 f = pmm_alloc_frame_high();
        if (f == (u32)~0u) return -1;
        pml4[pml4_i] = ((u64)f * PAGE_SIZE) | PDE_PRESENT | PDE_RW | PDE_USER;
        kmemset((void*)((u64)f * PAGE_SIZE), 0, PAGE_SIZE);
    }
    pdpte_t *pdpt = (pdpte_t*)(pml4[pml4_i] & ~0xFFFULL);

    if (!(pdpt[pdpt_i] & PDE_PRESENT)) {
        u32 f = pmm_alloc_frame_high();
        if (f == (u32)~0u) return -1;
        pdpt[pdpt_i] = ((u64)f * PAGE_SIZE) | PDE_PRESENT | PDE_RW | PDE_USER;
        kmemset((void*)((u64)f * PAGE_SIZE), 0, PAGE_SIZE);
    }
    pde_t *pd = (pde_t*)(pdpt[pdpt_i] & ~0xFFFULL);

    if (!(pd[pd_i] & PDE_PRESENT)) {
        u32 f = pmm_alloc_frame_high();
        if (f == (u32)~0u) return -1;
        pd[pd_i] = ((u64)f * PAGE_SIZE) | PDE_PRESENT | PDE_RW | PDE_USER;
        kmemset((void*)((u64)f * PAGE_SIZE), 0, PAGE_SIZE);
    }
    pte_t *pt = (pte_t*)(pd[pd_i] & ~0xFFFULL);

    pt[pt_i] = (phys & ~0xFFFULL) | flags | PDE_PRESENT;
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
    return 0;
}

/* Emitted by kernel.ld: first page-aligned address past .bss. */
extern u8 _kernel_end[];

void paging_init(void) {
    kmemset(phys_bitmap, 0xFF, sizeof(phys_bitmap));
    phys_free_frames = 0;

    /* Reserve every frame the kernel image actually occupies, measured from
     * the link rather than assumed. KERNEL_RESERVED_BYTES is kept as a FLOOR
     * only -- it leaves slack below the image for anything the loader placed
     * there (multiboot structures, the framebuffer's low mappings) that we do
     * not want handed out either.
     *
     * The old fixed 256 MB was 37 MB from being wrong: heap_mem alone is
     * KERNEL_HEAP_SIZE of .bss, and the icon/wallpaper archive added 12 MB of
     * .rodata ahead of it. Once the image crossed the constant, pmm_alloc_frame
     * would have started returning pages inside heap_mem -- corruption that
     * would surface as unrelated crashes long after the allocation. */
    u64 image_end = (u64)_kernel_end;
    u64 reserved  = (image_end + PAGE_SIZE - 1) & ~((u64)PAGE_SIZE - 1);
    if (reserved < KERNEL_RESERVED_BYTES) reserved = KERNEL_RESERVED_BYTES;

    u32 reserved_frames = (u32)(reserved / PAGE_SIZE);
    if (reserved_frames > FRAME_LOW) reserved_frames = FRAME_LOW;

    for (u32 f = reserved_frames; f < FRAME_LOW; f++) {
        frame_clear(f);
        phys_free_frames++;
    }

    {   /* Boot-visible proof that the reservation tracks the real image. */
        char b[24];
        serial_write("[pmm] kernel image ends at ");
        kutoa((u32)(image_end / 1024u / 1024u), b, 10); serial_write(b);
        serial_write(" MiB, reserving ");
        kutoa((u32)(reserved / 1024u / 1024u), b, 10); serial_write(b);
        serial_write(" MiB, ");
        kutoa(phys_free_frames / 256u, b, 10); serial_write(b);
        serial_write(" MiB free\n");
    }

    kmemset(kernel_pml4, 0, sizeof(kernel_pml4));
    kmemset(kernel_pdpt, 0, sizeof(kernel_pdpt));
    kmemset(kernel_pd1,  0, sizeof(kernel_pd1));
    kmemset(kernel_pd2,  0, sizeof(kernel_pd2));
    kmemset(kernel_pd3,  0, sizeof(kernel_pd3));
    kmemset(kernel_pd4,  0, sizeof(kernel_pd4));

    /* Identity map 0-4GB physical memory using 2MB pages (Huge pages) */
    kernel_pml4[0] = (u64)kernel_pdpt | PDE_PRESENT | PDE_RW;
    kernel_pml4[ALIAS_SLOT] = kernel_pml4[0];        /* lowmap.h */
    kernel_pdpt[0] = (u64)kernel_pd1  | PDE_PRESENT | PDE_RW;
    kernel_pdpt[1] = (u64)kernel_pd2  | PDE_PRESENT | PDE_RW;
    kernel_pdpt[2] = (u64)kernel_pd3  | PDE_PRESENT | PDE_RW;
    kernel_pdpt[3] = (u64)kernel_pd4  | PDE_PRESENT | PDE_RW;

    for (int i = 0; i < 512; i++) {
        kernel_pd1[i] = ((u64)(i + 0)    * 0x200000) | PDE_PRESENT | PDE_RW | PDE_4MB;
        kernel_pd2[i] = ((u64)(i + 512)  * 0x200000) | PDE_PRESENT | PDE_RW | PDE_4MB;
        kernel_pd3[i] = ((u64)(i + 1024) * 0x200000) | PDE_PRESENT | PDE_RW | PDE_4MB;
        kernel_pd4[i] = ((u64)(i + 1536) * 0x200000) | PDE_PRESENT | PDE_RW | PDE_4MB;
    }

    register_interrupt_handler(14, page_fault_handler);
    paging_load_cr3((u64)kernel_pml4);
    serial_write("[paging] 4-level enabled\n");
}

void paging_map_mmio(u32 phys_start, u32 size) {
    /* Physical 0-4GB is ALREADY identity-mapped with 2MB huge pages (see
     * paging_init), so device MMIO is reachable the moment paging is on. We must
     * NOT walk down to 4KB PTEs here: the covering PD entry is a huge page
     * (PDE_4MB), and paging_map_internal only tests PDE_PRESENT -- it would
     * mistake the huge page's frame address for a page-table pointer and write
     * PTE bytes straight into the device's MMIO registers. With the e1000 that
     * scribbled its CTRL register and triple-faulted VirtualBox (BAR at
     * 0xf0000000); QEMU (0xfeb80000) only survived because the stray write hit
     * dead device space it ignores. All a device mapping actually needs is
     * cache-disable, so set PCD on the huge page(s) that already cover it. */
    pde_t *pds[4] = { kernel_pd1, kernel_pd2, kernel_pd3, kernel_pd4 };
    u64 start = (u64)phys_start & ~0x1FFFFFULL;                 /* 2MB align down */
    u64 end   = ((u64)phys_start + size + 0x1FFFFFULL) & ~0x1FFFFFULL;
    for (u64 p = start; p < end && p < 0x100000000ULL; p += 0x200000ULL) {
        u32 gb  = (u32)(p >> 30);          /* which 1GB PD: 0..3 */
        u32 idx = (u32)((p >> 21) & 0x1FF);/* which 2MB entry within it */
        pds[gb][idx] |= PDE_PCD;
        __asm__ volatile ("invlpg (%0)" : : "r"(p) : "memory");
    }
    serial_write("[paging] mmio mapped (uncached huge page)\n");
}

#define MSR_IA32_PAT 0x277

static inline u64 rdmsr(u32 msr) {
    u32 lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}

static inline void wrmsr(u32 msr, u64 value) {
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"((u32)value),
                      "d"((u32)(value >> 32)) : "memory");
}

static bool cpu_has_pat(void) {
    u32 a, b, c, d;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                      : "a"(1), "c"(0));
    return (d & (1u << 16)) != 0;
}

/* The kernel maps memory in 2 MiB pages and a page at either end of the
 * framebuffer could also hold another device, so everything starts uncached and
 * fb_wc_range picks the pages that are video memory throughout. Leaving the last
 * partial page uncached made the bottom quarter of a 1080p screen about 240 times
 * slower to write than the rest (docs/spatial/MAPPING.md, Phase 0).
 * PAT entry 1 is selected by PWT=1, PCD=0, PAT=0. Each CPU has its own PAT MSR;
 * kernel/smp.c copies this one to the others. Keep interrupts disabled across the
 * WC transition so a task switch cannot observe a new PAT with stale TLB entries. */
static u32 framebuffer_bar(u32 fb) {
    u32 bar = 0;
    pci_device_t *d;
    for (u32 i = 0; (d = pci_device_get(i)) != NULL; i++)
        if ((d->header_type & 0x7Fu) == 0) bar = fb_wc_find_bar(d->bar, fb, bar);
    return bar;
}

void paging_map_framebuffer(u32 phys_start, u32 size) {
    if (size == 0) return;

    if (!cpu_has_pat()) {
        paging_map_mmio(phys_start, size);
        return;
    }

    /* UC is safe for the full range, including partial 2 MiB boundary pages. */
    paging_map_mmio(phys_start, size);

    const u64 page_2m = 0x200000ULL;
    fb_wc_range_t wc = fb_wc_range(phys_start, size, framebuffer_bar(phys_start));
    u64 start = wc.start, end = wc.end;
    if (start >= end) {
        serial_write("[paging] framebuffer mapped UC (no 2 MiB page is only video memory)\n");
        return;
    }

    u64 flags;
    __asm__ volatile ("pushfq; cli; pop %0" : "=r"(flags) :: "memory");

    u64 pat = rdmsr(MSR_IA32_PAT);
    pat = (pat & ~(0xFFULL << 8)) | (0x01ULL << 8); /* PAT1 = WC */
    __asm__ volatile ("wbinvd" ::: "memory");
    wrmsr(MSR_IA32_PAT, pat);

    pde_t *pds[4] = { kernel_pd1, kernel_pd2, kernel_pd3, kernel_pd4 };
    u32 wc_pages = 0;
    for (u64 p = start; p < end; p += page_2m) {
        u32 gb = (u32)(p >> 30);
        u32 idx = (u32)((p >> 21) & 0x1FF);
        pds[gb][idx] = (pds[gb][idx] & ~(u64)PDE_PCD) | PDE_PWT;
        __asm__ volatile ("invlpg (%0)" : : "r"(p) : "memory");
        wc_pages++;
    }

    __asm__ volatile ("wbinvd" ::: "memory");
    __asm__ volatile ("push %0; popfq" : : "r"(flags) : "memory", "cc");

    char count[16];
    serial_write("[paging] framebuffer: ");
    kutoa(wc_pages, count, 10); serial_write(count);
    serial_write(" 2 MiB pages WC");
    serial_write(start <= phys_start && end >= (u64)phys_start + size ? ", all of it (PAT1=WC)\n"
                                                                      : ", the ends UC (PAT1=WC)\n");
}

pde_t *paging_create_dir(void) {
    u32 frame = pmm_alloc_frame();
    if (frame == (u32)~0u) return NULL;
    pml4e_t *pml4 = (pml4e_t*)((u64)frame * PAGE_SIZE);
    kmemset(pml4, 0, PAGE_SIZE);
    pml4[0] = kernel_pml4[0]; /* Share kernel identity map */
    pml4[ALIAS_SLOT] = kernel_pml4[ALIAS_SLOT];      /* lowmap.h */
    return (pde_t*)pml4;
}

int paging_map(pde_t *dir_as_pml4, u64 virt, u64 phys, u32 flags) {
    return paging_map_internal((pml4e_t*)dir_as_pml4, virt, phys, flags);
}

/* Clear one user PTE WITHOUT freeing the frame (shared memory is owned by the
 * IPC layer; paging_free_dir would otherwise free it under the other users). */
void paging_unmap_user(pde_t *dir, u64 virt) {
    pml4e_t *pml4 = (pml4e_t *)dir;
    if (!dir || !(pml4[PML4_INDEX(virt)] & PDE_PRESENT)) return;
    pdpte_t *pdpt = (pdpte_t *)(pml4[PML4_INDEX(virt)] & ~0xFFFULL);
    if (!(pdpt[PDPT_INDEX(virt)] & PDE_PRESENT)) return;
    pde_t *pd = (pde_t *)(pdpt[PDPT_INDEX(virt)] & ~0xFFFULL);
    if (!(pd[PD_INDEX(virt)] & PDE_PRESENT) || (pd[PD_INDEX(virt)] & PDE_4MB)) return;
    pte_t *pt = (pte_t *)(pd[PD_INDEX(virt)] & ~0xFFFULL);
    pt[PT_INDEX(virt)] = 0;
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

void paging_switch_dir(pde_t *dir) {
    paging_load_cr3((u64)dir);
}

void paging_switch_kernel(void) {
    paging_load_cr3((u64)kernel_pml4);
}

void paging_free_dir(pde_t *dir) {
    pml4e_t *pml4 = (pml4e_t *)dir;

    /* Every user PML4 slot: CareOS programs use USER_PML4_INDEX only, Linux
     * programs anywhere in 1..255 (PML4[0] is the shared kernel identity map). */
    for (u32 li = 1; li < 256; li++) {
    if (!(pml4[li] & PDE_PRESENT)) continue;
    {
        pdpte_t *pdpt = (pdpte_t *)(pml4[li] & ~0xFFFULL);
        for (u32 pi = 0; pi < 512; pi++) {
            if (!(pdpt[pi] & PDE_PRESENT)) continue;
            pde_t *pd = (pde_t *)(pdpt[pi] & ~0xFFFULL);
            for (u32 di = 0; di < 512; di++) {
                if (!(pd[di] & PDE_PRESENT) || (pd[di] & PDE_4MB)) continue;
                pte_t *pt = (pte_t *)(pd[di] & ~0xFFFULL);
                for (u32 ti = 0; ti < 512; ti++) {
                    if (pt[ti] & PTE_PRESENT) {
                        pmm_free_frame((u32)((pt[ti] & ~0xFFFULL) / PAGE_SIZE));
                    }
                }
                pmm_free_frame((u32)((u64)pt / PAGE_SIZE));
            }
            pmm_free_frame((u32)((u64)pd / PAGE_SIZE));
        }
        pmm_free_frame((u32)((u64)pdpt / PAGE_SIZE));
    }
    }

    pmm_free_frame((u32)((u64)dir / PAGE_SIZE));
}

/* A paging entry grants user access only if Present and User/Supervisor are
 * set, and write access only if R/W is also set -- at *every* level of the
 * walk, which is exactly the rule the CPU applies. The kernel's identity map
 * at PML4[0] deliberately omits PDE_USER, so this correctly refuses any
 * kernel address even though that map is present in every process's PML4. */
static bool entry_grants_user(u64 e, bool need_write) {
    if (!(e & PDE_PRESENT)) return false;
    if (!(e & PDE_USER))    return false;
    if (need_write && !(e & PDE_RW)) return false;
    return true;
}

bool paging_user_range_ok(pde_t *dir, u64 virt, u64 len, bool need_write) {
    if (!dir) return false;
    if (len == 0) return true;
    if (virt + len < virt) return false;          /* wraps past the top */

    pml4e_t *pml4 = (pml4e_t *)dir;
    u64 first = virt & ~0xFFFULL;
    u64 last  = (virt + len - 1) & ~0xFFFULL;

    for (u64 p = first; ; p += PAGE_SIZE) {
        u64 e = pml4[PML4_INDEX(p)];
        if (!entry_grants_user(e, need_write)) return false;

        pdpte_t *pdpt = (pdpte_t *)(e & ~0xFFFULL);
        e = pdpt[PDPT_INDEX(p)];
        if (!entry_grants_user(e, need_write)) return false;
        if (!(e & PDE_4MB)) {                     /* not a 1GB page: descend */
            pde_t *pd = (pde_t *)(e & ~0xFFFULL);
            e = pd[PD_INDEX(p)];
            if (!entry_grants_user(e, need_write)) return false;
            if (!(e & PDE_4MB)) {                 /* not a 2MB page: descend */
                pte_t *pt = (pte_t *)(e & ~0xFFFULL);
                if (!entry_grants_user(pt[PT_INDEX(p)], need_write)) return false;
            }
        }

        if (p == last) break;
    }
    return true;
}

u64 paging_translate(pde_t *dir, u64 virt) {
    pml4e_t *pml4 = (pml4e_t *)dir;
    u32 pml4_i = PML4_INDEX(virt);
    u32 pdpt_i = PDPT_INDEX(virt);
    u32 pd_i   = PD_INDEX(virt);
    u32 pt_i   = PT_INDEX(virt);

    if (!(pml4[pml4_i] & PDE_PRESENT)) return ~0ULL;
    pdpte_t *pdpt = (pdpte_t *)(pml4[pml4_i] & ~0xFFFULL);

    if (!(pdpt[pdpt_i] & PDE_PRESENT)) return ~0ULL;
    pde_t *pd = (pde_t *)(pdpt[pdpt_i] & ~0xFFFULL);

    if (!(pd[pd_i] & PDE_PRESENT)) return ~0ULL;
    if (pd[pd_i] & PDE_4MB) {
        return (pd[pd_i] & ~0x1FFFFFULL) | (virt & 0x1FFFFFULL);
    }
    pte_t *pt = (pte_t *)(pd[pd_i] & ~0xFFFULL);

    if (!(pt[pt_i] & PTE_PRESENT)) return ~0ULL;
    return (pt[pt_i] & ~0xFFFULL) | (virt & 0xFFFULL);
}

/* Leaf PTE for virt, or NULL when a table on the way is missing (never allocates). */
u64 *paging_pte(pde_t *dir, u64 virt) {
    pml4e_t *pml4 = (pml4e_t *)dir;
    if (!dir || !(pml4[PML4_INDEX(virt)] & PDE_PRESENT)) return 0;
    pdpte_t *pdpt = (pdpte_t *)(pml4[PML4_INDEX(virt)] & ~0xFFFULL);
    if (!(pdpt[PDPT_INDEX(virt)] & PDE_PRESENT) || (pdpt[PDPT_INDEX(virt)] & PDE_4MB)) return 0;
    pde_t *pd = (pde_t *)(pdpt[PDPT_INDEX(virt)] & ~0xFFFULL);
    if (!(pd[PD_INDEX(virt)] & PDE_PRESENT) || (pd[PD_INDEX(virt)] & PDE_4MB)) return 0;
    return (u64 *)&((pte_t *)(pd[PD_INDEX(virt)] & ~0xFFFULL))[PT_INDEX(virt)];
}

/* Free an address space whose leaf frames are owned elsewhere: leaf(pte) is
 * called for each present user leaf (PML4 1..255), then every table page and
 * the directory itself are freed. */
void paging_free_user(pde_t *dir, void (*leaf)(u64 pte)) {
    pml4e_t *pml4 = (pml4e_t *)dir;
    for (u32 li = 1; li < 256; li++) {
        if (!(pml4[li] & PDE_PRESENT)) continue;
        pdpte_t *pdpt = (pdpte_t *)(pml4[li] & ~0xFFFULL);
        for (u32 pi = 0; pi < 512; pi++) {
            if (!(pdpt[pi] & PDE_PRESENT)) continue;
            pde_t *pd = (pde_t *)(pdpt[pi] & ~0xFFFULL);
            for (u32 di = 0; di < 512; di++) {
                if (!(pd[di] & PDE_PRESENT) || (pd[di] & PDE_4MB)) continue;
                pte_t *pt = (pte_t *)(pd[di] & ~0xFFFULL);
                for (u32 ti = 0; ti < 512; ti++) if ((pt[ti] & PTE_PRESENT) && leaf) leaf(pt[ti]);
                pmm_free_frame((u32)((u64)pt / PAGE_SIZE));
            }
            pmm_free_frame((u32)((u64)pd / PAGE_SIZE));
        }
        pmm_free_frame((u32)((u64)pdpt / PAGE_SIZE));
    }
    pmm_free_frame((u32)((u64)dir / PAGE_SIZE));
}
