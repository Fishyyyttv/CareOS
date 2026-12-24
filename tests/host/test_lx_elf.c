/* tests/host/test_lx_elf.c -- Linux ELF load plan (kernel/linux/lx_elf.c). */
#include <stdio.h>
#include <stdlib.h>
#include "linux/lx.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

typedef struct { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags;
                 u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } __attribute__((packed)) eh_t;
typedef struct { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; } __attribute__((packed)) ph_t;

static u8 img[0x4000];
static eh_t *eh(void) { return (eh_t *)img; }
static ph_t *ph(int i) { return (ph_t *)(img + 64 + i * 56); }

/* ET_DYN, two PT_LOADs: [0,0x1000) r-x file 0x1000, [0x1000,0x3000) rw- file 0x800. */
static void build_pie(void) {
    memset(img, 0, sizeof img);
    memcpy(img, "\x7f" "ELF\x02\x01\x01", 7);
    eh()->type = 3; eh()->machine = 62; eh()->version = 1; eh()->entry = 0x120;
    eh()->phoff = 64; eh()->ehsize = 64; eh()->phentsize = 56; eh()->phnum = 3;
    *ph(0) = (ph_t){1, 5, 0, 0, 0, 0x1000, 0x1000, 0x1000};
    *ph(1) = (ph_t){1, 6, 0x1000, 0x1000, 0x1000, 0x800, 0x2000, 0x1000};
    *ph(2) = (ph_t){6, 4, 64, 64, 64, 3 * 56, 3 * 56, 8};   /* PT_PHDR */
}

static int plan(lx_plan_t *p) { return lx_elf_plan(img, sizeof img, sizeof img, p); }

static void plan_static_pie(void) {
    lx_plan_t p; build_pie();
    CHECK(plan(&p) == 0);
    CHECK(p.base == LX_PIE_BASE);
    CHECK(p.nseg == 2);
    CHECK(p.seg[1].vaddr == LX_PIE_BASE + 0x1000);
    CHECK(p.seg[1].filesz == 0x800 && p.seg[1].memsz == 0x2000);
    CHECK(p.seg[0].prot == (LX_PROT_R | LX_PROT_X));
    CHECK(p.seg[1].prot == (LX_PROT_R | LX_PROT_W));
    CHECK(p.entry == LX_PIE_BASE + 0x120);
    CHECK(p.brk_start == LX_PIE_BASE + 0x3000);
    CHECK(p.phdr_vaddr == LX_PIE_BASE + 64);
    CHECK(p.phnum == 3 && p.phentsize == 56);
    CHECK(lx_is_linux_elf(img, sizeof img));
}

/* PT_INTERP names the dynamic loader; the plan carries it. */
static void plan_interp(void) {
    static const char ld[] = "/lib64/ld-linux-x86-64.so.2";
    lx_plan_t p; build_pie();
    memcpy(img + 0x3000, ld, sizeof ld);
    *ph(2) = (ph_t){3, 4, 0x3000, 0x3000, 0x3000, sizeof ld, sizeof ld, 1};
    CHECK(plan(&p) == 0 && !strcmp(p.interp, ld));
    build_pie(); memcpy(img + 0x3000, ld, sizeof ld);             /* no NUL inside the segment */
    *ph(2) = (ph_t){3, 4, 0x3000, 0x3000, 0x3000, sizeof ld - 1, sizeof ld - 1, 1};
    CHECK(plan(&p) == LX_E_BAD);
    build_pie(); memset(img + 0x3000, 'a', 200); img[0x3000 + 200] = 0;   /* longer than interp[] */
    *ph(2) = (ph_t){3, 4, 0x3000, 0x3000, 0x3000, 201, 201, 1};
    CHECK(plan(&p) == LX_E_BAD);
    build_pie(); CHECK(plan(&p) == 0 && p.interp[0] == 0);         /* static: none */
}
static void reject_careos_stamp(void) {
    lx_plan_t p; build_pie(); memcpy(img + 8, "CARE\x01", 5);
    CHECK(plan(&p) == LX_E_CAREOS);
    CHECK(!lx_is_linux_elf(img, sizeof img));
}
/* Built for one address: as it asks, with the heap far away; the kernel sees it LX_LOW_BASE higher. */
static void low_exec(void) {
    lx_plan_t p; build_pie(); eh()->type = 2;
    ph(0)->vaddr = 0x400000; ph(1)->vaddr = 0x401000; eh()->entry = 0x400120; ph(2)->type = 0;
    CHECK(plan(&p) == 0 && p.low && p.base == 0 && p.entry == 0x400120 && p.seg[0].vaddr == 0x400000 && p.seg[1].vaddr == 0x401000);
    CHECK(p.phdr_vaddr == 0x400040 && p.brk_start == LX_PIE_BASE);
    ph(1)->vaddr = LX_USER_MIN;                CHECK(plan(&p) == LX_E_BAD);      /* both here and there */
    ph(1)->vaddr = LX_LOW_SIZE - 0x10;         CHECK(plan(&p) == LX_E_BAD);
    ph(1)->vaddr = 0x401000; ph(0)->vaddr = 0; eh()->entry = 0x120; CHECK(plan(&p) == LX_E_BAD);      /* page 0 stays empty */
    build_pie(); CHECK(plan(&p) == 0 && !p.low);
}
static void accept_high_exec(void) {
    lx_plan_t p; build_pie(); eh()->type = 2;
    ph(0)->vaddr = LX_USER_MIN; ph(1)->vaddr = LX_USER_MIN + 0x1000; eh()->entry = LX_USER_MIN + 0x120; ph(2)->type = 0;
    CHECK(plan(&p) == 0);
    CHECK(p.base == 0 && p.entry == LX_USER_MIN + 0x120);
}
static void not_elf(void) {
    lx_plan_t p; build_pie(); img[1] = 'X';
    CHECK(plan(&p) == LX_E_NOTELF);
    build_pie(); eh()->machine = 3;
    CHECK(plan(&p) == LX_E_NOTELF);
}
static void reject_bad(void) {
    lx_plan_t p;
    build_pie(); eh()->phnum = 0xFFFF;                       CHECK(plan(&p) == LX_E_BAD);
    build_pie(); ph(1)->offset = sizeof img;                 CHECK(plan(&p) == LX_E_BAD);
    build_pie(); ph(1)->filesz = 0x3000;                     CHECK(plan(&p) == LX_E_BAD);
    build_pie(); ph(1)->vaddr = 0x800;                       CHECK(plan(&p) == LX_E_BAD);  /* overlaps seg 0 */
    build_pie(); eh()->entry = 0x9000;                       CHECK(plan(&p) == LX_E_BAD);
    build_pie(); ph(1)->vaddr = ~0ULL - 0x100;               CHECK(plan(&p) == LX_E_BAD);
    build_pie(); eh()->phentsize = 40;                       CHECK(plan(&p) == LX_E_BAD);
    build_pie(); ph(1)->memsz = 1ULL << 40;                  CHECK(plan(&p) == LX_E_BAD);  /* image over LX_IMAGE_MAX */
    build_pie(); eh()->phnum = 20;
    for (int i = 0; i < 20; i++) *ph(i) = (ph_t){1, 4, 0, (u64)i * 0x1000, 0, 0x10, 0x10, 0x1000};
    eh()->entry = 0x10;                                      CHECK(plan(&p) == LX_E_BAD);  /* >16 PT_LOADs */
    CHECK(lx_elf_plan(img, 10, 10, &p) == LX_E_NOTELF);
}

/* Only the headers are in memory (exec reads the first 64 KiB); segments are
 * checked against the file's size, not the header buffer. */
static void plan_header_only(void) {
    lx_plan_t p; build_pie();
    u64 hdr = 64 + 3 * 56;
    CHECK(lx_elf_plan(img, hdr, 0x100000, &p) == 0 && p.nseg == 2);
    build_pie(); ph(1)->offset = 0x80000; ph(1)->filesz = 0x800;
    CHECK(lx_elf_plan(img, hdr, 0x100000, &p) == 0);                     /* past the buffer, inside the file */
    CHECK(lx_elf_plan(img, hdr, 0x80400, &p) == LX_E_BAD);                /* runs past the file */
    build_pie();
    CHECK(lx_elf_plan(img, hdr - 8, 0x100000, &p) == LX_E_BAD);           /* program headers cut off */
    build_pie(); eh()->phnum = 4;
    *ph(3) = (ph_t){3, 4, 0x3000, 0, 0, 12, 12, 1};                         /* PT_INTERP outside the buffer */
    memcpy(img + 0x3000, "/lib/ld.so", 11);
    CHECK(lx_elf_plan(img, 64 + 4 * 56, 0x100000, &p) == LX_E_BAD);
    CHECK(lx_elf_plan(img, sizeof img, 0x100000, &p) == 0 && !strcmp(p.interp, "/lib/ld.so"));
}

int main(void) {
    plan_static_pie(); plan_interp(); reject_careos_stamp(); low_exec();
    accept_high_exec(); not_elf(); reject_bad(); plan_header_only();
    if (fails) { printf("test_lx_elf: %d failures\n", fails); return 1; }
    printf("test_lx_elf: ok\n");
    return 0;
}
