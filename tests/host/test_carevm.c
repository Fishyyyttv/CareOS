/* tests/host/test_carevm.c -- Care v2 language core: old scripts still work, new features, limits. */
#include "pure.h"
#include "carevm.h"
#include <assert.h>

static char out[8192]; static u32 outn;
static void sink(void *u, const char *s, u32 n) { (void)u; if (outn + n < sizeof out) { memcpy(out + outn, s, n); outn += n; out[outn] = 0; } }

/* Run a whole script; returns the VM (caller frees) with output in out[]. */
static cv_vm *run(const char *src, bool *ok) {
    outn = 0; out[0] = 0;
    cv_vm *vm = cv_new(0); assert(vm);
    cv_set_print(vm, sink, 0);
    *ok = cv_load(vm, src, (u32)strlen(src)) && cv_run(vm);
    return vm;
}
static bool runs(const char *src, const char *want) {
    bool ok; cv_vm *vm = run(src, &ok);
    bool match = ok && strcmp(out, want) == 0;
    if (!match) printf("FAIL: %s\n  err=%s line=%u\n  got=[%s] want=[%s]\n", src, cv_error(vm), cv_error_line(vm), out, want);
    cv_free(vm); return match;
}
static bool fails(const char *src, const char *msg_part) {
    bool ok; cv_vm *vm = run(src, &ok);
    bool match = !ok && strstr(cv_error(vm), msg_part) != 0;
    if (!match) printf("FAIL(expected error '%s'): %s\n  ok=%d err=%s\n", msg_part, src, ok, cv_error(vm));
    cv_free(vm); return match;
}

/* The three scripts CareOS seeds into /system/samples, verbatim. */
static void test_seeded_samples_unchanged(void) {
    assert(runs("# Hello World in Care language\nvar name = \"CareOS\";\nprint \"Hello from \" + name + \"!\";\nvar x = 42;\nprint \"The answer is \" + x;\n",
                "Hello from CareOS!\nThe answer is 42\n"));
    assert(runs("var i = 1;\nwhile (i <= 5) {\n    print i;\n    i = i + 1;\n}\nprint \"Done!\";\n", "1\n2\n3\n4\n5\nDone!\n"));
    assert(runs("var score = 85;\nprint \"Score: \" + score;\nif (score >= 90) {\n print \"Grade: A\";\n} else {\n if (score >= 80) {\n print \"Grade: B\";\n } else {\n print \"Grade: F\";\n }\n}\n",
                "Score: 85\nGrade: B\n"));
}
static void test_functions_and_recursion(void) {
    assert(runs("func add(a, b) { return a + b; }\nprint add(2, 3);\n", "5\n"));
    assert(runs("func fact(n) { if (n <= 1) { return 1; } return n * fact(n - 1); }\nprint fact(10);\n", "3628800\n"));
    assert(runs("print later(4);\nfunc later(x) { return x * 2; }\n", "8\n"));                   /* defined after use */
    assert(runs("func f(a,b,c,d,e,f2) { return a+b+c+d+e+f2; }\nprint f(1,2,3,4,5,6);\n", "21\n"));   /* more than 4 params */
}
static void test_operators(void) {
    assert(runs("print 7 % 3; print 10 / 3; print -4 + 1; print 2 + 3 * 4;\n", "1\n3\n-3\n14\n"));
    assert(runs("print 1 < 2 && 2 < 3; print 0 || 5; print !0; print !7;\n", "1\n1\n1\n0\n"));
    assert(runs("print \"a\" + \"b\" + 1; print \"5\" == 5; print \"abc\" < \"abd\";\n", "ab1\n1\n1\n"));
    assert(runs("print 5 / 0; print 5 % 0;\n", "0\n0\n"));
    assert(runs("var a = 1; a += 4; a *= 3; a -= 5; a /= 2; print a;\n", "5\n"));
    assert(runs("print 0x1F;\n", "31\n"));
}
static void test_control_flow(void) {
    assert(runs("var s = 0; for i in range(5) { s += i; } print s;\n", "10\n"));
    assert(runs("for (i in range(2, 8, 3)) { print i; }\n", "2\n5\n"));
    assert(runs("var n = 0; while true { n += 1; if n == 3 { break; } } print n;\n", "3\n"));
    assert(runs("var t = 0; for i in range(6) { if i % 2 == 1 { continue; } t += i; } print t;\n", "6\n"));
    assert(runs("if 0 { print 1; } else if 0 { print 2; } else { print 3; }\n", "3\n"));
    assert(runs("for c in \"abc\" { print c; }\n", "a\nb\nc\n"));
}
static void test_lists_and_maps(void) {
    assert(runs("var l = [1, 2, 3]; push(l, 4); print len(l); print l[3]; l[0] = 9; print l;\n", "4\n4\n[9, 2, 3, 4]\n"));
    assert(runs("var m = {name: \"Ada\", age: 36}; m.age += 1; m[\"x\"] = [1]; print m.age; print has(m, \"x\"); print len(keys(m));\n", "37\n1\n3\n"));
    assert(runs("var l = [3, 1, 2]; sort(l); print l; reverse(l); print l; print pop(l); print join(l, \"-\");\n", "[1, 2, 3]\n[3, 2, 1]\n1\n3-2\n"));
    assert(runs("var l = [1, 2, 3]; insert(l, 1, 7); remove(l, 0); print l; print slice(l, 1, 3); print contains(l, 7);\n", "[7, 2, 3]\n[2, 3]\n1\n"));
    assert(runs("var m = {}; m.a = 1; delete(m, \"a\"); print len(m); print m.zzz;\n", "0\nnil\n"));
}
static void test_strings(void) {
    assert(runs("print len(\"hello\"); print upper(\"abC\"); print lower(\"ABc\"); print substr(\"hello\", 1, 3);\n", "5\nABC\nabc\nell\n"));
    assert(runs("print find(\"hello\", \"ll\"); print find(\"hello\", \"z\"); print replace(\"a-b-c\", \"-\", \"+\"); print trim(\"  x \");\n", "2\n-1\na+b+c\nx\n"));
    assert(runs("print split(\"a,b,c\", \",\"); print join([1, 2], \", \"); print int(\"-42\") + 1; print str(7) + \"!\"; print chr(65) + chr(ord(\"B\"));\n", "[\"a\", \"b\", \"c\"]\n1, 2\n-41\n7!\nAB\n"));
    assert(runs("print startswith(\"hello\", \"he\"); print endswith(\"hello\", \"lo\"); print \"x\\ty\\n\" + \"z\";\n", "1\n1\nx\ty\nz\n"));
    /* strings longer than the old 63-char limit */
    assert(runs("var s = \"0123456789\"; var i = 0; while i < 5 { s = s + s; i += 1; } print len(s);\n", "320\n"));
}
static void test_errors_carry_line_numbers(void) {
    bool ok; cv_vm *vm = run("var a = 1;\nvar b = 2;\nprint c;\n", &ok);
    assert(!ok && cv_error_line(vm) == 3 && strstr(cv_error(vm), "undefined variable c"));
    cv_free(vm);
    assert(fails("print 1 +;\n", "unexpected token"));
    assert(fails("func f() { return 1; }\nf(1);\n", "wrong number of arguments"));
    assert(fails("nosuch(1);\n", "unknown function"));
    assert(fails("var l = [1]; print l[5];\n", "out of range"));
    assert(fails("func len(x) { return 1; }\n", "cannot redefine built-in"));
    assert(fails("if 1 { func g() { } }\n", "top level"));
    assert(fails("print \"abc;\n", "unexpected"));
    assert(fails("print -\"x\";\n", "negate"));
}
static void test_limits_stop_runaway_scripts(void) {
    assert(fails("while true { }\n", "ran too long"));
    assert(fails("func f(n) { return f(n + 1); }\nf(0);\n", "nested too deeply"));
    assert(fails("var s = \"x\"; while true { s = s + s; }\n", "too long"));
    assert(fails("var l = []; while true { push(l, 1); }\n", "too large"));
    /* 80 nested parentheses exceed the parser's depth cap */
    char deep[400]; u32 n = 0; memcpy(deep, "print ", 6); n = 6;
    for (int i = 0; i < 80; i++) deep[n++] = '(';
    deep[n++] = '1';
    for (int i = 0; i < 80; i++) deep[n++] = ')';
    deep[n] = 0;
    assert(fails(deep, "nested too deeply"));
}
static void test_callbacks_and_gc(void) {
    cv_vm *vm = cv_new(0); cv_set_print(vm, sink, 0); outn = 0;
    const char *src = "var count = 0; var log = [];\nfunc on_tick(n) { count += n; push(log, \"t\" + count); if len(log) > 3 { remove(log, 0); } return count; }\nfunc peek() { return log; }\n";
    assert(cv_load(vm, src, (u32)strlen(src)) && cv_run(vm));
    assert(cv_has_func(vm, "on_tick") && !cv_has_func(vm, "on_nothing"));
    cv_val r;
    for (int i = 1; i <= 2000; i++) { cv_val a = cv_int(1); assert(cv_call(vm, "on_tick", &a, 1, &r)); assert(r.t == CV_INT && r.i == i); }
    assert(cv_call(vm, "peek", 0, 0, &r) && r.t == CV_LIST);
    cv_free(vm);
}
/* A script that keeps a little more alive every frame must be stopped, not allowed to eat the kernel heap. */
static void test_live_memory_is_capped_across_calls(void) {
    cv_vm *vm = cv_new(0);
    const char *src = "var keep = [];\nfunc grow() { var s = \"0123456789\"; var i = 0; while i < 14 { s = s + s; i += 1; } push(keep, s); }\n";   /* ~160 KB a call */
    assert(cv_load(vm, src, (u32)strlen(src)) && cv_run(vm));
    cv_set_limits(vm, 0, 2u << 20);                       /* the per-call budget an app gets */
    int calls = 0; bool ok = true;
    while (ok && calls < 2000) { ok = cv_call(vm, "grow", 0, 0, 0); if (ok) calls++; }
    assert(!ok && calls > 10 && calls < 1000);            /* it ran for a while, then was stopped */
    assert(strstr(cv_error(vm), "out of memory"));
    cv_free(vm);
}
/* "1+1+1+..." is a tree as deep as the expression is long; evaluating it must not overflow the C stack. */
static void test_very_long_expressions_do_not_overflow_the_stack(void) {
    static char big[200000]; u32 n = (u32)sprintf(big, "var x = 1");
    for (int i = 0; i < 60000; i++) { big[n++] = '+'; big[n++] = '1'; }
    big[n++] = ';'; big[n] = 0;
    assert(fails(big, "too deep"));
    n = (u32)sprintf(big, "var l = [[1]]; var x = l");
    for (int i = 0; i < 30000; i++) { memcpy(big + n, "[0]", 3); n += 3; }
    big[n++] = ';'; big[n] = 0;
    assert(fails(big, "too deep") || fails(big, "cannot be indexed") || fails(big, "out of range"));
}
static bool dbl(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { if (n != 1 || a[0].t != CV_INT) return cv_fail(vm, "dbl needs a number"); *r = cv_int(a[0].i * 2); return true; }
static void test_host_natives(void) {
    cv_vm *vm = cv_new(0); cv_set_print(vm, sink, 0); outn = 0; out[0] = 0;
    assert(cv_register(vm, "dbl", dbl, "dbl(n)"));
    assert(cv_native_count(vm) > 30 && !strcmp(cv_native_name(vm, cv_native_count(vm) - 1), "dbl"));
    const char *src = "print dbl(21);\nprint dbl(\"x\");\n";
    assert(cv_load(vm, src, (u32)strlen(src)));
    assert(!cv_run(vm) && !strcmp(out, "42\n") && strstr(cv_error(vm), "dbl needs") && cv_error_line(vm) == 2);
    cv_free(vm);
}

int main(void) {
    test_seeded_samples_unchanged();
    test_functions_and_recursion();
    test_operators();
    test_control_flow();
    test_lists_and_maps();
    test_strings();
    test_errors_carry_line_numbers();
    test_limits_stop_runaway_scripts();
    test_callbacks_and_gc();
    test_live_memory_is_capped_across_calls();
    test_very_long_expressions_do_not_overflow_the_stack();
    test_host_natives();
    puts("carevm: ok");
    return 0;
}
