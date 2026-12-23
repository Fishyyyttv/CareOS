/* Reading a Linux program's .desktop file (gui/wl/dentry.c). */
#include <stdio.h>
#include <string.h>
#include "../../gui/wl/dentry.h"
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static dentry_t d;
static bool parse(const char *s) { return dentry_parse("x", s, (u32)strlen(s), &d); }
static const char *ex(const char *s) { static char o[64]; dentry_exec(s, "My App", o, sizeof o); return o; }
int main(void) {
    CHECK(parse("# note\n[Desktop Entry]\nType=Application\nName=Widget Factory\nName[de]=Fabrik\nComment = Shows widgets \r\nExec=gtk3-widget-factory %U\nIcon=gtk3-widget-factory\n"
                "StartupWMClass=wf\n[Desktop Action new]\nName=New window\nExec=other\n"));
    CHECK(!strcmp(d.id, "x") && !strcmp(d.name, "Widget Factory") && !strcmp(d.comment, "Shows widgets") && !strcmp(d.exec, "gtk3-widget-factory %U") && !strcmp(d.wmclass, "wf") && d.shown);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nNoDisplay=true") && !d.shown);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nTerminal=true\n") && !d.shown);     /* no window of its own */
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nOnlyShowIn=GNOME;KDE;\n") && !d.shown);
    CHECK(!parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nHidden=true\n"));
    CHECK(!parse("[Desktop Entry]\nType=Link\nName=A\nExec=a\n") && !parse("[Desktop Entry]\nType=Application\nExec=a\n") && !parse("[Desktop Entry]\nType=Application\nName=A\n") && !parse(""));
    /* More than one window: only a program that says it can open a new one, and not one that says it has just one. */
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nActions=private;new-window;\n") && d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nActions=new-empty-window\n") && d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nActions=PlayPause;Next;\n") && !d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\n") && !d.multi);
    CHECK(parse("[Desktop Entry]\nSingleMainWindow=true\nType=Application\nName=A\nExec=a\nActions=new-window;\n") && !d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nActions=new-window;\nX-GNOME-SingleWindow=true\n") && !d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nCategories=Network;WebBrowser;\n") && d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nCategories=TerminalEmulator\n") && d.multi);
    CHECK(parse("[Desktop Entry]\nType=Application\nName=A\nExec=a\nCategories=Audio;Music;Player;AudioVideo;\nActions=PlayPause;\n") && !d.multi);
    char big[600]; int n = sprintf(big, "[Desktop Entry]\nType=Application\nExec=a\nName=a");
    for (int i = 0; i < 100; i++) n += sprintf(big + n, "\xC3\xA9");
    CHECK(parse(big) && strlen(d.name) == sizeof d.name - 1 && (d.name[strlen(d.name) - 2] & 0xff) == 0xC3);   /* cut between letters */
    n = sprintf(big, "[Desktop Entry]\nType=Application\nName=a\nExec="); memset(big + n, 'x', 400); big[n + 400] = 0;
    CHECK(!parse(big));                                                     /* half a command is not started */
    CHECK(!strcmp(ex("firefox %u"), "firefox") && !strcmp(ex("a %F --x=%% -n %c %i b"), "a --x=% -n \"My App\" b"));
    CHECK(!strcmp(ex("sh -c \"echo 50%% %f\""), "sh -c \"echo 50% \"") && !strcmp(ex("a %"), "a") && !strcmp(ex(""), ""));
    CHECK(dentry_exec("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "", big, 16) == false);
    CHECK(dentry_is(&d, "X") && !dentry_is(&d, "") && !dentry_is(&d, "xy"));
    printf(fails ? "test_dentry: %d failed\n" : "test_dentry: ok\n", fails);
    return fails != 0;
}
