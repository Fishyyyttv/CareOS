/* tests/host/test_careflow.c -- CareFlow rules, storage, matching, runner core. */
#include "pure.h"
#include "careflow.h"
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

typedef struct { char moves[8][160]; u32 nm; char notes[4][64]; u32 nn; char apps[4][32]; u32 na; } rec_t;
static bool mv(const char *f, const char *file, const char *dest, void *c) { rec_t *r = c; snprintf(r->moves[r->nm++], 160, "%s/%s -> %s", f, file, dest); return true; }
static bool cp(const char *f, const char *file, const char *dest, void *c) { rec_t *r = c; snprintf(r->moves[r->nm++], 160, "cp %s/%s -> %s", f, file, dest); return true; }
static void nt(const char *t, void *c) { rec_t *r = c; snprintf(r->notes[r->nn++], 64, "%s", t); }
static bool oa(const char *n, void *c) { rec_t *r = c; snprintf(r->apps[r->na++], 32, "%s", n); return true; }

int main(void) {
    /* classifier */
    CHECK(!strcmp(cf_type_folder("photo.PNG"), "Images"));
    CHECK(!strcmp(cf_type_folder("a.b.pdf"), "Documents"));
    CHECK(!strcmp(cf_type_folder("song.mp3"), "Audio"));
    CHECK(!strcmp(cf_type_folder("clip.mkv"), "Video"));
    CHECK(!strcmp(cf_type_folder("x.tar"), "Archives"));
    CHECK(!strcmp(cf_type_folder("main.c"), "Code"));
    CHECK(!strcmp(cf_type_folder("noext"), "Other"));
    CHECK(!strcmp(cf_type_folder(".hidden"), "Other"));
    CHECK(cf_ext_is("a.JPG", "png, jpg") && !cf_ext_is("a.gif", "png,jpg") && !cf_ext_is("a", "png"));

    /* the Downloads template */
    cf_rule_t r; cf_template_sort_downloads(&r, "/home/u/Downloads");
    cf_event_t e = { .trig = CFT_FILE_APPEARS, .folder = "/home/u/Downloads/", .file = "cat.jpg", .size = 5000 };
    CHECK(cf_match(&r, &e));
    cf_event_t other = e; other.folder = "/home/u/Documents";
    CHECK(!cf_match(&r, &other));
    rec_t rec; memset(&rec, 0, sizeof rec);
    cf_ops_t ops = { mv, cp, nt, oa, &rec };
    CHECK(cf_execute(&r, &e, &ops, "/home/u") == 2);
    CHECK(!strcmp(rec.moves[0], "/home/u/Downloads//cat.jpg -> /home/u/Downloads/Images"));
    CHECK(rec.nn == 1);
    e.file = "report.pdf"; rec.nm = 0;
    cf_execute(&r, &e, &ops, "/home/u");
    CHECK(strstr(rec.moves[0], "Documents"));

    /* conditions */
    cf_rule_t big; cf_template_big_files(&big, "/d");
    cf_event_t be = { .trig = CFT_FILE_APPEARS, .folder = "/d", .file = "x.iso", .size = 20u * 1024 * 1024 };
    CHECK(cf_match(&big, &be));
    be.size = 100; CHECK(!cf_match(&big, &be));
    cf_rule_t cn; cf_rule_clear(&cn); cn.trig = CFT_FILE_APPEARS; strcpy(cn.targ, "/d");
    cn.conds[0].kind = CFC_EXT_IS; strcpy(cn.conds[0].arg, "png,gif");
    cn.conds[1].kind = CFC_NAME_CONTAINS; strcpy(cn.conds[1].arg, "shot");
    cf_event_t ce = { .trig = CFT_FILE_APPEARS, .folder = "/d", .file = "my-Shot.png", .size = 1 };
    CHECK(cf_match(&cn, &ce));
    ce.file = "my-pic.png"; CHECK(!cf_match(&cn, &ce));

    /* move-then-copy: file is gone after move, so copy must not run */
    cf_rule_t mc; cf_rule_clear(&mc); mc.trig = CFT_FILE_APPEARS; strcpy(mc.targ, "/d");
    mc.acts[0].kind = CFA_MOVE_TO; strcpy(mc.acts[0].arg, "Sorted");
    mc.acts[1].kind = CFA_COPY_TO; strcpy(mc.acts[1].arg, "/backup");
    rec.nm = 0;
    CHECK(cf_execute(&mc, &ce, &ops, "/home/u") == 1 && rec.nm == 1 && strstr(rec.moves[0], "/home/u/Sorted"));

    /* time trigger fires once per day, and not for a time already past at load */
    cf_rule_t tr; cf_template_morning_notes(&tr);
    cf_event_t te = { .trig = CFT_TIME_DAILY, .hour = 8, .minute = 59, .day = 20261108 };
    CHECK(!cf_match(&tr, &te));
    te.hour = 9; te.minute = 0; CHECK(cf_match(&tr, &te));
    te.minute = 1; CHECK(!cf_match(&tr, &te));               /* same day: no repeat */
    te.day = 20261109; CHECK(cf_match(&tr, &te));            /* next day */
    cf_set_t s; s.n = 0; cf_template_morning_notes(&tr); cf_set_add(&s, &tr);
    cf_time_prime(&s, 10, 0, 20261108);
    te.day = 20261108; te.hour = 10; te.minute = 0;
    CHECK(!cf_match(&s.rules[0], &te));

    /* app trigger */
    cf_rule_t ar; cf_rule_clear(&ar); ar.trig = CFT_APP_LAUNCHED; strcpy(ar.targ, "browser");
    ar.acts[0].kind = CFA_NOTIFY; strcpy(ar.acts[0].arg, "hi");
    cf_event_t ae = { .trig = CFT_APP_LAUNCHED, .app = "Browser" };
    CHECK(cf_match(&ar, &ae));
    ar.enabled = false; CHECK(!cf_match(&ar, &ae));

    /* storage round trip, including damaged / hostile lines */
    cf_set_t a; a.n = 0;
    cf_template_sort_downloads(&r, "/home/u/Downloads"); cf_set_add(&a, &r);
    cf_set_add(&a, &big); cf_set_add(&a, &tr); cf_set_add(&a, &cn);
    strcpy(a.rules[0].name, "evil|name\nx");
    static char buf[8192];
    u32 n = cf_save(&a, buf, sizeof buf);
    cf_set_t b; cf_load(&b, buf, n);
    CHECK(b.n == 4);
    CHECK(b.rules[0].trig == CFT_FILE_APPEARS && !strcmp(b.rules[0].targ, "/home/u/Downloads"));
    CHECK(!strcmp(b.rules[0].name, "evilnamex"));
    CHECK(b.rules[0].acts[0].kind == CFA_SORT_BY_TYPE && b.rules[0].acts[1].kind == CFA_NOTIFY);
    CHECK(b.rules[1].conds[0].kind == CFC_SIZE_OVER_KB && b.rules[1].conds[0].num == 10240);
    CHECK(b.rules[2].hour == 9 && b.rules[2].minute == 0);
    CHECK(!strcmp(b.rules[3].conds[1].arg, "shot"));
    const char *junk = "garbage\n1|9|x|1|1|n|0||0|0||0|0||0||0||0|\n1|1|/x|0|0|ok|0||0|0||0|0||0||0||0|\n";
    cf_load(&b, junk, (u32)strlen(junk));
    CHECK(b.n == 1 && !strcmp(b.rules[0].name, "ok"));
    cf_load(&b, "", 0); CHECK(b.n == 0);

    /* describe + limits */
    char d[300]; cf_describe(&big, d, sizeof d);
    CHECK(strstr(d, "appears") && strstr(d, "10240"));
    cf_set_t full; full.n = 0;
    for (int i = 0; i < CF_MAX_RULES; i++) CHECK(cf_set_add(&full, &r) == i);
    CHECK(cf_set_add(&full, &r) == -1);
    cf_set_remove(&full, 0); CHECK(full.n == CF_MAX_RULES - 1);

    /* new-file detection */
    cf_known_t k; cf_known_reset(&k);
    CHECK(cf_known_new(&k, "a.txt") && !cf_known_new(&k, "a.txt") && cf_known_new(&k, "b.txt"));
    for (int i = 0; i < 300; i++) { char nm[16]; snprintf(nm, sizeof nm, "f%d", i); cf_known_new(&k, nm); }
    CHECK(k.n == CF_KNOWN_MAX);

    printf("careflow: ok\n");
    return 0;
}
