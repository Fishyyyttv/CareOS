/* Looks and look packs (gui/looks.c). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "looks.h"
#include "look.h"
#include "theme_defaults.h"

static const char *const WIDGETS[] = { "clock", "flip", "flows", "media", "notifications", "pip", "stats", "visualizer" };
static bool widget_known(const char *w) { for (u32 i = 0; i < 8; i++) if (!strcmp(w, WIDGETS[i])) return true; return false; }
static bool accent_known(const char *a) { if (!*a) return true; for (u32 i = 0; i < 12; i++) if (!strcmp(a, CD_WALLS[i].name)) return true; return false; }

static u8 buf[1 << 16];

int main(void) {
    /* The built-in Looks: six to eight, every value one the theme service takes. */
    u32 n = looks_count();
    assert(n >= 6 && n <= 8);
    bool light = false, classic = false, moving = false;
    for (u32 i = 0; i < n; i++) {
        const look_preset_t *l = looks_at(i);
        assert(l && l->name[0] && l->blurb[0] && l->wall < LOOKS_WALLS && accent_known(l->accent));
        assert(looks_find(l->name) == (int)i);
        for (u32 k = 0; k < i; k++) assert(strcmp(looks_at(k)->name, l->name));
        const char *t = l->tokens; char nm[32], v[32];
        look_t lk; look_init(&lk);
        while (looks_next_token(&t, nm, sizeof nm, v, sizeof v)) {
            int id = look_find(nm);
            assert(id >= 0 && "a token that does not exist");
            assert(look_put(&lk, id, v) && "a value the token refuses");
        }
        const char *w = l->widgets; char word[24];
        while (looks_next_word(&w, word, sizeof word)) assert(widget_known(word));
        light |= !l->dark; classic |= !l->spatial; moving |= l->wall >= 15;
    }
    assert(light && classic && moving);
    assert(!looks_at(n) && looks_find("nothing") == -1);
    assert(looks_find("DUSK") == looks_find("dusk") && looks_find("dusk") >= 0);

    const char *t = "  radius.window=16   blur.strength=0.5", *t0 = t; char nm[32], v[8];
    assert(looks_next_token(&t, nm, sizeof nm, v, sizeof v) && !strcmp(nm, "radius.window") && !strcmp(v, "16"));
    assert(looks_next_token(&t, nm, sizeof nm, v, sizeof v) && !strcmp(nm, "blur.strength") && !strcmp(v, "0.5"));
    assert(!looks_next_token(&t, nm, sizeof nm, v, sizeof v));
    t = "radius.window"; assert(!looks_next_token(&t, nm, sizeof nm, v, sizeof v));            /* no value */
    t = "a=123456789"; assert(!looks_next_token(&t, nm, sizeof nm, v, sizeof v));              /* does not fit */
    (void)t0;

    /* Names a pack may carry. */
    assert(lookpack_file_ok("sea.jpg") && lookpack_file_ok("My_clock-2.cwidget") && lookpack_file_ok("a.webp"));
    assert(!lookpack_file_ok("../x.png") && !lookpack_file_ok("x/y.png") && !lookpack_file_ok(".look") && !lookpack_file_ok("run.elf"));
    assert(!lookpack_file_ok("") && !lookpack_file_ok("png") && !lookpack_file_ok("x.png\n"));
    assert(!lookpack_file_ok("a123456789a123456789a123456789a123456789.png"));                 /* too long */

    /* There and back. */
    static const u8 PIC[] = { 0x89, 'P', 'N', 'G', 0, '\n', 1, 2, 3 };
    static const char W[] = "widget \"x\" {\n}\n", L[] = "careos-look 1\nradius.window 16\n";
    lookpack_t p; memset(&p, 0, sizeof p);
    strcpy(p.name, "Evening sea"); p.dark = true; p.spatial = true; p.wall = -1; strcpy(p.picture, "sea.png");
    strcpy(p.accent, "Teal"); strcpy(p.widgets, "clock mine");
    p.look = L; p.look_len = (u32)strlen(L);
    strcpy(p.file[0].name, "sea.png"); p.file[0].data = PIC; p.file[0].len = sizeof PIC;
    strcpy(p.file[1].name, "mine.cwidget"); p.file[1].data = (const u8 *)W; p.file[1].len = (u32)strlen(W);
    p.nfile = 2;
    u32 sz = lookpack_write(&p, buf, sizeof buf);
    assert(sz && sz == lookpack_size(&p));
    assert(!lookpack_write(&p, buf, sz - 1));                                               /* too small: nothing */
    lookpack_t q; const char *why = 0;
    assert(lookpack_read(buf, sz, &q, &why));
    assert(!strcmp(q.name, "Evening sea") && q.dark && q.spatial && q.wall == -1 && !strcmp(q.picture, "sea.png"));
    assert(!strcmp(q.accent, "Teal") && !strcmp(q.widgets, "clock mine") && q.look_len == strlen(L) && !memcmp(q.look, L, q.look_len));
    assert(q.nfile == 2 && !strcmp(q.file[0].name, "sea.png") && q.file[0].len == sizeof PIC && !memcmp(q.file[0].data, PIC, sizeof PIC));
    assert(!strcmp(q.file[1].name, "mine.cwidget") && q.file[1].len == strlen(W));

    p.wall = 16; p.picture[0] = 0; p.dark = false; p.spatial = false; p.nfile = 0; p.accent[0] = 0; p.look_len = 0;
    sz = lookpack_write(&p, buf, sizeof buf); assert(sz);
    assert(lookpack_read(buf, sz, &q, &why) && q.wall == 16 && !q.dark && !q.spatial && !q.nfile && !q.accent[0] && !q.look_len);

    /* What a writer will not make. */
    p.wall = 18; assert(!lookpack_write(&p, buf, sizeof buf)); p.wall = 16;
    p.wall = -1; strcpy(p.picture, "gone.png"); assert(!lookpack_write(&p, buf, sizeof buf));   /* the picture is not in it */
    p.wall = 3; p.picture[0] = 0;
    strcpy(p.file[0].name, "../evil.png"); p.file[0].data = PIC; p.file[0].len = sizeof PIC; p.nfile = 1;
    assert(!lookpack_write(&p, buf, sizeof buf));
    strcpy(p.name, "two\nlines"); p.nfile = 0; assert(!lookpack_write(&p, buf, sizeof buf));

    /* What a reader refuses, and what it lets pass. */
    #define READ(s) lookpack_read((const u8 *)(s), (u32)strlen(s), &q, &why)
    assert(READ("CARELOOK 1\nname=A\nwallpaper=2\nend\n") && q.wall == 2 && q.dark && q.spatial);   /* the defaults */
    assert(READ("CARELOOK 1\nname=A\nwallpaper=2\nsparkles=many\nend\n"));                      /* a newer key */
    assert(!READ("CARELOOK 2\nname=A\nend\n") && why && why[0]);
    assert(!READ("hello"));
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=2\n"));                                         /* no end */
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=99\nend\n"));
    assert(!READ("CARELOOK 1\nname=A\npicture=x.png\nend\n"));                                  /* no such file */
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=x.png 100\nabc\nend\n"));               /* runs past the end */
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=../x.png 3\nabc\nend\n"));
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=x.exe 3\nabc\nend\n"));
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=x.png 3\nabc\nfile=x.png 3\nabc\nend\n"));   /* twice */
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nlook=5\nab\nend\n"));
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=x.png -3\nend\n"));
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nfile=x.png 99999999999\nend\n"));
    assert(!READ("CARELOOK 1\nname=\nwallpaper=1\nend\n"));                                     /* no name */
    assert(READ("CARELOOK 1\nname=A\nwallpaper=1\nmode=light\nlayout=classic\nend\n") && !q.dark && !q.spatial);
    assert(!READ("CARELOOK 1\nname=A\nwallpaper=1\nmode=purple\nend\n"));
    {   /* thirteen files */
        static char big[4096]; int k = sprintf(big, "CARELOOK 1\nname=A\nwallpaper=1\n");
        for (int i = 0; i < 13; i++) k += sprintf(big + k, "file=f%d.png 1\nx\n", i);
        sprintf(big + k, "end\n");
        assert(!READ(big));
    }
    puts("test_looks: ok");
    return 0;
}
