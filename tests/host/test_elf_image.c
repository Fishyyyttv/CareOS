#include "elf_image.h"
#include <assert.h>
static unsigned char image[8192];
static void valid(void) {
    memset(image, 0, sizeof image);
    elf_header_t *h = (void *)image;
    memcpy(h->ident, "\177ELF\2\1\1", 7);
    memcpy(h->ident + 8, "CARE\1", 5);
    h->type = 2; h->machine = 62; h->version = 1; h->ehsize = sizeof *h;
    h->phoff = sizeof *h; h->phentsize = sizeof(elf_segment_t); h->phnum = 1;
    h->entry = ELF_USER_BASE;
    elf_segment_t *s = (void *)(image + h->phoff);
    s->type = 1; s->flags = 5; s->offset = 4096; s->vaddr = ELF_USER_BASE;
    s->filesz = 16; s->memsz = 4096; s->align = 4096;
}
int main(void) {
    valid(); assert(elf_image_validate(image, sizeof image, true) == 0);
    elf_header_t *h = (void *)image;
    elf_segment_t *s = (void *)(image + sizeof *h);
    h->ident[8] = 0; assert(elf_image_validate(image, sizeof image, true) == -2);
    assert(elf_image_validate(image, sizeof image, false) == 0);
    valid(); h->phoff = ~(u64)0; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); h->phnum = 65535; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); h->entry += 4000; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->filesz = 8192; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->vaddr = ~(u64)0 - 5; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->memsz = ELF_IMAGE_LIMIT + 1; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->flags = 6; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->type = 3; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); s->align = 3; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); h->phnum = 2; s[1] = s[0]; assert(elf_image_validate(image, sizeof image, true) < 0);
    valid(); for (u32 n = 0; n < 4112; n++) assert(elf_image_validate(image, n, true) < 0);
    u32 rng = 17;
    for (u32 i = 0; i < 5000; i++) {
        valid();
        for (u32 j = 0; j < 8; j++) {
            rng = rng * 1664525u + 1013904223u;
            image[rng % 128] ^= (u8)(rng >> 16);
        }
        elf_image_validate(image, sizeof image, true);
    }
    puts("elf_image: valid, foreign, malformed, overlap and truncated images checked");
}
