/* CareOS kernel/linux/lx.h -- the Linux compatibility layer ("personality").
 * Linux programs enter the kernel with `syscall`; CareOS programs keep
 * `int 0x80`. See docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md */
#ifndef CAREOS_LX_H
#define CAREOS_LX_H

#ifdef HOST_TEST
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t i32; typedef int64_t i64;
#define lx_memcpy memcpy
#define lx_memset memset
#else
#include "kernel.h"
#define lx_memcpy kmemcpy
#define lx_memset kmemset
#endif

/* Address-space layout for Linux processes. PML4[0] (0..512 GiB) is the
 * kernel identity map, so nothing Linux may live below LX_USER_MIN. */
#define LX_PIE_BASE   0x0000555555554000ULL
#define LX_STACK_TOP  0x00007ffffffff000ULL
#define LX_STACK_SIZE (8ULL << 20)
#define LX_USER_MIN   0x0000008000000000ULL
#define LX_USER_MAX   0x0000800000000000ULL

#define LX_PROT_R 1u
#define LX_PROT_W 2u
#define LX_PROT_X 4u

#define LX_E_NOTELF  -1
#define LX_E_CAREOS  -2
#define LX_E_INTERP  -3
#define LX_E_LOWADDR -4
#define LX_E_BAD     -5

#define LX_MAX_SEG 16

typedef struct { u64 vaddr, memsz, filesz, offset; u32 prot; } lx_seg_t;
typedef struct {
    u64 base, entry, phdr_vaddr, brk_start;
    u16 phnum, phentsize;
    u32 nseg;
    lx_seg_t seg[LX_MAX_SEG];
} lx_plan_t;

int  lx_elf_plan(const u8 *data, u64 size, lx_plan_t *out);
bool lx_is_linux_elf(const u8 *data, u64 size);

/* Initial process stack (argc, argv, envp, auxv, strings, AT_RANDOM bytes). */
typedef struct { u64 type, val; } lx_auxv_t;
#define LX_AT_NULL    0
#define LX_AT_RANDOM 25
#define LX_AT_EXECFN 31
int lx_stack_build(u8 *img, u64 img_size, u64 top_uva,
                   const char *const *argv, const char *const *envp,
                   const lx_auxv_t *aux, u32 naux, const u8 random16[16],
                   const char *execfn, u64 *out_rsp);

#endif
