/* kernel/care_lang.h -- kernel-side bindings of the Care language (see care_lang.c). */
#ifndef CARE_LANG_H
#define CARE_LANG_H
#include "carevm.h"

/* Adds sys_* and pip_* to a VM. Script apps register their own natives on top. */
void care_lang_register_host(cv_vm *vm);
const char *care_lang_last_error(void);   /* message of the last failed care_lang_exec* run */
#endif
