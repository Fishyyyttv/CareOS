/* gui/shellprefs.c -- see shellprefs.h. The file is plain text:
 *
 *   careos-shell 1
 *   key lock l
 *   canvas 1 1            (spatial desktop on, wheel zooms it)
 *   pin 0 3 7 2 9
 *   night 1 40 1          (Night light: on, strength 10..90, sunset to sunrise)
 *   notif dnd 0           (Do Not Disturb; apps/notif_prefs.c)
 *   notif mute Clock      (an app whose notifications stay quiet)
 *
 * A line that does not parse is skipped, so a damaged file costs one setting,
 * not all of them. App ids are the app_id_t numbers, as in ~/.session. */
#include "theme.h"
#include "kernel.h"
#include "gui.h"
#include "flows.h"
#include "shellprefs.h"
#include "nightlight.h"
#include "canvas.h"
#include "../apps/notif_prefs.h"

notif_prefs_t *notify_prefs(void);                            /* gui/notify.c */

void nightlight_load(bool on, u32 strength, bool scheduled);   /* gui/nightlight.c */

#define SP_MAGIC "careos-shell 1"
#define SP_FILE_MAX 2048

static const char KEY_DEF[KM_COUNT] = { 'l', 't', 'w', 'v', 'o' };
static const char *const KEY_ID[KM_COUNT] = { "lock", "tile", "close", "clipboard", "overview" };
static const char *const KEY_NAME[KM_COUNT] = { "Lock", "Tile every window", "Close window", "Clipboard history", "See every window" };

static char     s_key[KM_COUNT] = { 'l', 't', 'w', 'v', 'o' };
static bool     s_spatial, s_wheel = true, s_wall = true;
static app_id_t s_pin[FLOW_MAX][SP_PIN_MAX];
static u8       s_npin[FLOW_MAX];
static bool     s_ready;
static char     s_look[24];                    /* the Look last chosen; "" none, or changed since */

static void pin_defaults(u32 flow) {
    static const app_id_t DEF[4][4] = {
        { APP_TERMINAL, APP_EDITOR, APP_FILES, APP_BROWSER },      /* Development */
        { APP_NOTES, APP_BROWSER, APP_FILES, APP_CALC },           /* Study   */
        { APP_PAINT, APP_PHOTOS, APP_NOTES, APP_FILES },           /* Create  */
        { APP_FILES, APP_BROWSER, APP_NOTES, APP_SETTINGS },       /* any Flow the user adds */
    };
    if (flow >= FLOW_MAX) return;
    for (u32 i = 0; i < 4; i++) s_pin[flow][i] = DEF[flow < 3 ? flow : 3][i];
    s_npin[flow] = 4;
}

static bool s_own_browser;
static void defaults(void) {
    for (u32 i = 0; i < KM_COUNT; i++) s_key[i] = KEY_DEF[i];
    for (u32 f = 0; f < FLOW_MAX; f++) pin_defaults(f);
    s_spatial = true; s_wheel = s_wall = true;   /* Spatial is the desktop for new users (Phase 9) */
    s_look[0] = 0; s_own_browser = false;
    s_ready = true;
}

static void save(void) {
    fs_node_t *f = carehub_home_file(".shell", true);
    if (!f) return;
    static char buf[SP_FILE_MAX];
    ksprintf(buf, "%s\n", SP_MAGIC);
    u32 n = (u32)kstrlen(buf);
    for (u32 i = 0; i < KM_COUNT; i++) { ksprintf(buf + n, "key %s %c\n", KEY_ID[i], s_key[i]); n += (u32)kstrlen(buf + n); }
    for (u32 fl = 0; fl < FLOW_MAX && n + 48 < SP_FILE_MAX; fl++) {
        ksprintf(buf + n, "pin %u", fl); n += (u32)kstrlen(buf + n);
        for (u32 i = 0; i < s_npin[fl]; i++) { ksprintf(buf + n, " %u", (u32)s_pin[fl][i]); n += (u32)kstrlen(buf + n); }
        buf[n++] = '\n'; buf[n] = 0;
    }
    if (n + 32 < SP_FILE_MAX) {
        ksprintf(buf + n, "night %u %u %u\n", nightlight_enabled() ? 1u : 0u, nightlight_strength(), nightlight_scheduled() ? 1u : 0u);
        n += (u32)kstrlen(buf + n);
    }
    if (n + 16 < SP_FILE_MAX) { ksprintf(buf + n, "canvas %u %u %u\n", s_spatial ? 1u : 0u, s_wheel ? 1u : 0u, s_wall ? 1u : 0u); n += (u32)kstrlen(buf + n); }
    if (s_look[0] && n + 32 < SP_FILE_MAX) { ksprintf(buf + n, "look %s\n", s_look); n += (u32)kstrlen(buf + n); }
    if (s_own_browser && n + 24 < SP_FILE_MAX) { ksprintf(buf + n, "browser careos\n"); n += (u32)kstrlen(buf + n); }
    n += np_serialize(notify_prefs(), buf + n, SP_FILE_MAX - n);
    vfs_write_atomic(f, buf, n);
}

static bool word_is(const char *p, const char *end, const char *w) {
    u32 l = (u32)kstrlen(w);
    return (u32)(end - p) >= l && !kstrncmp(p, w, l) && (p + l == end || p[l] == ' ');
}

static void parse_line(const char *p, const char *end) {
    if (word_is(p, end, "notif")) {
        np_parse_line(notify_prefs(), p, (u32)(end - p));
    } else if (word_is(p, end, "key")) {
        p += 4;
        for (u32 i = 0; i < KM_COUNT; i++) {
            u32 l = (u32)kstrlen(KEY_ID[i]);
            if ((u32)(end - p) == l + 2 && !kstrncmp(p, KEY_ID[i], l) && p[l] == ' ' && p[l + 1] >= 'a' && p[l + 1] <= 'z')
                s_key[i] = p[l + 1];
        }
    } else if (word_is(p, end, "canvas")) {
        if (end - p == 10 || end - p == 12) { s_spatial = p[7] == '1'; s_wheel = p[9] != '0'; s_wall = end - p == 10 || p[11] != '0'; }
    } else if (word_is(p, end, "look")) {
        u32 l = (u32)(end - p) - 5;
        if (end - p > 5 && l < sizeof s_look) { kmemcpy(s_look, p + 5, l); s_look[l] = 0; }
    } else if (word_is(p, end, "browser")) {
        s_own_browser = end - p == 14 && !kstrncmp(p + 8, "careos", 6);
    } else if (word_is(p, end, "night")) {
        p += 6;
        u32 v[3], nv = 0;
        while (p < end && nv < 3) {
            if (*p < '0' || *p > '9') return;
            u32 x = 0;
            while (p < end && *p >= '0' && *p <= '9') { x = x * 10 + (u32)(*p - '0'); if (x > 1000) return; p++; }
            v[nv++] = x;
            if (p < end && *p == ' ') p++;
        }
        if (nv == 3) nightlight_load(v[0] != 0, v[1], v[2] != 0);
    } else if (word_is(p, end, "pin")) {
        p += 4;
        u32 v[1 + SP_PIN_MAX], nv = 0;
        while (p < end && nv < 1 + SP_PIN_MAX) {
            if (*p < '0' || *p > '9') return;
            u32 x = 0;
            while (p < end && *p >= '0' && *p <= '9') { x = x * 10 + (u32)(*p - '0'); if (x > 1000) return; p++; }
            v[nv++] = x;
            if (p < end && *p == ' ') p++;
        }
        if (!nv || v[0] >= FLOW_MAX) return;
        s_npin[v[0]] = 0;
        for (u32 i = 1; i < nv; i++)
            if (v[i] > (u32)APP_NONE && v[i] <= (u32)APP_CALENDAR && !pins_has(v[0], (app_id_t)v[i]))
                s_pin[v[0]][s_npin[v[0]]++] = (app_id_t)v[i];
    }
}

void shellprefs_night_changed(void) { save(); }
void shellprefs_notif_changed(void) { if (s_ready) save(); }

static void load_file(void) {
    defaults();
    nightlight_load(false, 40, true);
    np_init(notify_prefs());
    fs_node_t *f = carehub_home_file(".shell", false);
    if (!f || !f->size || f->size >= SP_FILE_MAX) return;
    static char buf[SP_FILE_MAX];
    kmemcpy(buf, vfs_file_str(f), f->size);
    buf[f->size] = 0;
    u32 ml = (u32)kstrlen(SP_MAGIC);
    if (kstrncmp(buf, SP_MAGIC, ml) != 0 || buf[ml] != '\n') return;
    const char *p = buf + ml + 1;
    while (*p) {
        const char *e = p;
        while (*e && *e != '\n') e++;
        parse_line(p, e);
        p = *e ? e + 1 : e;
    }
    /* The overview's letter is newer than some files: it gives way to a letter already taken. */
    for (u32 t = 0, i = 0; i < KM_OVERVIEW && t < 4; i++)
        if (s_key[i] == s_key[KM_OVERVIEW]) { s_key[KM_OVERVIEW] = "mzyu"[t++]; i = (u32)-1; }
    /* Two actions on one letter cannot both fire: fall back to the defaults. */
    for (u32 i = 0; i < KM_COUNT; i++)
        for (u32 k = i + 1; k < KM_COUNT; k++)
            if (s_key[i] == s_key[k]) { for (u32 d = 0; d < KM_COUNT; d++) s_key[d] = KEY_DEF[d]; return; }
}

void shellprefs_load(void) {
    load_file();
    canvas_enable(s_spatial);
    theme_refresh();                           /* the canvas may have been on for the user before */
}

bool shellprefs_spatial(void) { return s_spatial; }
bool shellprefs_wheel_zooms(void) { return s_wheel; }
void shellprefs_set_spatial(bool on) { s_spatial = on; canvas_enable(on); save(); }
void shellprefs_set_wheel_zooms(bool on) { s_wheel = on; save(); }
const char *shellprefs_look(void) { return s_look; }
void shellprefs_set_look(const char *name) {
    u32 i = 0;
    for (; name && name[i] && i + 1 < sizeof s_look; i++) s_look[i] = name[i];
    s_look[i] = 0;
    save();
}
bool shellprefs_wall_colors(void) { return s_wall; }
void shellprefs_set_wall_colors(bool on) { s_wall = on; theme_refresh(); save(); }

bool shellprefs_own_browser(void) { return s_own_browser; }
void shellprefs_set_own_browser(bool own) { s_own_browser = own; save(); }

/* ---- shortcuts ---------------------------------------------------------------- */
char keymap_get(u32 act) { if (!s_ready) defaults(); return act < KM_COUNT ? s_key[act] : 0; }
const char *keymap_name(u32 act) { return act < KM_COUNT ? KEY_NAME[act] : ""; }

bool keymap_set(u32 act, char c) {
    if (!s_ready) defaults();
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    if (act >= KM_COUNT || c < 'a' || c > 'z') return false;
    for (u32 i = 0; i < KM_COUNT; i++) if (i != act && s_key[i] == c) s_key[i] = s_key[act];   /* swap */
    s_key[act] = c;
    save();
    return true;
}

void keymap_reset(void) {
    if (!s_ready) defaults();
    for (u32 i = 0; i < KM_COUNT; i++) s_key[i] = KEY_DEF[i];
    save();
}

bool keymap_is_default(void) {
    if (!s_ready) defaults();
    for (u32 i = 0; i < KM_COUNT; i++) if (s_key[i] != KEY_DEF[i]) return false;
    return true;
}

void keymap_label(u32 act, char *out) {
    char c = keymap_get(act);
    ksprintf(out, canvas_on() && wm_pref_care_key() ? "Ctrl Space %c" : "Super %c", c ? (char)(c - 32) : '?');
}

/* ---- pins --------------------------------------------------------------------- */
u32 pins_get(u32 flow, app_id_t *out, u32 max) {
    if (!s_ready) defaults();
    if (flow >= FLOW_MAX) return 0;
    u32 n = 0;
    for (u32 i = 0; i < s_npin[flow] && n < max; i++) out[n++] = s_pin[flow][i];
    return n;
}

bool pins_has(u32 flow, app_id_t app) {
    if (flow >= FLOW_MAX) return false;
    for (u32 i = 0; i < s_npin[flow]; i++) if (s_pin[flow][i] == app) return true;
    return false;
}

int pins_toggle(u32 flow, app_id_t app) {
    if (!s_ready) defaults();
    if (flow >= FLOW_MAX || app <= APP_NONE) return -1;
    for (u32 i = 0; i < s_npin[flow]; i++) {
        if (s_pin[flow][i] != app) continue;
        for (u32 k = i + 1; k < s_npin[flow]; k++) s_pin[flow][k - 1] = s_pin[flow][k];
        s_npin[flow]--;
        save();
        return 0;
    }
    if (s_npin[flow] >= SP_PIN_MAX) return -1;
    s_pin[flow][s_npin[flow]++] = app;
    save();
    return 1;
}

void pins_flow_added(u32 flow) {
    if (!s_ready) defaults();
    pin_defaults(flow);
    save();
}

void pins_flow_removed(u32 flow) {
    if (!s_ready) defaults();
    if (flow >= FLOW_MAX) return;
    for (u32 f = flow + 1; f < FLOW_MAX; f++) {
        for (u32 i = 0; i < SP_PIN_MAX; i++) s_pin[f - 1][i] = s_pin[f][i];
        s_npin[f - 1] = s_npin[f];
    }
    pin_defaults(FLOW_MAX - 1);
    save();
}
