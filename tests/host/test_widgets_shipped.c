/* Every widget CareOS comes with can be read, and its script loads. */
#include "cwidget.h"
#include "carevm.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>

static bool nop(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)vm; (void)a; (void)n; (void)r; return true; }
int main(void) {
    static cw_t w; static char b[CW_FILE_MAX + 1], path[300];
    static const char *const N[] = { "get", "set", "launch", "flow", "volume", "mute", "media_toggle", "media_seek", "notify", "dismiss", "pip_ask" };
    DIR *d = opendir("widgets"); assert(d);
    u32 n = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strstr(e->d_name, ".cwidget")) continue;
        snprintf(path, sizeof path, "widgets/%s", e->d_name);
        FILE *f = fopen(path, "rb"); assert(f);
        u32 len = (u32)fread(b, 1, sizeof b, f); fclose(f);
        if (!cw_parse(&w, b, len)) { printf("%s, line %u: %s\n", e->d_name, w.err_line, w.err); return 1; }
        if (w.script) {
            cv_vm *vm = cv_new(NULL);
            for (u32 i = 0; i < sizeof N / sizeof N[0]; i++) cv_register(vm, N[i], nop, N[i]);
            if (!cv_load(vm, w.pool + w.script, (u32)strlen(w.pool + w.script)) || !cv_run(vm)) { printf("%s: script: %s\n", e->d_name, cv_error(vm)); return 1; }
            cv_free(vm);
        }
        n++;
    }
    closedir(d);
    assert(n >= 8);
    printf("%u widgets ok\n", n); return 0;
}
