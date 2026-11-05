/* kernel/carevm.h -- Care v2 language core (pure; host-tested).
 *
 * A small tree-walking interpreter: ints, strings of any length, lists, maps,
 * nil; func with any number of params and recursion; if/else if/else, while,
 * for-in, break/continue; && || !; indexing and m.key. The host (kernel) adds
 * its own natives with cv_register(). Everything is bounded: nesting depth,
 * call depth, steps per call and bytes allocated per call, so a bad script
 * fails with a message instead of hanging or exhausting the kernel.
 *
 * Memory: objects are linked in a list and swept (mark & sweep) after every
 * top-level cv_run()/cv_call(), never mid-execution, so natives and the
 * evaluator never have to protect temporaries. Values must not be kept by the
 * host across calls (copy strings out). */
#ifndef CAREVM_H
#define CAREVM_H
#include "pure.h"

typedef enum { CV_NIL = 0, CV_INT, CV_STR, CV_LIST, CV_MAP } cv_type_t;
typedef struct cv_obj cv_obj;
typedef struct { u8 t; i32 i; cv_obj *o; } cv_val;

typedef struct cv_vm cv_vm;
typedef bool (*cv_native_fn)(cv_vm *vm, const cv_val *args, u32 n, cv_val *ret);

#define CV_MAX_ARGS   16
#define CV_MAX_DEPTH  64      /* parser nesting and script call depth */

cv_vm *cv_new(void *host);
void   cv_free(cv_vm *vm);
void  *cv_host(cv_vm *vm);

/* name/sig must outlive the VM (string literals). Built-ins cannot be redefined by scripts. */
bool   cv_register(cv_vm *vm, const char *name, cv_native_fn fn, const char *sig);
u32    cv_native_count(cv_vm *vm);
const char *cv_native_name(cv_vm *vm, u32 i);
const char *cv_native_sig(cv_vm *vm, u32 i);

void   cv_set_limits(cv_vm *vm, u32 steps_per_call, u32 bytes_per_call);   /* 0 keeps the default */
void   cv_set_print(cv_vm *vm, void (*sink)(void *user, const char *s, u32 n), void *user);
void   cv_seed(cv_vm *vm, u32 seed);

bool   cv_load(cv_vm *vm, const char *src, u32 len);   /* parse; registers funcs */
bool   cv_run(cv_vm *vm);                              /* top-level statements */
bool   cv_has_func(cv_vm *vm, const char *name);
bool   cv_call(cv_vm *vm, const char *name, const cv_val *args, u32 n, cv_val *ret);

const char *cv_error(cv_vm *vm);       /* "" when the last call succeeded */
u32    cv_error_line(cv_vm *vm);       /* 1-based, 0 if unknown */
bool   cv_fail(cv_vm *vm, const char *msg);   /* for natives: sets the error, returns false */

cv_val cv_nil(void);
cv_val cv_int(i32 i);
cv_val cv_str(cv_vm *vm, const char *s, u32 len);      /* nil on out-of-memory */
const char *cv_cstr(cv_val v);         /* "" unless v is a string; always NUL-terminated */
u32    cv_strlen(cv_val v);
bool   cv_truthy(cv_val v);
#endif
