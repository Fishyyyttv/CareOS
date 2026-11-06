#include "elf_image.h"

int elf_image_validate(const void *data, u32 size, bool require_abi) {
    if (!data || size < sizeof(elf_header_t) || size > ELF_IMAGE_LIMIT) return -1;
    elf_header_t h;
    kmemcpy(&h, data, sizeof h);
    if (h.ident[0] != 127 || h.ident[1] != 'E' || h.ident[2] != 'L' ||
        h.ident[3] != 'F' || h.ident[4] != 2 || h.ident[5] != 1 ||
        h.ident[6] != 1 || h.type != 2 || h.machine != 62 || h.version != 1 ||
        h.ehsize != sizeof h || h.phentsize != sizeof(elf_segment_t) ||
        !h.phnum || h.phnum > 64) return -1;
    if (require_abi && (h.ident[8] != 'C' || h.ident[9] != 'A' ||
        h.ident[10] != 'R' || h.ident[11] != 'E' || h.ident[12] != 1)) return -2;
    if (h.phoff < sizeof h || h.phoff > size ||
        (u64)h.phnum * h.phentsize > size - h.phoff) return -1;
    bool entry_ok = false;
    u64 mapped = 0;
    for (u32 i = 0; i < h.phnum; i++) {
        elf_segment_t p;
        kmemcpy(&p, (const u8 *)data + h.phoff + i * h.phentsize, sizeof p);
        if (p.type == 2 || p.type == 3) return -2; /* dynamic linker unsupported */
        if (p.type != 1) continue;
        if (p.filesz > p.memsz || p.offset > size || p.filesz > size - p.offset ||
            p.memsz > ELF_IMAGE_LIMIT || p.vaddr + p.memsz < p.vaddr) return -1;
        if (!p.memsz) continue;
        if (p.align > 1 && ((p.align & (p.align - 1)) ||
            (p.vaddr % p.align != p.offset % p.align))) return -1;
        u64 end = p.vaddr + p.memsz;
        /* GNU ld's optional read-only header segment below the code base. */
        if (end <= ELF_USER_BASE && !(p.flags & 3) && !require_abi) continue;
        if (p.vaddr < ELF_USER_BASE || end > ELF_USER_END) return -1;
        u64 lo = p.vaddr & ~4095ULL, hi = (end + 4095) & ~4095ULL;
        mapped += hi - lo;
        if (mapped > ELF_IMAGE_LIMIT) return -1;
        for (u32 j = 0; j < i; j++) {
            elf_segment_t q;
            kmemcpy(&q, (const u8 *)data + h.phoff + j * h.phentsize, sizeof q);
            if (q.type == 1 && q.memsz && q.vaddr >= ELF_USER_BASE &&
                lo < ((q.vaddr + q.memsz + 4095) & ~4095ULL) &&
                (q.vaddr & ~4095ULL) < hi) return -1;
        }
        if ((p.flags & 1) && h.entry >= p.vaddr && h.entry < p.vaddr + p.filesz)
            entry_ok = true;
    }
    return entry_ok ? 0 : -1;
}
