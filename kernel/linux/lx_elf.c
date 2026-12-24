/* CareOS kernel/linux/lx_elf.c -- validate a Linux ELF64 program and plan
 * where its segments go. Pure: no allocation, no kernel state (host-tested in
 * tests/host/test_lx_elf.c). */
#include "lx.h"

#define PT_LOAD   1
#define PT_INTERP 3
#define PT_PHDR   6

typedef struct {
    u8  ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed)) lx_ehdr_t;


static bool elf64_x86(const u8 *d, u64 size) {
    if (!d || size < sizeof(lx_ehdr_t)) return false;
    if (d[0] != 0x7f || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') return false;
    if (d[4] != 2 || d[5] != 1) return false;                  /* ELFCLASS64, little-endian */
    return d[18] == 62 && d[19] == 0;                          /* EM_X86_64 */
}

static bool careos_stamped(const u8 *d) {
    return d[8] == 'C' && d[9] == 'A' && d[10] == 'R' && d[11] == 'E' && d[12] == 1;
}

bool lx_is_linux_elf(const u8 *data, u64 size) {
    return elf64_x86(data, size) && !careos_stamped(data);
}

int lx_elf_plan(const u8 *data, u64 size, u64 file_size, lx_plan_t *out) { return lx_elf_plan_base(data, size, file_size, LX_PIE_BASE, out); }

/* data/size: the start of the file (its headers); file_size: the whole file. */
int lx_elf_plan_base(const u8 *data, u64 size, u64 file_size, u64 base, lx_plan_t *out) {
    if (size > file_size) size = file_size;
    if (!elf64_x86(data, size)) return LX_E_NOTELF;
    if (careos_stamped(data)) return LX_E_CAREOS;
    lx_ehdr_t eh; lx_memcpy(&eh, data, sizeof eh);
    if (eh.type != 2 && eh.type != 3) return LX_E_BAD;
    if (eh.phentsize != sizeof(lx_phdr_t) || eh.phnum == 0 || eh.phnum > 64) return LX_E_BAD;
    if (eh.phoff > size || (u64)eh.phnum * sizeof(lx_phdr_t) > size - eh.phoff) return LX_E_BAD;

    lx_memset(out, 0, sizeof *out);
    out->base = eh.type == 3 ? base : 0;
    out->phnum = eh.phnum; out->phentsize = eh.phentsize;
    bool have_phdr = false;
    u64 top = 0, total = 0; u32 lows = 0;

    for (u32 i = 0; i < eh.phnum; i++) {
        lx_phdr_t ph; lx_memcpy(&ph, data + eh.phoff + (u64)i * sizeof ph, sizeof ph);
        if (ph.type == PT_INTERP) {                                       /* the loader's path, NUL inside */
            if (ph.offset > size || ph.filesz > size - ph.offset || ph.filesz < 2 || ph.filesz > sizeof out->interp) return LX_E_BAD;
            const char *s = (const char *)data + ph.offset;
            u32 n = 0;
            while (n < ph.filesz && s[n]) n++;
            if (n == ph.filesz || n == 0) return LX_E_BAD;
            lx_memcpy(out->interp, s, n); out->interp[n] = 0;
            continue;
        }
        if (ph.type == PT_PHDR) { out->phdr_vaddr = out->base + ph.vaddr; have_phdr = true; continue; }
        if (ph.type != PT_LOAD || ph.memsz == 0) continue;
        if (ph.filesz > ph.memsz) return LX_E_BAD;
        if (ph.memsz > LX_IMAGE_MAX || (total += ph.memsz) > LX_IMAGE_MAX) return LX_E_BAD;
        if (ph.offset > file_size || ph.filesz > file_size - ph.offset) return LX_E_BAD;
        u64 start = out->base + ph.vaddr;
        if (start < ph.vaddr || start + ph.memsz < start) return LX_E_BAD;    /* wraps */
        u64 end = start + ph.memsz;
        bool low = eh.type == 2 && start >= LX_LOW_FIRST && end <= LX_LOW_SIZE;
        if (!low && (start < LX_USER_MIN || end > LX_USER_MAX)) return LX_E_BAD;
        lows += low;
        for (u32 j = 0; j < out->nseg; j++) {                                  /* byte ranges must not overlap */
            const lx_seg_t *s = &out->seg[j];
            if (start < s->vaddr + s->memsz && s->vaddr < end) return LX_E_BAD;
        }
        if (out->nseg == LX_MAX_SEG) return LX_E_BAD;
        lx_seg_t *s = &out->seg[out->nseg++];
        s->vaddr = start; s->memsz = ph.memsz; s->filesz = ph.filesz; s->offset = ph.offset;
        s->prot = ((ph.flags & 4) ? LX_PROT_R : 0) | ((ph.flags & 2) ? LX_PROT_W : 0) | ((ph.flags & 1) ? LX_PROT_X : 0);
        if (!have_phdr && eh.phoff >= ph.offset && eh.phoff < ph.offset + ph.filesz)
            out->phdr_vaddr = start + (eh.phoff - ph.offset);
        if (end > top) top = end;
    }
    if (out->nseg == 0 || (lows && lows != out->nseg)) return LX_E_BAD;
    out->low = lows != 0;

    out->entry = out->base + eh.entry;
    bool entry_ok = false;
    for (u32 j = 0; j < out->nseg; j++)
        if (out->entry >= out->seg[j].vaddr && out->entry < out->seg[j].vaddr + out->seg[j].memsz) entry_ok = true;
    if (!entry_ok) return LX_E_BAD;
    out->brk_start = out->low ? LX_PIE_BASE : (top + 0xFFFULL) & ~0xFFFULL;
    return 0;
}
