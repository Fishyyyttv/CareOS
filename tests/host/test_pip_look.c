/* Pip and the look (gui/pip/pip_look.c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pip/pip_look.h"
#include "looks.h"

static pip_look_now_t now;
static pip_look_plan_t p;
static const char *get(const char *token) {
    for (u32 i = 0; i < p.n; i++) if (!strcmp(p.c[i].token, token)) return p.c[i].value;
    return NULL;
}
/* Every change is one the token takes. */
static void all_valid(void) {
    look_t k; look_init(&k);
    for (u32 i = 0; i < p.n; i++) {
        if (!strcmp(p.c[i].token, "mode")) { assert(!strcmp(p.c[i].value, "dark") || !strcmp(p.c[i].value, "light")); continue; }
        if (!strcmp(p.c[i].token, "accent")) continue;
        int id = look_find(p.c[i].token);
        assert(id >= 0 && look_put(&k, id, p.c[i].value));
    }
}
static bool plan(const char *s) { memset(&p, 0x5A, sizeof p); bool r = pip_look_plan(s, &now, &p); if (r) { all_valid(); assert(p.say[0]); } return r; }

int main(void) {
    for (int i = 0; i < LK_COUNT; i++) now.num[i] = look_def(i)->def;
    now.dark = false;

    assert(plan("make it darker and calmer"));
    assert(!strcmp(get("mode"), "dark") && get("anim.speed") && strcmp(get("anim.speed"), "1") && strcmp(get("anim.speed"), "1.000"));
    assert(get("shadow.opacity"));

    assert(plan("purple") && !strcmp(get("accent"), "Purple") && p.n == 1);
    assert(plan("Could you make the accent violet?") && !strcmp(get("accent"), "Purple"));
    assert(plan("teal please") && !strcmp(get("accent"), "Teal"));

    assert(plan("rounder corners") && !strcmp(get("radius.window"), "16"));
    now.num[LK_R_WINDOW] = 26;
    assert(plan("rounder corners") && !strcmp(get("radius.window"), "28"));            /* not past the limit */
    now.num[LK_R_WINDOW] = 28;
    assert(plan("much rounder") && !get("radius.window"));                             /* already as round as it goes */
    now.num[LK_R_WINDOW] = 12;
    assert(plan("sharper corners") && !strcmp(get("radius.window"), "8"));

    assert(plan("more see-through glass") && !strcmp(get("color.glass_opacity"), "0.69"));
    assert(plan("make panels solid") && !strcmp(get("color.glass_opacity"), "0.99"));
    assert(plan("bigger titles") && !strcmp(get("font.size.title"), "28"));
    assert(plan("snappier animations") && !strcmp(get("anim.speed"), "1.3"));

    now.dark = true;
    assert(plan("lighter") && !strcmp(get("mode"), "light"));
    assert(plan("switch to light mode") && !strcmp(get("mode"), "light"));

    assert(plan("use the aurora look") && p.preset == looks_find("Aurora") && p.n == 0);
    assert(plan("reset my look") && p.reset && p.n == 0);

    /* Not about the look: Pip does something else with it. */
    assert(!plan("what time is it"));
    assert(!plan("open the browser"));
    assert(!plan(""));
    assert(!plan("it is dusk outside"));
    assert(!plan("play green day on the radio"));          /* a colour inside other words */
    assert(!plan("what day is it"));
    assert(!plan("play green day"));                          /* short, but not every word is about the look */
    assert(!plan("red alert"));
    assert(plan("more purple please") && !strcmp(get("accent"), "Purple"));
    assert(plan("a bit rounder") && get("radius.window"));
    assert(!plan("good night pip"));
    assert(!plan("is it light outside right now"));
    assert(plan("set the colour to red") && !strcmp(get("accent"), "Red"));
    assert(plan("dark mode") && !strcmp(get("mode"), "dark"));                    /* a Look's name alone is not a wish */
    puts("test_pip_look: ok");
    return 0;
}
