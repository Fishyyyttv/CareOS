/* CareOS kernel/linux/lx_side.h -- the big folders of a programming project (lx_side.c).
 * id: the number of the CareOS folder's node; gen: its i_generation. */
#ifndef CAREOS_LX_SIDE_H
#define CAREOS_LX_SIDE_H
#include "lx_vfs.h"
void lx_side_init(lx_node_t *root);
void lx_side_tend(void);
bool lx_side_maybe(u64 id);
lx_node_t *lx_side_get(u64 id, u32 gen);
int  lx_side_new(u64 id, u32 gen, u32 mode, const cred_t *c);
int  lx_side_remove(u64 id, u32 gen);
bool lx_side_wanted(const char *name, bool cargo);
i64  lx_care_generation(u32 ino);          /* of a folder of CareOS's disk; -1: there is no such folder (lx_fs_careos.c) */
#endif
