/* kernel/carehub_cfg.c -- small per-user preferences kept in ~/.carehub:
 *   kbd=<0..3>   keyboard layout (kernel/kbd_layout.h)
 *   setup=<n>    bit 0: the first-run Activity Timeline question was answered
 * Plain text, one key=value per line, so a damaged file just falls back to defaults. */
#include "kernel.h"
#include "kbd_layout.h"

static u32 g_setup_flags;

fs_node_t *carehub_home_file(const char *name, bool create) {
    const char *u = user_current_name();
    if (!u || !u[0]) return 0;
    char home[64]; ksprintf(home, "/home/%s", u);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) return 0;
    fs_node_t *f = vfs_find(h, name);
    return f ? f : (create ? vfs_mkfile(h, name) : 0);
}

void carehub_cfg_save(void) {
    fs_node_t *f = carehub_home_file(".carehub", true);
    if (!f) return;
    char b[48];
    ksprintf(b, "kbd=%u\nsetup=%u\n", (unsigned)keyboard_get_layout(), (unsigned)g_setup_flags);
    vfs_write_atomic(f, b, (u32)kstrlen(b));
}

void carehub_cfg_load(void) {
    g_setup_flags = 0;
    fs_node_t *f = carehub_home_file(".carehub", false);
    u32 lay = 0;
    if (f && f->size && f->size < 256) {
        const char *s = vfs_file_str(f);
        for (; *s; ) {
            if (!kstrncmp(s, "kbd=", 4)) { int v = katoi(s + 4); if (v >= 0 && v < KBL_COUNT) lay = (u32)v; }
            else if (!kstrncmp(s, "setup=", 6)) { int v = katoi(s + 6); if (v >= 0) g_setup_flags = (u32)v; }
            while (*s && *s != '\n') s++;
            if (*s) s++;
        }
    }
    keyboard_set_layout(lay);
}

u32  carehub_setup_flags(void) { return g_setup_flags; }
void carehub_setup_set(u32 flags) { g_setup_flags = flags; carehub_cfg_save(); }
