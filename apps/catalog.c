/* apps/catalog.c -- CareHub catalog model (pure). See catalog.h. */
#include "catalog.h"

static const char *const LABELS[CK_COUNT] = { "Apps", "Pip extensions", "Widgets", "Themes", "Dev tools" };
static const char *const IDS[CK_COUNT]    = { "app", "pip", "widget", "theme", "devtool" };

const char *catalog_kind_label(u32 k) { return k < CK_COUNT ? LABELS[k] : LABELS[0]; }
const char *catalog_kind_id(u32 k)    { return k < CK_COUNT ? IDS[k] : IDS[0]; }

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool has_ci(const char *hay, const char *needle, u32 nlen) {
    if (!hay) return false;
    if (!nlen) return true;
    for (; *hay; hay++) {
        u32 i = 0;
        while (i < nlen && hay[i] && lc(hay[i]) == lc(needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}
static bool has_s(const char *hay, const char *needle) {
    u32 n = 0; while (needle[n]) n++;
    return has_ci(hay, needle, n);
}
static bool eq_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (lc(*a) != lc(*b)) return false;
    return *a == *b;
}

u32 catalog_kind_of(const char *kind_str, const char *category) {
    if (kind_str && kind_str[0]) {
        for (u32 k = 0; k < CK_COUNT; k++) if (eq_ci(kind_str, IDS[k])) return k;
        if (eq_ci(kind_str, "extension") || eq_ci(kind_str, "pip-extension")) return CK_PIP;
        if (eq_ci(kind_str, "tool") || eq_ci(kind_str, "dev")) return CK_DEVTOOL;
    }
    if (category && category[0]) {
        if (has_s(category, "theme")) return CK_THEME;
        if (has_s(category, "widget")) return CK_WIDGET;
        if (has_s(category, "pip") || has_s(category, "extension")) return CK_PIP;
        if (has_s(category, "dev") || has_s(category, "tool")) return CK_DEVTOOL;
    }
    return CK_APP;
}

/* -- providers ------------------------------------------------------------------ */
static const catalog_provider_t *providers[CATALOG_MAX_PROVIDERS];
static u32 nproviders;

bool catalog_register_provider(const catalog_provider_t *p) {
    if (!p || !p->list) return false;
    for (u32 i = 0; i < nproviders; i++) if (providers[i] == p) return true;
    if (nproviders >= CATALOG_MAX_PROVIDERS) return false;
    providers[nproviders++] = p;
    return true;
}
u32 catalog_provider_count(void) { return nproviders; }
const catalog_provider_t *catalog_provider_get(u32 i) { return i < nproviders ? providers[i] : 0; }
void catalog_providers_reset(void) { nproviders = 0; for (u32 i = 0; i < CATALOG_MAX_PROVIDERS; i++) providers[i] = 0; }

/* version compare, same rules as store_model's care_version_cmp (kept local so this stays standalone) */
static int vcmp(const char *a, const char *b) {
    for (int part = 0; part < 6; part++) {
        u32 x = 0, y = 0;
        while (*a >= '0' && *a <= '9') { x = x * 10u + (u32)(*a - '0'); a++; }
        while (*b >= '0' && *b <= '9') { y = y * 10u + (u32)(*b - '0'); b++; }
        if (x != y) return x < y ? -1 : 1;
        while (*a && *a != '.') a++;
        while (*b && *b != '.') b++;
        if (!*a && !*b) return 0;
        if (*a) a++;
        if (*b) b++;
    }
    return 0;
}

u32 catalog_collect(catalog_entry_t *out, u32 max) {
    u32 n = 0;
    for (u32 pi = 0; pi < nproviders; pi++) {
        static catalog_entry_t tmp[64];
        u32 got = providers[pi]->list(tmp, 64);
        if (got > 64) got = 64;
        for (u32 i = 0; i < got; i++) {
            tmp[i].provider = (u8)pi;
            bool dup = false;
            for (u32 k = 0; k < n; k++) {
                if (!eq_ci(out[k].name, tmp[i].name)) continue;
                dup = true;
                if (vcmp(tmp[i].version, out[k].version) > 0) out[k] = tmp[i];
                break;
            }
            if (!dup && n < max) out[n++] = tmp[i];
        }
    }
    return n;
}

int catalog_fetch(const catalog_entry_t *e, char *path, u32 cap) {
    if (!e || e->provider >= nproviders || !providers[e->provider]->fetch) return -1;
    return providers[e->provider]->fetch(e, path, cap);
}

bool catalog_matches(const char *name, const char *desc, const char *category, const char *tags,
                     u32 kind, int kind_filter, const char *query) {
    if (kind_filter >= 0 && (u32)kind_filter != kind) return false;
    const char *q = query ? query : "";
    while (*q) {
        while (*q == ' ') q++;
        const char *w = q;
        while (*q && *q != ' ') q++;
        u32 wl = (u32)(q - w);
        if (!wl) continue;
        if (!has_ci(name, w, wl) && !has_ci(desc, w, wl) && !has_ci(category, w, wl) &&
            !has_ci(tags, w, wl) && !has_ci(catalog_kind_label(kind), w, wl)) return false;
    }
    return true;
}
