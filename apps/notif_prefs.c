/* apps/notif_prefs.c -- see notif_prefs.h. */
#include "notif_prefs.h"

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool same(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && lc(*a) == lc(*b)) { a++; b++; }
    return !*a && !*b;
}
static u32 slen(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }

void np_init(notif_prefs_t *p) { kmemset(p, 0, sizeof *p); }

bool np_muted(const notif_prefs_t *p, const char *app) {
    if (!p || !app || !app[0]) return false;
    for (u32 i = 0; i < p->nmute; i++) if (same(p->mute[i], app)) return true;
    return false;
}

bool np_set_muted(notif_prefs_t *p, const char *app, bool on) {
    if (!p || !app || !app[0]) return false;
    u32 n = slen(app);
    if (n >= NP_NAME_MAX) return false;
    for (u32 i = 0; i < n; i++) if (app[i] == '\n' || app[i] == '\r') return false;
    for (u32 i = 0; i < p->nmute; i++) {
        if (!same(p->mute[i], app)) continue;
        if (on) return true;
        for (u32 k = i; k + 1 < p->nmute; k++) kmemcpy(p->mute[k], p->mute[k + 1], NP_NAME_MAX);
        p->nmute--;
        return true;
    }
    if (!on) return true;
    if (p->nmute >= NP_MUTE_MAX) return false;
    kmemcpy(p->mute[p->nmute], app, n);
    p->mute[p->nmute][n] = '\0';
    p->nmute++;
    return true;
}

static bool starts(const char *s, u32 len, const char *w) {
    u32 n = slen(w);
    if (len < n) return false;
    for (u32 i = 0; i < n; i++) if (s[i] != w[i]) return false;
    return true;
}

bool np_parse_line(notif_prefs_t *p, const char *line, u32 len) {
    if (!p || !line) return false;
    while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) len--;
    if (!starts(line, len, "notif ")) return false;
    line += 6; len -= 6;
    if (starts(line, len, "dnd ") && len == 5 && (line[4] == '0' || line[4] == '1')) { p->dnd = line[4] == '1'; return true; }
    if (starts(line, len, "mute ") && len > 5 && len - 5 < NP_NAME_MAX) {
        char name[NP_NAME_MAX];
        kmemcpy(name, line + 5, len - 5);
        name[len - 5] = '\0';
        return np_set_muted(p, name, true);
    }
    return false;
}

static void put(char *out, u32 cap, u32 *n, const char *s) {
    while (*s && *n + 1 < cap) out[(*n)++] = *s++;
    if (*n < cap) out[*n] = '\0';
}

u32 np_serialize(const notif_prefs_t *p, char *out, u32 cap) {
    if (!p || !out || !cap) return 0;
    u32 n = 0;
    out[0] = '\0';
    put(out, cap, &n, p->dnd ? "notif dnd 1\n" : "notif dnd 0\n");
    for (u32 i = 0; i < p->nmute; i++) {
        if (n + 11 + slen(p->mute[i]) + 1 >= cap) break;   /* never write half a line */
        put(out, cap, &n, "notif mute ");
        put(out, cap, &n, p->mute[i]);
        put(out, cap, &n, "\n");
    }
    return n;
}

np_route_t np_route(const notif_prefs_t *p, const char *app, bool focus_hold, bool other_flow) {
    np_route_t r = { false, false, false, false };
    if (p && (np_muted(p, app) || p->dnd)) { r.quiet = true; return r; }
    if (focus_hold || other_flow) { r.held = true; return r; }
    r.toast = true; r.sound = true;
    return r;
}

u32 np_group(const np_key_t *items, u32 n, u32 *order, u32 *gstart, u32 maxg, u32 *shown) {
    u32 o = 0, ng = 0;
    if (shown) *shown = 0;
    if (!items || !order || !gstart || !n) return 0;
    /* Pick the newest ungrouped item, then everything from its app, newest first. */
    u32 used_mask_words = (n + 31) / 32;
    u32 used[8] = { 0 };
    if (used_mask_words > 8) n = 8 * 32;
    while (ng < maxg) {
        i32 best = -1;
        for (u32 i = 0; i < n; i++)
            if (!(used[i / 32] & (1u << (i % 32))) && (best < 0 || items[i].seq > items[best].seq)) best = (i32)i;
        if (best < 0) break;
        gstart[ng++] = o;
        for (;;) {
            i32 pick = -1;
            for (u32 i = 0; i < n; i++)
                if (!(used[i / 32] & (1u << (i % 32))) && same(items[i].app, items[best].app) &&
                    (pick < 0 || items[i].seq > items[pick].seq)) pick = (i32)i;
            if (pick < 0) break;
            used[pick / 32] |= 1u << (pick % 32);
            order[o++] = (u32)pick;
        }
    }
    if (shown) *shown = o;
    return ng;
}
