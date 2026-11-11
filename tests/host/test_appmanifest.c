/* tests/host/test_appmanifest.c -- app.toml parser. */
#include "pure.h"
#include "appmanifest.h"
#include <assert.h>

static bool P(const char *t, app_manifest_t *m, am_error_t *e) { return am_parse(t, (u32)strlen(t), m, e); }

int main(void) {
    app_manifest_t m; am_error_t e;
    const char *full =
        "# a comment\r\n"
        "id = \"notes2\"\r\n"
        "name = \"Notes \\\"Two\\\"\"   # trailing comment\n"
        "version = '1.2.0'\n"
        "executable = \"bin/main\"\n"
        "icon = \"icon.cri\"\n"
        "description = \"Take notes\"\n"
        "file_types = [\"TXT\", \".md\",\n"
        "              \"care\" # comment inside\n"
        "             ]\n"
        "[permissions]\n"
        "gui = true\n"
        "net = false\n"
        "fs.read = true\n"
        "allow = [\"fs.write\", \"clipboard\"]\n"
        "[window]\n"
        "title = \"Notes\"\n"
        "width = 800\n"
        "height = 600\n"
        "min_width = 320\n"
        "resizable = false\n"
        "background = true\n"
        "[extra]\n"
        "anything = [\"x\"]\n";   /* values in unknown tables are not interpreted */
    if (!P(full, &m, &e)) fprintf(stderr, "err line %u: %s\n", e.line, e.msg);
    assert(P(full, &m, &e));
    assert(!strcmp(m.id, "notes2") && !strcmp(m.name, "Notes \"Two\""));
    assert(!strcmp(m.version, "1.2.0") && !strcmp(m.executable, "bin/main"));
    assert(!strcmp(m.icon, "icon.cri") && m.n_file_types == 3);
    assert(!strcmp(m.file_types[0], "txt") && !strcmp(m.file_types[1], "md"));
    assert(am_handles_ext(&m, "MD") && am_handles_ext(&m, ".Txt") && !am_handles_ext(&m, "png") && !am_handles_ext(&m, ""));
    assert(m.permissions == (AM_PERM_GUI | AM_PERM_FS_READ | AM_PERM_FS_WRITE | AM_PERM_CLIPBOARD | AM_PERM_BACKGROUND));
    assert(m.window.width == 800 && m.window.height == 600 && m.window.min_width == 320);
    assert(!m.window.resizable && m.window.single_instance && !strcmp(m.window.title, "Notes"));
    char ps[64];
    am_perms_string(m.permissions, ps, sizeof ps);
    assert(!strcmp(ps, "gui,fs.read,fs.write,clipboard,background"));
    am_perms_string(m.permissions, ps, 8);       /* truncates on a whole name */
    assert(!strcmp(ps, "gui"));

    /* defaults */
    assert(P("id=\"a\"\nexecutable=\"x\"\n", &m, &e));
    assert(!strcmp(m.name, "a") && !strcmp(m.version, "0.0.0") && m.window.width == 640 &&
           m.window.resizable && !strcmp(m.window.title, "a") && m.permissions == 0);

    /* errors carry line numbers */
    assert(!P("id=\"a\"\nexecutable = /bin/x\n", &m, &e) && e.line == 2);
    assert(!P("name=\"x\"\nexecutable=\"x\"\n", &m, &e) && e.line == 0 && strstr(e.msg, "id"));
    assert(!P("id=\"a\"\n", &m, &e) && strstr(e.msg, "executable"));
    assert(!P("id=\"A b\"\nexecutable=\"x\"\n", &m, &e) && e.line == 1);
    assert(!P("id=\"a\"\nexecutable=\"/etc/passwd\"\n", &m, &e) && e.line == 2);
    assert(!P("id=\"a\"\nexecutable=\"../x\"\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"a/../x\"\n", &m, &e));
    assert(P("id=\"a\"\nexecutable=\"a..b/x\"\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\n[permissions]\nroot = true\n", &m, &e) && e.line == 4);
    assert(!P("id=\"a\"\nexecutable=\"x\"\n[permissions]\ngui = \"yes\"\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\n[permissions]\n[permissions]\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\n[window]\nwidth = 0\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\n[window]\nwidth = abc\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\nfile_types = [\"a\"\n", &m, &e) && e.line == 3);
    assert(!P("id=\"a\"\nexecutable=\"x\"\nfile_types = [\"bad ext\"]\n", &m, &e));
    assert(!P("id=\"a\"\nexecutable=\"x\"\nfile_types = [\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\"]\n", &m, &e));
    assert(!P("id=\"a\nexecutable=\"x\"\n", &m, &e) && e.line == 1);
    assert(!P("id \"a\"\n", &m, &e));
    assert(!P("[window\n", &m, &e));
    assert(!P("id=\"a\" junk\nexecutable=\"x\"\n", &m, &e));
    assert(!am_parse(NULL, 0, &m, &e));
    assert(P("", &m, &e) == false);
    /* min size clamps to size */
    assert(P("id=\"a\"\nexecutable=\"x\"\n[window]\nwidth=100\nheight=50\n", &m, &e));
    assert(m.window.min_width == 100 && m.window.min_height == 50);

    assert(!strcmp(am_ext_of("a/b.c/readme"), "") && !strcmp(am_ext_of("x.TXT"), "TXT") &&
           !strcmp(am_ext_of(".hidden"), "") && !strcmp(am_ext_of("a."), ""));
    puts("appmanifest OK");
    return 0;
}
