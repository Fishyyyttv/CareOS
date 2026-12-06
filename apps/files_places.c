/* apps/files_places.c -- Files' sidebar data: folders the user pinned
 * (~/.places, one path a line, per user) and recently opened files (the
 * shell's ~/.recents, newest first). */
#include "apps_common.h"
#include "files_places.h"

#define PIN_MAX 8
static char s_pin[PIN_MAX][FS_PATH_MAX];
static u32 s_npin;
static u32 s_pin_uid = 0xFFFFFFFFu;
static char s_pin_user[32];

static void pins_load(void) {
    const char *who = user_current_name();
    if (s_pin_uid == user_current_uid() && who && !kstrcmp(s_pin_user, who)) return;
    s_pin_uid = user_current_uid();
    kstrncpy(s_pin_user, who ? who : "", sizeof s_pin_user - 1);
    s_npin = 0;
    fs_node_t *f = carehub_home_file(".places", false);
    if (!f || !f->data || !f->size) return;
    const char *s = f->data;
    for (u32 i = 0; i < f->size && s_npin < PIN_MAX;) {
        u32 j = i; while (j < f->size && s[j] != '\n') j++;
        u32 len = j - i;
        if (len > 1 && s[i] == '/' && len < FS_PATH_MAX) { kmemcpy(s_pin[s_npin], s + i, len); s_pin[s_npin][len] = '\0'; s_npin++; }
        i = j + 1;
    }
}

static void pins_save(void) {
    fs_node_t *f = carehub_home_file(".places", true);
    if (!f) return;
    char *buf = (char *)kmalloc(PIN_MAX * (FS_PATH_MAX + 1) + 1);
    if (!buf) return;
    u32 n = 0;
    for (u32 i = 0; i < s_npin; i++) { u32 l = (u32)kstrlen(s_pin[i]); kmemcpy(buf + n, s_pin[i], l); n += l; buf[n++] = '\n'; }
    vfs_write(f, buf, n);
    kfree(buf);
}

u32 fplaces_pins(char (*out)[FS_PATH_MAX], u32 max) {
    pins_load();
    u32 n = 0;
    for (u32 i = 0; i < s_npin && n < max; i++) kstrcpy(out[n++], s_pin[i]);
    return n;
}

bool fplaces_is_pinned(const char *path) {
    pins_load();
    for (u32 i = 0; i < s_npin; i++) if (!kstrcmp(s_pin[i], path)) return true;
    return false;
}

bool fplaces_pin(const char *path, bool on) {
    pins_load();
    for (u32 i = 0; i < s_npin; i++)
        if (!kstrcmp(s_pin[i], path)) {
            if (on) return true;
            for (u32 k = i + 1; k < s_npin; k++) kstrcpy(s_pin[k - 1], s_pin[k]);
            s_npin--;
            pins_save();
            return true;
        }
    if (!on) return false;
    if (s_npin >= PIN_MAX || kstrlen(path) >= FS_PATH_MAX) return false;
    kstrcpy(s_pin[s_npin++], path);
    pins_save();
    return true;
}

u32 fplaces_recent(char (*out)[FS_PATH_MAX], u32 max) {
    fs_node_t *f = carehub_home_file(".recents", false);
    if (!f || !f->data || !f->size) return 0;
    const char *s = f->data;
    u32 n = 0;
    for (u32 i = 0; i < f->size && n < max;) {
        u32 j = i; while (j < f->size && s[j] != '\n') j++;
        u32 p = i;
        while (p < j && s[p] != '/') p++;                 /* "F MINUTES /path" */
        u32 len = j - p;
        if (p < j && len < FS_PATH_MAX) {
            char path[FS_PATH_MAX]; kmemcpy(path, s + p, len); path[len] = '\0';
            fs_node_t *x = vfs_resolve_path(path);
            if (x && x->type == FS_FILE) kstrcpy(out[n++], path);
        }
        i = j + 1;
    }
    return n;
}
