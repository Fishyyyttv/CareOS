/* tests/host/test_store_catalog.c -- every package in store/ is well-formed, and every script in it
 * (the CareStudio lessons and the sample apps) loads, runs and survives simulated frames, keys and
 * clicks against stand-ins for the app natives. Run from the repository root (make host-test). */
#include "pure.h"
#include "carevm.h"
#include <assert.h>
#include <dirent.h>

typedef struct { const char *name; u32 lo, hi; } stub_t;
/* Mirror of apps/app_script.c NATIVES (arity as enforced there). The test below fails if the two drift. */
static const stub_t STUBS[] = {
    { "clear", 1, 1 }, { "rect", 5, 5 }, { "rrect", 6, 6 }, { "frame", 5, 5 }, { "line", 5, 5 }, { "circle", 4, 4 },
    { "ring", 4, 4 }, { "text", 4, 6 }, { "mono", 4, 6 }, { "text_width", 1, 2 }, { "text_height", 0, 1 },
    { "width", 0, 0 }, { "height", 0, 0 }, { "rgb", 3, 3 }, { "ms", 0, 0 }, { "title", 1, 1 }, { "alert", 1, 1 },
    { "quit", 0, 0 }, { "beep", 1, 1 }, { "pip_say", 1, 1 }, { "pip_mood", 1, 1 },
    { "save", 2, 2 }, { "load", 1, 1 }, { "exists", 1, 1 }, { "remove_file", 1, 1 }, { "files", 0, 0 },
};
#define NSTUB (sizeof STUBS / sizeof STUBS[0])

static char saved_name[64], saved_text[256]; static bool have_saved;
static u32 fake_ms;
static char outbuf[4096]; static u32 outn;
static void sink(void *u, const char *s, u32 n) { (void)u; if (outn + n < sizeof outbuf) { memcpy(outbuf + outn, s, n); outn += n; outbuf[outn] = 0; } }

static bool stub(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)a;
    /* identify which stub we are: the VM tells us via the call; we dispatch on a per-name wrapper below */
    (void)vm; (void)n; (void)r; return true;
}
#define W(NAME, BODY) static bool st_##NAME(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)vm; (void)a; (void)n; (void)r; BODY return true; }
W(noop, ) W(width, *r = cv_int(480);) W(height, *r = cv_int(320);) W(ms, fake_ms += 16; *r = cv_int((i32)fake_ms);)
W(rgb, *r = cv_int((a[0].i << 16) | (a[1].i << 8) | a[2].i);)
W(text_width, *r = cv_int((i32)cv_strlen(a[0]) * 8);) W(text_height, *r = cv_int(16);)
W(files, *r = cv_str(vm, "", 0);) W(exists, *r = cv_int(have_saved);) W(remove_file, *r = cv_int(0);)
W(pip_mood, *r = cv_int(1);)
static bool st_save(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)n; strncpy(saved_name, cv_cstr(a[0]), sizeof saved_name - 1); strncpy(saved_text, cv_cstr(a[1]), sizeof saved_text - 1);
    have_saved = true; *r = cv_int(1); return true;
}
static bool st_load(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)n; *r = (have_saved && !strcmp(saved_name, cv_cstr(a[0]))) ? cv_str(vm, saved_text, (u32)strlen(saved_text)) : cv_nil(); return true;
}
static bool st_text(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; (void)n; if (a[2].t != CV_STR) return cv_fail(vm, "text needs a string as its third argument"); return true;
}

typedef struct { const char *name; cv_native_fn fn; } impl_t;
static const impl_t IMPLS[] = {
    { "clear", st_noop }, { "rect", st_noop }, { "rrect", st_noop }, { "frame", st_noop }, { "line", st_noop }, { "circle", st_noop },
    { "ring", st_noop }, { "text", st_text }, { "mono", st_text }, { "text_width", st_text_width }, { "text_height", st_text_height },
    { "width", st_width }, { "height", st_height }, { "rgb", st_rgb }, { "ms", st_ms }, { "title", st_noop }, { "alert", st_noop },
    { "quit", st_noop }, { "beep", st_noop }, { "pip_say", st_noop }, { "pip_mood", st_pip_mood },
    { "save", st_save }, { "load", st_load }, { "exists", st_exists }, { "remove_file", st_remove_file }, { "files", st_files },
};

/* Arity wrapper: the real natives reject wrong argument counts, so the stand-ins must too. */
static const stub_t *arity_of(const char *name) { for (u32 i = 0; i < NSTUB; i++) if (!strcmp(STUBS[i].name, name)) return &STUBS[i]; return 0; }
#define ARITY_WRAP(IDX) static bool aw_##IDX(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { \
    const stub_t *s = &STUBS[IDX]; if (n < s->lo || n > s->hi) return cv_fail(vm, "wrong number of arguments"); return IMPLS[IDX].fn(vm, a, n, r); }
ARITY_WRAP(0) ARITY_WRAP(1) ARITY_WRAP(2) ARITY_WRAP(3) ARITY_WRAP(4) ARITY_WRAP(5) ARITY_WRAP(6) ARITY_WRAP(7) ARITY_WRAP(8)
ARITY_WRAP(9) ARITY_WRAP(10) ARITY_WRAP(11) ARITY_WRAP(12) ARITY_WRAP(13) ARITY_WRAP(14) ARITY_WRAP(15) ARITY_WRAP(16) ARITY_WRAP(17)
ARITY_WRAP(18) ARITY_WRAP(19) ARITY_WRAP(20) ARITY_WRAP(21) ARITY_WRAP(22) ARITY_WRAP(23) ARITY_WRAP(24) ARITY_WRAP(25)
static const cv_native_fn WRAPPED[] = { aw_0, aw_1, aw_2, aw_3, aw_4, aw_5, aw_6, aw_7, aw_8, aw_9, aw_10, aw_11, aw_12,
    aw_13, aw_14, aw_15, aw_16, aw_17, aw_18, aw_19, aw_20, aw_21, aw_22, aw_23, aw_24, aw_25 };

static char *slurp(const char *path, u32 *n) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)len + 1); if (fread(b, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(b); return 0; }
    b[len] = 0; fclose(f); *n = (u32)len; return b;
}

static void test_stubs_match_app_script_natives(void) {
    u32 n; char *src = slurp("apps/app_script.c", &n); assert(src);
    assert(NSTUB == sizeof WRAPPED / sizeof WRAPPED[0] && NSTUB == sizeof IMPLS / sizeof IMPLS[0]);
    for (u32 i = 0; i < NSTUB; i++) {
        assert(!strcmp(STUBS[i].name, IMPLS[i].name));
        char pat[64]; snprintf(pat, sizeof pat, "{ \"%s\", n_", STUBS[i].name);
        if (!strstr(src, pat)) { printf("app_script.c has no native named %s\n", STUBS[i].name); assert(0); }
    }
    u32 real = 0; for (const char *p = src; (p = strstr(p, "{ \"")) != 0; p += 3) if (!strncmp(p + 3 + strcspn(p + 3, "\""), "\", n_", 5)) real++;
    if (real != NSTUB) printf("app_script.c has %u natives, the test knows %u\n", real, (u32)NSTUB);
    assert(real == NSTUB);
    free(src);
    (void)arity_of; (void)stub;
}

/* Run one script the way the app runtime does. Returns true when nothing failed. */
static bool exercise(const char *label, const char *src, u32 len, u32 perms_fs) {
    (void)perms_fs;
    cv_vm *vm = cv_new(0); assert(vm);
    cv_set_print(vm, sink, 0); outn = 0; outbuf[0] = 0; have_saved = false; fake_ms = 0;
    for (u32 i = 0; i < NSTUB; i++) cv_register(vm, STUBS[i].name, WRAPPED[i], STUBS[i].name);
    bool ok = cv_load(vm, src, len) && cv_run(vm);
    if (!ok) { printf("FAIL %s: %s (line %u)\n", label, cv_error(vm), cv_error_line(vm)); cv_free(vm); return false; }
    static const char *KEYS[] = { "up", "down", "left", "right", " ", "enter", "a", "5", "1", "backspace", "escape", "l", "r", "tab" };
    bool app = cv_has_func(vm, "on_start") || cv_has_func(vm, "on_draw") || cv_has_func(vm, "on_tick");
    if (app) {
        cv_val a1[2], d;
        #define CALL(fn, args, n) do { if (cv_has_func(vm, fn) && !cv_call(vm, fn, args, n, 0)) { \
            printf("FAIL %s in %s: %s (line %u)\n", label, fn, cv_error(vm), cv_error_line(vm)); cv_free(vm); return false; } } while (0)
        CALL("on_start", 0, 0);
        for (int f = 0; f < 200; f++) {
            d = cv_int(16); CALL("on_tick", &d, 1); CALL("on_draw", 0, 0);
            if (f % 7 == 0) { cv_val k = cv_str(vm, KEYS[(f / 7) % 14], (u32)strlen(KEYS[(f / 7) % 14])); CALL("on_key", &k, 1); }
            if (f % 11 == 0) { a1[0] = cv_int(40 + f % 300); a1[1] = cv_int(110 + f % 100); CALL("on_click", a1, 2); CALL("on_drag", a1, 2); CALL("on_rclick", a1, 2); }
        }
        #undef CALL
    }
    cv_free(vm); return true;
}

static void test_every_catalog_package(void) {
    DIR *d = opendir("store"); assert(d);
    struct dirent *e; u32 packages = 0, scripts = 0;
    while ((e = readdir(d)) != 0) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".care")) continue;
        char path[300]; snprintf(path, sizeof path, "store/%s", e->d_name);
        u32 n; char *t = slurp(path, &n); assert(t);
        packages++;
        assert(!strncmp(t, "CARE 1.0\n", 9));
        assert(strstr(t, "\n---END---\n"));
        char exec[128] = "", perms[128] = "", name[64] = "", kind[32] = "";
        for (char *p = t; p && *p && strncmp(p, "---FILES---", 11); p = strchr(p, '\n') ? strchr(p, '\n') + 1 : 0) {
            if (!strncmp(p, "exec=", 5)) sscanf(p + 5, "%127[^\n]", exec);
            if (!strncmp(p, "permissions=", 12)) sscanf(p + 12, "%127[^\n]", perms);
            if (!strncmp(p, "name=", 5)) sscanf(p + 5, "%63[^\n]", name);
            if (!strncmp(p, "kind=", 5)) sscanf(p + 5, "%31[^\n]", kind);
        }
        char want[80]; snprintf(want, sizeof want, "%.*s", (int)(dot - e->d_name), e->d_name);
        if (strcmp(name, want)) { printf("%s: name=%s should match the file name\n", path, name); assert(0); }
        bool is_builtin = !strncmp(exec, "builtin:", 8);
        bool is_script = strlen(exec) > 3 && !strcmp(exec + strlen(exec) - 3, ".cl");
        bool is_theme = !strcmp(kind, "theme") && strstr(t, "FILE theme.ctheme");   /* data-only package: CareHub applies it */
        assert(is_builtin || is_script || is_theme);
        if (is_script) assert(strstr(perms, "gui"));                         /* script apps must be allowed a window */
        /* Run every file section ending in .cl */
        for (char *p = t; (p = strstr(p, "\nFILE ")) != 0;) {
            p += 6; char fname[128]; sscanf(p, "%127[^\n]", fname);
            char *body = strchr(p, '\n') + 1; char *end = strstr(body, "---ENDFILE---");
            assert(end);
            u32 l = (u32)strlen(fname);
            if (l > 3 && !strcmp(fname + l - 3, ".cl")) {
                scripts++;
                u32 blen = (u32)(end - body);
                char label[460]; snprintf(label, sizeof label, "%s:%s", path, fname);
                assert(exercise(label, body, blen, 0));
                /* A script that touches files must have asked for the permission, as the kernel will enforce it. */
                char *copy = (char *)malloc(blen + 1); memcpy(copy, body, blen); copy[blen] = 0;
                bool saves = strstr(copy, "save(") || strstr(copy, "remove_file(");
                bool loads = strstr(copy, "load(") || strstr(copy, "exists(") || strstr(copy, "files(");
                bool studio = is_builtin;                                    /* lessons run under CareStudio, which grants both */
                if (!studio && saves && !strstr(perms, "fs.write")) { printf("%s saves but lacks fs.write\n", label); assert(0); }
                if (!studio && loads && !strstr(perms, "fs.read"))  { printf("%s loads but lacks fs.read\n", label); assert(0); }
                free(copy);
            }
            p = end;
        }
        free(t);
    }
    closedir(d);
    printf("catalog: %u packages, %u scripts checked\n", packages, scripts);
    assert(packages >= 6 && scripts >= 15);
}

int main(void) {
    test_stubs_match_app_script_natives();
    test_every_catalog_package();
    puts("store_catalog: ok");
    return 0;
}
