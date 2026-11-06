#ifndef CAREOS_ELF_IMAGE_H
#define CAREOS_ELF_IMAGE_H
#include "pure.h"

#define ELF_USER_BASE 0x8000000000ULL
#define ELF_USER_END  (ELF_USER_BASE + 0x40000000ULL)
#define ELF_IMAGE_LIMIT (16u * 1024u * 1024u)
typedef struct {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} elf_header_t;
typedef struct {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
} elf_segment_t;
/* Validates the entire image before any page allocation. require_abi also
 * requires the CARE/v1 SDK signature in ELF's unused identification bytes. */
int elf_image_validate(const void *data, u32 size, bool require_abi);
#endif
