/* tests/host/test_catalog.c -- CareHub catalog model + provider interface. */
#include "pure.h"
#include "catalog.h"
#include "store_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static u32 list_a(catalog_entry_t *out, u32 max) {
    (void)max;
    memset(out, 0, 3 * sizeof *out);
    strcpy(out[0].name, "snake");   strcpy(out[0].version, "1.0.0"); strcpy(out[0].category, "Games");
    strcpy(out[0].description, "Eat apples");
    strcpy(out[1].name, "sunset");  strcpy(out[1].version, "1.0.0"); strcpy(out[1].category, "Themes");
    out[1].kind = CK_THEME; strcpy(out[1].tags, "theme,dark,warm");
    strcpy(out[2].name, "clockwidget"); strcpy(out[2].version, "2.0"); out[2].kind = CK_WIDGET;
    return 3;
}
static u32 list_b(catalog_entry_t *out, u32 max) {            /* a "remote" provider */
    (void)max;
    memset(out, 0, sizeof *out);
    strcpy(out->name, "snake"); strcpy(out->version, "1.2.0"); strcpy(out->ref, "https://repo/snake");
    return 1;
}
static int fetch_b(const catalog_entry_t *e, char *p, u32 cap) { snprintf(p, cap, "/tmp/%s.care", e->name); return 0; }

static const catalog_provider_t PA = { "local", list_a, NULL };
static const catalog_provider_t PB = { "repo", list_b, fetch_b };

int main(void) {
    assert(catalog_kind_of("theme", "") == CK_THEME);
    assert(catalog_kind_of("", "Themes") == CK_THEME);
    assert(catalog_kind_of(NULL, "Widgets") == CK_WIDGET);
    assert(catalog_kind_of("pip-extension", "") == CK_PIP);
    assert(catalog_kind_of("", "Developer") == CK_DEVTOOL);
    assert(catalog_kind_of("", "Games") == CK_APP);
    assert(catalog_kind_of("DEVTOOL", "Games") == CK_DEVTOOL);       /* explicit wins, any case */
    assert(!strcmp(catalog_kind_id(CK_PIP), "pip") && !strcmp(catalog_kind_label(CK_THEME), "Themes"));

    care_manifest_t m;
    const char *mt = "CARE 1.0\nname=sunset\nkind=theme\ntags=theme,dark\ncategory=Themes\n---FILES---\n";
    assert(care_manifest_parse(mt, (u32)strlen(mt), &m) && !strcmp(m.kind, "theme") && !strcmp(m.tags, "theme,dark"));

    catalog_providers_reset();
    assert(catalog_register_provider(&PA) && catalog_register_provider(&PA));
    assert(catalog_provider_count() == 1);
    assert(!catalog_register_provider(NULL));
    catalog_entry_t e[16];
    assert(catalog_collect(e, 16) == 3);
    assert(catalog_fetch(&e[0], (char[64]){0}, 64) < 0);              /* local has no fetch */

    assert(catalog_register_provider(&PB));
    u32 n = catalog_collect(e, 16);
    assert(n == 3);                                                    /* snake collapsed to the newer one */
    u32 si = 99;
    for (u32 i = 0; i < n; i++) if (!strcmp(e[i].name, "snake")) si = i;
    assert(si < n && !strcmp(e[si].version, "1.2.0") && e[si].provider == 1);
    char path[64];
    assert(catalog_fetch(&e[si], path, sizeof path) == 0 && !strcmp(path, "/tmp/snake.care"));

    /* kind filter + search over name/description/category/tags/kind label */
    assert(catalog_matches("sunset", "", "Themes", "theme,dark,warm", CK_THEME, CK_ANY, ""));
    assert(catalog_matches("sunset", "", "Themes", "theme,dark,warm", CK_THEME, CK_THEME, "warm"));
    assert(!catalog_matches("sunset", "", "Themes", "theme,dark,warm", CK_THEME, CK_APP, ""));
    assert(catalog_matches("snake", "Eat apples", "Games", "", CK_APP, CK_ANY, "EAT snake"));
    assert(!catalog_matches("snake", "Eat apples", "Games", "", CK_APP, CK_ANY, "eat pear"));
    assert(catalog_matches("clockwidget", "", "", "", CK_WIDGET, CK_ANY, "widgets"));
    puts("catalog ok");
    return 0;
}
