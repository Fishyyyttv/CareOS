/* tests/host/test_fpath.c -- breadcrumbs, typed paths, sizes, search, dates. */
#include "pure.h"
#include "fpath.h"
#include <assert.h>

int main(void) {
    fp_crumb_t c[8];
    u32 n = fp_crumbs("/home/user/Pictures/2026", "/home/user", c, 8);
    assert(n == 3);
    assert(!strcmp(c[0].label, "Home") && !strcmp(c[0].path, "/home/user"));
    assert(!strcmp(c[1].label, "Pictures") && !strcmp(c[1].path, "/home/user/Pictures"));
    assert(!strcmp(c[2].label, "2026") && !strcmp(c[2].path, "/home/user/Pictures/2026"));
    n = fp_crumbs("/home/user", "/home/user", c, 8);
    assert(n == 1 && !strcmp(c[0].label, "Home"));
    n = fp_crumbs("/home/username2/x", "/home/user", c, 8);       /* not inside home */
    assert(n == 4 && !strcmp(c[0].label, "CareOS disk") && !strcmp(c[0].path, "/") && !strcmp(c[1].path, "/home"));
    n = fp_crumbs("/", "/home/user", c, 8);
    assert(n == 1 && !strcmp(c[0].path, "/"));
    n = fp_crumbs("/a/b/c/d/e", "", c, 3);                         /* keep the first and the last two */
    assert(n == 3 && !strcmp(c[0].path, "/") && !strcmp(c[1].label, "d") && !strcmp(c[2].path, "/a/b/c/d/e"));
    n = fp_crumbs("//a//b/", "", c, 8);
    assert(n == 3 && !strcmp(c[1].path, "//a") && !strcmp(c[2].label, "b"));

    char o[FP_MAX];
    assert(fp_resolve("/home/user", "/home/user", "~", o, sizeof o) && !strcmp(o, "/home/user"));
    assert(fp_resolve("/x", "/home/user", "~/Documents/", o, sizeof o) && !strcmp(o, "/home/user/Documents"));
    assert(fp_resolve("/home/user/Pictures", "/home/user", "..", o, sizeof o) && !strcmp(o, "/home/user"));
    assert(fp_resolve("/home/user", "/home/user", "Pictures/../Documents/./x", o, sizeof o) && !strcmp(o, "/home/user/Documents/x"));
    assert(fp_resolve("/home", "/home/user", "../../..", o, sizeof o) && !strcmp(o, "/"));
    assert(fp_resolve("/home", "/home/user", "//var///log/", o, sizeof o) && !strcmp(o, "/var/log"));
    assert(fp_resolve("/", "/home/user", "  /etc  ", o, sizeof o) && !strcmp(o, "/etc"));
    assert(fp_resolve("/", "/h", "~x", o, sizeof o) && !strcmp(o, "/~x"));   /* only "~" and "~/" mean home */
    assert(!fp_resolve("/", "/h", "/abcdefghij", o, 8));

    char s[24];
    fp_size(0, s); assert(!strcmp(s, "0 bytes"));
    fp_size(1, s); assert(!strcmp(s, "1 byte"));
    fp_size(1023, s); assert(!strcmp(s, "1023 bytes"));
    fp_size(1024, s); assert(!strcmp(s, "1 KB"));
    fp_size(1536, s); assert(!strcmp(s, "1.5 KB"));
    fp_size(12 * 1024 + 900, s); assert(!strcmp(s, "12 KB"));
    fp_size(3670016, s); assert(!strcmp(s, "3.5 MB"));
    fp_size(1288490189ull, s); assert(!strcmp(s, "1.2 GB"));

    const char *txt = "Hello World\nsecond Line here\n";
    assert(fp_find_ci(txt, (u32)strlen(txt), "world") == 6);
    assert(fp_find_ci(txt, (u32)strlen(txt), "LINE") == 19);
    assert(fp_find_ci(txt, 5, "world") == -1);                     /* respects len */
    assert(fp_find_ci(txt, (u32)strlen(txt), "") == 0);
    assert(fp_name_has("Report.PDF", "pdf") && !fp_name_has("a", "ab"));
    char sn[32];
    fp_snippet(txt, (u32)strlen(txt), 19, sn, sizeof sn); assert(!strcmp(sn, "second Line here"));
    fp_snippet("\t  x\ty", 6, 3, sn, sizeof sn); assert(!strcmp(sn, "x y"));

    char d[20];
    fp_date(0, d); assert(d[0] == '\0');
    fp_date(1796481780u, d); assert(!strcmp(d, "2026-12-05 14:43"));
    fp_date(951782400u, d); assert(!strcmp(d, "2000-02-29 00:00"));
    assert(fp_unix(2026, 12, 5, 14, 43, 0) == 1796481780u && fp_unix(2000, 2, 29, 0, 0, 0) == 951782400u && fp_unix(1969, 1, 1, 0, 0, 0) == 0);
    char p[10];
    fp_perms(0755, p); assert(!strcmp(p, "rwxr-xr-x"));
    fp_perms(0640, p); assert(!strcmp(p, "rw-r-----"));
    puts("fpath OK");
    return 0;
}
