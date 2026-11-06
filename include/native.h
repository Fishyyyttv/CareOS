#ifndef CAREOS_NATIVE_H
#define CAREOS_NATIVE_H
#include "kernel.h"

/* Synchronous, bounded console programs. Negative results are launch errors;
 * nonnegative results are the program's exit status (124 = timeout). */
int native_run(const char *path_or_name, const char *input, char *out, u32 cap);
int native_install(const char *source, const char *name);
int native_remove(const char *name);
const char *native_error(int code);
void native_boot_import(u64 mbi);
void native_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap);
void native_selftest(void);

void syscall_prepare(int tid, const char *input, char *out, u32 cap, const char *home);
void syscall_release(int tid);
void task_reap(int tid);
int task_exit_status(int tid);
__attribute__((noreturn)) void task_exit_with_status(int status);
#endif
