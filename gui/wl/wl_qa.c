/* CareOS gui/wl/wl_qa.c -- QA builds only (make QA_WL=1): drives Linux windows
 * on the real desktop from a script, with the mouse and the keyboard as the
 * drivers deliver them. qa/linux/wl.sh boots it and hands over the script (QEMU's
 * -fw_cfg name=opt/careos/wlqa,file=...); one command per line:
 *   start PROG ARGS | term PROG ARGS | wait MS | windows N | size W H | title TEXT | focus app|none
 *   at X Y (screen) | move X Y | down [B] | up [B] | click X Y [B] | wheel N      (X Y in the front window's content; B 1 right 2 middle)
 *   key HEX.. | keydown HEX | keyup HEX | type TEXT        (set 1 codes, 1xx: E0 keys)
 *   pix X Y RRGGBB | popups N | cursor KIND | do max|min|close|full|snap|restore|logout | drag X Y DX DY
 *   picker 0|1 (is CareOS's file window open) | pick NAME|#N|ok|cancel (the pointer goes there) | tap (a click where it is)
 *   snap (a screenshot into Pictures) | files DIR (Files at a folder of the person's) | filesat N (the pointer on its nth file)
 *   carry X Y (what the pointer is on is dragged to there) | there PATH [MIN] (a file of the person's, at least so large)
 *   settings N (the page of it) | setup MS (the disk gets ready within MS) | make DIR N (so many files) | holds DIR N | reads PATH TEXT | save PATH TEXT
 *   fps MIN | scrollfps MIN | clip TEXT | clipis TEXT | shot NAME | heap | heapis KB */
#include "audio_mixer.h"
#include "care_wallpaper.h"
#include "wl_careos.h"
#include "wl_apps.h"
#ifndef CAREOS_QA_WL
void wl_win_qa(void) {}
#else
#include "wl_core.h"
#include "clipboard.h"
#include "pickfile.h"
#include "shellext.h"
#include "session/session.h"
#include "canvas.h"
#include "usb.h"
#include "webopen.h"
#include "blk.h"
#include "fassoc.h"
#include "shellprefs.h"
extern char webopen_qa_prog[64];
#include "../../kernel/linux/lx.h"
#include "../../kernel/linux/lx_kio.h"

static char s_text[16384]; static const char *s_end;
static void cfg_get(u16 key, void *to, u32 n) { __asm__ volatile ("outw %0, %1" :: "a"(key), "Nd"((u16)0x510)); for (u8 *b = (u8 *)to; n--; b++) __asm__ volatile ("inb %1, %0" : "=a"(*b) : "Nd"((u16)0x511)); }
static u32 cfg_more32(void) { u32 v = 0; for (int i = 0; i < 4; i++) { u8 b; __asm__ volatile ("inb %1, %0" : "=a"(b) : "Nd"((u16)0x511)); v = v << 8 | b; } return v; }
static void script_load(void) {
    char sig[4]; cfg_get(0, sig, 4); s_end = s_text;
    if (kstrncmp(sig, "QEMU", 4)) { i64 l = lxk_file("/qa.txt", s_text, sizeof s_text); if (l > 0) s_end = s_text + l; return; }   /* qa/linux/vbox.py puts it on the Linux disk */
    u32 n; cfg_get(0x19, &n, 0); n = cfg_more32();
    for (u32 i = 0; i < n; i++) {
        u32 size = cfg_more32(), key = cfg_more32() >> 16; char name[57] = { 0 };
        for (int k = 0; k < 56; k++) __asm__ volatile ("inb %1, %0" : "=a"(name[k]) : "Nd"((u16)0x511));
        if (kstrcmp(name, "opt/careos/wlqa")) continue;
        if (size > sizeof s_text) size = sizeof s_text;
        cfg_get((u16)key, s_text, size); s_end = s_text + size;
        return;
    }
}

static u32 s_ses;                                          /* the last program started */
static const char *s_at; static u32 s_wait, s_since, s_failed, s_heap, s_pics; static u8 s_btn; static i32 s_x, s_y;
static char s_line[256]; static u32 s_last, s_gap;

static void say(const char *what, const char *more) {
    serial_write("[wl-qa] "); serial_write(what); serial_write(s_line);
    if (more) { serial_write(" -- "); serial_write(more); }
    serial_write("\n");
}
static window_t *front(void) {
    window_t *f = wm_focused();
    if (f && f->app == APP_LINUX) return f;
    for (int i = 0; i < MAX_WINDOWS; i++) { window_t *w = wm_get_window(i); if (w->active && w->app == APP_LINUX && w->wl) return w; }
    return 0;
}
static u32 count(void) { u32 n = 0; for (int i = 0; i < MAX_WINDOWS; i++) { window_t *w = wm_get_window(i); n += w->active && w->app == APP_LINUX && w->anim_kind != WM_ANIM_CLOSE; } return n; }
static i32 num(const char **p) {
    while (**p == ' ') (*p)++;
    bool neg = **p == '-'; if (neg) (*p)++;
    i32 v = 0; while (**p >= '0' && **p <= '9') v = v * 10 + *(*p)++ - '0';
    return neg ? -v : v;
}
static u32 hex(const char **p) {
    while (**p == ' ') (*p)++;
    u32 v = 0;
    for (;; (*p)++) { char c = **p; if (c >= '0' && c <= '9') v = v * 16 + (u32)(c - '0'); else if (c >= 'A' && c <= 'F') v = v * 16 + (u32)(c - 'A' + 10); else if (c >= 'a' && c <= 'f') v = v * 16 + (u32)(c - 'a' + 10); else return v; }
}
static void mouse_to(i32 x, i32 y, i32 wheel) {
    s_x = x; s_y = y;
    mouse_inject_abs(((u32)x * 32768u + SCREEN_W - 1) / SCREEN_W, ((u32)y * 32768u + SCREEN_H - 1) / SCREEN_H, s_btn, wheel);
}
static void scan(u32 k, bool down) { if (k & 0x100) keyboard_feed_scancode(0xE0); keyboard_feed_scancode((u8)((k & 0x7F) | (down ? 0 : 0x80))); }
static void typed(char ch) {
    static const char *const R[] = { "1234567890-=", "qwertyuiop[]", "asdfghjkl;'", "zxcvbnm,./" }; static const u8 at[] = { 2, 16, 30, 44 };
    bool up = ch >= 'A' && ch <= 'Z'; u32 k = ch == ' ' ? 57 : 0;
    if (up) ch += 32;
    static const char *const sh = "!@#$%^&*()_+{}:\"|<>?~", *const un = "1234567890-=[];'\\,./`";
    for (u32 i = 0; sh[i]; i++) if (sh[i] == ch) { up = true; ch = un[i]; break; }
    if (ch == '`') k = 41; else if (ch == '\\') k = 43;
    for (u32 r = 0; r < 4; r++) for (u32 i = 0; R[r][i]; i++) if (R[r][i] == ch) k = at[r] + i;
    if (up) scan(42, true);
    scan(k, true); scan(k, false);
    if (up) scan(42, false);
}
static char s_later[256];                                     /* opened once this line is done: it asks something, and the script answers */
static bool word(const char **p, const char *w) {
    u32 n = (u32)kstrlen(w);
    if (kstrncmp(*p, w, n) || ((*p)[n] && (*p)[n] != ' ')) return false;
    *p += n; while (**p == ' ') (*p)++;
    return true;
}
/* A check that may take a while: true = it holds, or time is up (then it failed). */
static bool settled(bool holds, u32 now, u32 patience, const char *got) {
    if (!holds && now - s_since < patience) return false;
    if (!holds) s_failed++;
    say(holds ? "ok: " : "FAIL: ", holds ? 0 : got);
    return true;
}
#include "wl_qa_win.inc"
static bool step(u32 now) {                                 /* true: on to the next line */
    const char *p = s_line; char got[96]; window_t *w = front();
    { int r = step_win(&p, now); if (r) return r == 2; }
    if (word(&p, "start") || word(&p, "term")) {
        bool term = s_line[0] == 't';
        static char l[256], out[2048]; kstrncpy(l, p, sizeof l - 1);
        extern int linux_split_args(char *line, char **argv, int max);
        char *av[16]; av[0] = (char *)"linux"; int n = linux_split_args(l, av + 1, 15);
        if (term) { u32 t0 = timer_ms(); linux_command(0, n + 1, av, out, sizeof out); ksprintf(got, "back after %u ms, said:", timer_ms() - t0); say("", got); serial_write(out); serial_write("\n"); return true; }
        int e = linux_start(av[1], n, av + 1, wl_win_env(), &s_ses);
        ksprintf(got, "error %d", e); if (e) s_failed++;
        say(e ? "FAIL: " : "", e ? got : 0);
        return true;
    }
    if (word(&p, "browser")) { webopen(p); return true; }
    if (word(&p, "fox")) { kstrncpy(webopen_qa_prog, p, sizeof webopen_qa_prog - 1); return true; }                    /* PROG in Firefox's place */
    if (word(&p, "ownbrowser")) { shellprefs_set_own_browser(num(&p) != 0); return true; }
    if (word(&p, "clean")) { wm_close_all(); return true; }
    if (word(&p, "settings")) { shell_launch(APP_SETTINGS, "Settings"); window_t *o = wm_find_app(APP_SETTINGS); if (o) o->settings_tab = (u32)num(&p); return true; }
    if (word(&p, "launch")) { shell_launch((app_id_t)num(&p), "App"); return true; }
    if (word(&p, "native")) { u32 n = 0; for (int i = 0; i < MAX_WINDOWS; i++) { window_t *o = wm_get_window(i); n += o->active && o->app == APP_BROWSER; } ksprintf(got, "%u", n); u32 want = (u32)num(&p), ms = (u32)num(&p); return settled(n == want, now, ms ? ms : 3000, got); }
    if (word(&p, "shelf")) {                                 /* the pointer on the browser's place there */
        bool taskbar_slot_rect(app_id_t app, u32 prog, rect_t *out); rect_t r;
        if (!taskbar_slot_rect(webopen_is_firefox() ? APP_LINUX : APP_BROWSER, webopen_is_firefox() ? webopen_firefox() : 0, &r)) { s_failed++; say("FAIL: ", "no place on the Shelf"); return true; }
        mouse_to(r.x + r.w / 2, r.y + r.h / 2, 0); return true;
    }
    if (word(&p, "aim")) {                                   /* a hand outside the machine moves the pointer: aim shelf | aim in X Y | aim X Y */
        static u32 told; bool taskbar_slot_rect(app_id_t app, u32 prog, rect_t *out);
        rect_t r = { 0, 0, 0, 0 }; i32 x, y;
        if (word(&p, "shelf")) taskbar_slot_rect(webopen_is_firefox() ? APP_LINUX : APP_BROWSER, webopen_is_firefox() ? webopen_firefox() : 0, &r);
        else { bool in = word(&p, "in"); r.x = num(&p); r.y = num(&p); if (in && w) r = wl_win_qa_rect(w, r.x, r.y); r.w = r.h = 0; }
        mouse_peek(&x, &y); x = r.x + r.w / 2 - x; y = r.y + r.h / 2 - y;
        ksprintf(got, "%d %d", x, y);
        bool there = x <= 3 && x >= -3 && y <= 3 && y >= -3;
        if (!there && now - told > 80) { told = now; serial_write("[wl-qa] aim: "); serial_write(got); serial_write("\n"); }
        return settled(there, now, 15000, got);
    }
    if (word(&p, "out")) { say("", 0); return true; }        /* the runner does it: out click | out type T | out keys HEX.. | out wheel N | out roll N MS */
    if (word(&p, "isfox")) { ksprintf(got, "%d", webopen_is_firefox()); return settled(webopen_is_firefox() == (num(&p) != 0), now, 3000, got); }
    if (word(&p, "wins")) {                                  /* wins APP HERE ALL [MS]: its windows in this Flow and in all */
        app_id_t a = (app_id_t)num(&p); i32 here = num(&p), all = num(&p); u32 ms = (u32)num(&p); i32 h = 0, n = 0;
        for (int i = 0; i < MAX_WINDOWS; i++) { window_t *o = wm_get_window(i); if (o->active && o->app == a && o->anim_kind != WM_ANIM_CLOSE) { n++; h += wm_on_current_desktop(o); } }
        ksprintf(got, "%d here, %d in all", h, n); return settled(h == here && n == all, now, ms ? ms : 3000, got);
    }
    if (word(&p, "inflow")) { ksprintf(got, "%u", g_current_desktop); return settled((u32)num(&p) == g_current_desktop, now, 3000, got); }
    if (word(&p, "flows")) { ksprintf(got, "%u", wm_desktop_count()); return settled((u32)num(&p) == wm_desktop_count(), now, 3000, got); }
    if (word(&p, "flowname")) { u32 d = (u32)num(&p); while (*p == 32) p++; ksprintf(got, "%s", wm_desktop_name(d)); return settled(!kstrcmp(wm_desktop_name(d), p), now, 3000, got); }
    if (word(&p, "seen")) {                                  /* so many windows show on the screen */
        i32 n = 0; for (int i = 0; i < MAX_WINDOWS; i++) { window_t *o = wm_get_window(i); rect_t r = canvas_rect(o->rect); n += o->active && !o->minimized && o->anim_kind != WM_ANIM_CLOSE && wm_shown(o) && r.x < (i32)SCREEN_W && r.y < (i32)SCREEN_H && r.x + r.w > 0 && r.y + r.h > 0; }
        ksprintf(got, "%d", n); return settled(n == num(&p), now, 3000, got);
    }
    if (word(&p, "view")) {                                  /* view keep N | view same N | view other N: the camera now against the one kept */
        static struct { i64 x, y; u32 z; } s_v[8]; const camera_t *c = canvas_camera();
        if (canvas_moving()) return false;
        bool keep = word(&p, "keep"), same = !keep && word(&p, "same"); if (!keep && !same) word(&p, "other");
        u32 k = (u32)num(&p) & 7;
        if (keep) { s_v[k].x = c->x >> 16; s_v[k].y = c->y >> 16; s_v[k].z = c->zoom; say("", 0); return true; }
        bool is = kabs((i32)(s_v[k].x - (c->x >> 16))) <= 2 && kabs((i32)(s_v[k].y - (c->y >> 16))) <= 2 && kabs((i32)(s_v[k].z - c->zoom)) <= 700;
        ksprintf(got, "%d %d %u%%, not %d %d %u%%", (i32)(c->x >> 16), (i32)(c->y >> 16), c->zoom * 100u / 65536u, (i32)s_v[k].x, (i32)s_v[k].y, s_v[k].z * 100u / 65536u);
        return settled(is == same, now, 3000, got);
    }
    if (word(&p, "look")) { i32 x = num(&p), y = num(&p), z = num(&p); canvas_look((i64)x << 16, (i64)y << 16, (u32)z * 65536u / 100u); return true; }       /* the camera's middle there, zoom in % */
    if (word(&p, "seeall")) { canvas_see_all(); return true; }
    if (word(&p, "slot")) {                                  /* the pointer on an app's place on the Shelf */
        bool taskbar_slot_rect(app_id_t app, u32 prog, rect_t *out); rect_t r;
        if (!taskbar_slot_rect((app_id_t)num(&p), 0, &r)) { s_failed++; say("FAIL: ", "no place"); return true; }
        mouse_to(r.x + r.w / 2, r.y + r.h / 2, 0); return true;
    }
    if (word(&p, "starting")) { ksprintf(got, "%d", webopen_starting()); return settled(webopen_starting() == (num(&p) != 0), now, 3000, got); }
    if (word(&p, "own")) {                                   /* own open | own front | own shelf: CareOS's browser, whatever the default */
        window_t *o = wm_find_app(APP_BROWSER); rect_t r; bool taskbar_slot_rect(app_id_t app, u32 prog, rect_t *out);
        if (word(&p, "open")) { shell_launch_own(APP_BROWSER, "Browser"); return true; }
        if (word(&p, "front")) return settled(o && o->focused, now, 3000, "it is not");
        if (taskbar_slot_rect(APP_BROWSER, 0, &r)) mouse_to(r.x + r.w / 2, r.y + r.h / 2, 0); else { s_failed++; say("FAIL: ", "no place"); }
        return true;
    }
    if (word(&p, "pip")) { extern void pip_run_qa(const char *); pip_run_qa(p); return true; }
    if (word(&p, "foxlimit")) { webopen_limit = (u32)num(&p); return true; }
    if (word(&p, "openfile")) {                              /* a page of that name in the user's folder, made first */
        char full[256]; ksprintf(full, "/home/%s/%s", user_current_name(), p); p = full;
        fs_node_t *f = vfs_resolve_path(p);
        if (!f) { char d[256]; kstrncpy(d, p, sizeof d - 1); d[255] = 0; char *s = kstrrchr(d, '/'); *s = 0; fs_node_t *dir = vfs_resolve_path(d); f = dir ? vfs_mkfile(dir, s + 1) : 0; static const char T[] = "<!doctype html><title>From Files</title>hello"; if (f) vfs_write(f, T, sizeof T - 1); }
        if (kstrlen(p) > 4 && !kstrcmp(p + kstrlen(p) - 4, ".deb")) { kstrcpy(s_later, p); return true; }
        if (kstrlen(p) > 5 && !kstrcmp(p + kstrlen(p) - 5, ".care")) return true;     /* only made: its editor is an app of its own */
        bool ok = fassoc_open(p); if (!ok) s_failed++; say(ok ? "ok: " : "FAIL: ", 0); return true;
    }
    if (word(&p, "picker")) { rect_t r; bool on = pickfile_qa("", &r); return settled(on == (num(&p) != 0), now, 8000, on ? "open" : "closed"); }
    if (word(&p, "pick")) { rect_t r; if (!pickfile_qa(p, &r)) { s_failed++; say("FAIL: ", "not in it"); return true; } mouse_to(r.x + r.w / 2, r.y + r.h / 2, 0); return true; }
    if (word(&p, "tap")) {
        if (now - s_since < 80) return false;
        if (!s_btn) { s_btn = 1; mouse_to(s_x, s_y, 0); return false; }
        if (now - s_since < 160) return false;
        s_btn = 0; mouse_to(s_x, s_y, 0); return true;
    }
    if (word(&p, "snap")) { rect_t r = rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); static char at[FS_PATH_MAX]; bool ok = screenshot_save_rect(&r, at, sizeof at); if (!ok) s_failed++; ksprintf(got, "%s, %u ms", ok ? at : "nothing", timer_ms() - now); say(ok ? "ok: " : "FAIL: ", got); return true; }
    if (word(&p, "files")) {
        extern bool app_files_open_dir(window_t *w, const char *path); char full[FS_PATH_MAX]; ksprintf(full, "/home/%s/%s", user_current_name(), p);
        window_t *o = wm_find_app(APP_FILES); if (!o) { shell_launch(APP_FILES, "Files"); o = wm_find_app(APP_FILES); }
        if (!o || !app_files_open_dir(o, full)) { s_failed++; say("FAIL: ", "no such folder"); } else { wm_focus(o); gui_damage_all_qa(); }
        return true;
    }
    if (word(&p, "filesat")) {
        extern bool app_files_qa_at(window_t *w, u32 nth, rect_t *r); window_t *o = wm_find_app(APP_FILES); rect_t r;
        if (!o || !app_files_qa_at(o, (u32)num(&p), &r)) { s_failed++; say("FAIL: ", "not shown"); return true; }
        r = canvas_rect(r); mouse_to(r.x + r.w / 2, r.y + r.h / 2, 0); return true;
    }
    if (word(&p, "carry")) {
        static u32 n; static i32 fx, fy; i32 x = num(&p), y = num(&p);
        if (now - s_since < n * 60) return false;
        window_t *t = w; for (int i = 0; i < MAX_WINDOWS && !(t && t->app == APP_LINUX); i++) t = wm_get_window(i);
        if (!t) return true;
        rect_t r = wl_win_qa_rect(t, x, y);
        if (!n) { fx = s_x; fy = s_y; s_btn = 1; mouse_to(fx, fy, 0); }
        else if (n < 18) { i32 k = n > 10 ? 10 : (i32)n; mouse_to(fx + (r.x - fx) * k / 10 + (n > 10 ? (i32)n % 2 : 0), fy + (r.y - fy) * k / 10, 0); }
        else { s_btn = 0; mouse_to(r.x, r.y, 0); n = 0; return true; }
        n++; return false;
    }
    if (word(&p, "there")) {
        char full[FS_PATH_MAX], name[128]; u32 n = 0; while (*p && *p != ' ' && n < sizeof name - 1) name[n++] = *p++; name[n] = 0;
        ksprintf(full, "/home/%s/%s", user_current_name(), name); fs_node_t *f = vfs_resolve_path(full); u32 min = (u32)num(&p);
        ksprintf(got, f ? "%u bytes" : "it is not", f ? (u32)f->size : 0); return settled(f && f->type == FS_FILE && f->size >= min, now, 12000, got);
    }
    if (word(&p, "settings")) { extern void app_settings_show(u32 s); app_settings_show((u32)num(&p)); return true; }
    if (word(&p, "setup")) {
        extern void disk_setup_start(void); extern bool disk_setup_busy(u32 *pct); static bool s_on;
        if (!s_on) { if (ext2_is_mounted()) { s_failed++; say("FAIL: ", "set up already"); return true; } disk_setup_start(); s_on = true; return false; }
        if (disk_setup_busy(0) && now - s_since < (u32)num(&p)) return false;
        ksprintf(got, "%s after %u ms", ext2_is_mounted() ? "on the disk" : "not set up", now - s_since); say("setup: ", got);
        return settled(ext2_is_mounted() && !disk_setup_busy(0), now, 1, got);
    }
    bool mk = word(&p, "make");
    if (mk || word(&p, "holds")) {
        char full[FS_PATH_MAX], name[128]; u32 n = 0; while (*p && *p != ' ' && n < sizeof name - 1) name[n++] = *p++; name[n] = 0;
        ksprintf(full, "/home/%s/%s", user_current_name(), name); u32 want = (u32)num(&p), t0 = timer_ms(), ok = 0; fs_node_t *d = vfs_resolve_path(full);
        if (mk && !d) { fs_node_t *h = 0; char *l = kstrrchr(full, '/'); *l = 0; h = vfs_resolve_path(full); d = h ? vfs_mkdir(h, l + 1) : 0; }
        if (d) vfs_find(d, "");
        for (u32 i = 0; d && i < want; i++) {
            char t[64], b[64] = { 0 }; ksprintf(name, "file %u.txt", i); ksprintf(t, "This is file number %u.", i);
            fs_node_t *f = mk ? vfs_mkfile(d, name) : vfs_find(d, name);
            ok += f && (mk ? vfs_write(f, t, (u32)kstrlen(t)) == (int)kstrlen(t) : vfs_read(f, b, 63) == (int)kstrlen(t) && !kstrcmp(b, t));
        }
        ksprintf(got, "%u of %u in %u ms", ok, want, timer_ms() - t0); say("files: ", got); return settled(ok == want, now, 1, got);
    }
    bool wr = word(&p, "save");
    if (wr || word(&p, "reads")) {
        char full[FS_PATH_MAX], name[128], b[128] = { 0 }; u32 n = 0; while (*p && *p != ' ' && n < sizeof name - 1) name[n++] = *p++; name[n] = 0; while (*p == ' ') p++;
        ksprintf(full, "/home/%s/%s", user_current_name(), name); fs_node_t *f = vfs_resolve_path(full);
        if (wr) { char *l = kstrrchr(full, '/'); *l = 0; fs_node_t *d = vfs_resolve_path(full); f = d ? vfs_mkfile(d, l + 1) : 0; return settled(f && vfs_write(f, p, (u32)kstrlen(p)) >= 0, now, 1, "not saved"); }
        if (f) vfs_read(f, b, 127);
        return settled(f && !kstrcmp(b, p), now, 3000, f ? b : "it is not there");
    }
    if (word(&p, "wait")) return now - s_since >= (u32)num(&p);
    if (word(&p, "over")) { bool on = linux_session_alive(s_ses); return settled(!on, now, (u32)num(&p), on ? "still going" : "ended"); }   /* the last one started, within MS */
    if (word(&p, "windows")) {                               /* windows N [within MS] */
        u32 n = (u32)num(&p), ms = (u32)num(&p);
        ksprintf(got, "%u after %u ms", count(), now - s_since);
        if (ms && count() == n) { say("", got); }
        return settled(count() == n, now, ms ? ms : 8000, got);
    }
    if (word(&p, "slots")) { u32 taskbar_slots(void); u32 n = taskbar_slots(); ksprintf(got, "%u", n); return settled(n == (u32)num(&p), now, 3000, got); }
    if (word(&p, "flow")) { wm_switch_desktop((u32)num(&p)); gui_damage_all_qa(); return true; }
    if (word(&p, "still")) {                                 /* the programs draw nothing now */
        if (s_since == now || !s_pics) { s_pics = wl_win_qa_pictures() + 1; return false; }
        if (now - s_since < 1500) return false;
        u32 n = wl_win_qa_pictures() + 1 - s_pics; s_pics = 0; ksprintf(got, "%u pictures in 1.5 s", n);
        if (n > 2) s_failed++;
        say(n > 2 ? "FAIL: " : "ok: ", got); return true;
    }
    if (word(&p, "lag")) {                                   /* the desktop never stands still longer than this, over 2 s */
        if (s_since == now) { s_gap = 0; return false; }
        if (now - s_since < 2000) return false;
        ksprintf(got, "%u ms at most", s_gap); bool ok = s_gap <= (u32)num(&p); if (!ok) s_failed++; say(ok ? "ok: " : "FAIL: ", got); return true;
    }
    if (word(&p, "livewall")) { ((careos_settings_t *)(uintptr_t)settings_get())->wallpaper = WALLPAPER_CARE + CARE_WALL_LIVE + (u32)num(&p); gui_damage_all_qa(); return true; }     /* livewall STYLE: the background moves */
    if (word(&p, "threads")) { extern void lx_threads_dump(void); lx_threads_dump(); return true; }
    if (word(&p, "ahead")) { extern u32 lx_qa_ahead; lx_qa_ahead = (u32)num(&p); return true; }
    if (word(&p, "slowdisk")) { extern u32 blk_qa_delay; blk_qa_delay = (u32)num(&p); return true; }
    if (word(&p, "home")) { launcher_open = true; gui_damage_all_qa(); return true; }
    if (word(&p, "program")) return settled(w && !kstrcmp(shell_win_name(w), p), now, 3000, w ? shell_win_name(w) : "no window");
    if (word(&p, "busy")) {                                  /* the processor over 3 s: at most this many % */
        extern u64 cpustat_prof[]; extern u32 cpustat_prof_n; static bool on;
        static blk_stats_t b0; if (!on) { on = true; cpustat_prof_n = 0; b0 = blk_stats; return false; }
        if (now - s_since < 3000) return false;
        on = false; u32 n = cpustat_prof_n, idle = 0, user = 0; cpustat_prof_n = 1000;
        for (u32 i = 0; i < n; i++) { idle += !cpustat_prof[i]; user += cpustat_prof[i] == 1; }
        for (u32 i = 0; i < n; i++) if (cpustat_prof[i] > 1) { if (!(i % 16)) serial_write("\n[prof]"); ksprintf(got, " %lx", cpustat_prof[i]); serial_write(got); }
        ksprintf(got, "\n[disk] in 3 s: %u reads %u KiB, %u writes %u KiB, %u flushes\n", blk_stats.reads - b0.reads, (u32)(blk_stats.rsec - b0.rsec) / 2, blk_stats.writes - b0.writes, (u32)(blk_stats.wsec - b0.wsec) / 2, blk_stats.flushes - b0.flushes); serial_write(got);
        u32 b = n ? (n - idle) * 100 / n : 100; ksprintf(got, "%u%% busy, %u%% in programs", b, n ? user * 100 / n : 0);
        bool ok = b <= (u32)num(&p); if (!ok) s_failed++; say(ok ? "ok: " : "FAIL: ", got); return true;
    }
    if (word(&p, "popups")) { ksprintf(got, "%u", wl_popup_count()); return settled(wl_popup_count() == (u32)num(&p), now, 3000, got); }
    if (word(&p, "title")) return settled(w && !kstrcmp(w->title, p), now, 3000, w ? w->title : "no window");
    if (word(&p, "focus")) { window_t *f = wm_focused(); return settled((f && f->app == APP_LINUX) == (p[0] == 'a'), now, 3000, f ? f->title : "nothing"); }
    if (word(&p, "size")) {
        i32 a = num(&p), b = num(&p), cw = 0, ch = 0; wl_view_t v = { 0 };
        if (w && w->wl) { wl_win_qa_size(w, &cw, &ch); wl_top_view(w->wl, &v); }
        ksprintf(got, "window %dx%d, picture %dx%d", cw, ch, v.w, v.h);
        return settled(cw == a && ch == b && v.w == a && v.h == b, now, 4000, got);
    }
    if (word(&p, "at")) { i32 x = num(&p); mouse_to(x, num(&p), 0); return true; }
    if (word(&p, "move")) { i32 x = num(&p), y = num(&p); if (w) { rect_t r = wl_win_qa_rect(w, x, y); mouse_to(r.x, r.y, 0); } return true; }
    if (word(&p, "down")) { s_btn |= (u8)(1u << num(&p)); mouse_to(s_x, s_y, 0); return true; }
    if (word(&p, "up")) { s_btn &= (u8)~(1u << num(&p)); mouse_to(s_x, s_y, 0); return true; }
    if (word(&p, "wheel")) { mouse_to(s_x, s_y, -num(&p)); return true; }
    if (word(&p, "click") || word(&p, "drag")) {
        bool drag = s_line[0] == 'd'; i32 x = num(&p), y = num(&p), dx = drag ? num(&p) : 0, dy = drag ? num(&p) : 0; u8 b = (u8)(drag ? 0 : num(&p));
        static u32 phase; static rect_t from;
        if (now - s_since < phase * 60) return false;
        if (!phase) { if (!w) return true; from = wl_win_qa_rect(w, x, y); mouse_to(from.x, from.y, 0); }
        else if (phase == 1) { s_btn |= (u8)(1u << b); mouse_to(from.x, from.y, 0); }
        else if (drag && phase < 10) mouse_to(from.x + dx * ((i32)phase - 1) / 8, from.y + dy * ((i32)phase - 1) / 8, 0);
        else { s_btn &= (u8)~(1u << b); mouse_to(from.x + dx, from.y + dy, 0); phase = 0; return true; }
        phase++; return false;
    }
    if (word(&p, "keydown")) { scan(hex(&p), true); return true; }
    if (word(&p, "keyup")) { scan(hex(&p), false); return true; }
    if (word(&p, "key")) { u32 k[8], n = 0; while (*p && n < 8) k[n++] = hex(&p); for (u32 i = 0; i < n; i++) scan(k[i], true); while (n) scan(k[--n], false); return true; }
    if (word(&p, "type")) { while (*p) typed(*p++); return true; }
    if (word(&p, "pix")) {
        i32 x = num(&p), y = num(&p); u32 want = hex(&p), is = 0;
        if (w) { rect_t r = wl_win_qa_rect(w, x, y); if (r.x >= 0 && r.y >= 0 && r.x < (i32)SCREEN_W && r.y < (i32)SCREEN_H) is = g_screen_buf.pixels[(u32)r.y * SCREEN_W + (u32)r.x] & 0xFFFFFF; ksprintf(got, "%06x at %d,%d of the screen", is, r.x, r.y); }
        bool same = w != 0; for (u32 s = 0; s < 24; s += 8) { i32 d = (i32)(is >> s & 255) - (i32)(want >> s & 255); same &= d > -9 && d < 9; }
        return settled(same, now, 3000, w ? got : "no window");
    }
    if (word(&p, "cursor")) { wl_view_t v; i32 a, b; u32 sh, k = wl_cursor(&v, &a, &b, &sh); ksprintf(got, "%u", k); return settled(k == (u32)num(&p), now, 3000, got); }
    if (word(&p, "scrollfps")) {                             /* the wheel turns for 4 s: pictures a second, and the longest the desktop stood still */
        static u32 at; if (s_since == now || !s_pics) { s_pics = wl_win_qa_pictures() + 1; at = now; s_gap = 0; return false; }
        if (now - at >= 50) { at += 50; mouse_to(s_x, s_y, (now - s_since) / 1000 % 4 < 3 ? 1 : -1); }
        if (now - s_since < 4000) return false;
        u32 n = (wl_win_qa_pictures() + 1 - s_pics) * 1000 / (now - s_since); s_pics = 0;
        ksprintf(got, "%u pictures a second, desktop at most %u ms", n, s_gap); bool ok = n >= (u32)num(&p); if (!ok) s_failed++;
        say(ok ? "ok: " : "FAIL: ", got); return true;
    }
    if (word(&p, "fps")) {
        if (s_since == now || !s_pics) { s_pics = wl_win_qa_pictures() + 1; return false; }
        if (now - s_since < 2000) return false;
        u32 n = (wl_win_qa_pictures() + 1 - s_pics) * 1000 / (now - s_since); s_pics = 0;
        ksprintf(got, "%u pictures a second", n); bool ok = n >= (u32)num(&p); if (!ok) s_failed++;
        say(ok ? "ok: " : "FAIL: ", got); return true;
    }
    if (word(&p, "chirp")) {                                 /* SECONDS: a 17 kHz beep each second, and when it is due by what programs are told (qa/linux/chirp.ps1) */
        static int v; static u32 n; static bool told; static i16 pcm[4800]; u32 all = (u32)num(&p);
        if (s_since == now) {
            for (u32 i = 0; i < 4800; i++) pcm[i] = (i16)(i % 48 == 0 ? 0 : i % 48 == 1 ? 2380 : (-19948 * pcm[i - 1] >> 14) - pcm[i - 2]);
            v = audio_stream_open("Chirp", 48000, 1, 16, AUDIO_KIND_APP, 0); n = 0; told = true; if (v < 0) { s_failed++; say("FAIL: ", "no sound"); return true; }
        }
        if (told && now - s_since >= n * 1000) { if (n == all) { audio_stream_close((u32)v, true); return true; } audio_stream_write((u32)v, pcm, sizeof pcm); told = false; n++; return false; }
        if (!told && now - s_since >= n * 1000 - 960) { told = true; ksprintf(got, "[chirp] %u due in %d ms, says %s\n", n, (i32)(audio_stream_queued_ms((u32)v) + audio_lead_ms()) - 100, audio_slip_says()); serial_write(got); }
        return false;
    }
    if (word(&p, "clipis")) { u32 n = 0; const char *t = clip_kind() == CLIP_TEXT ? clip_text(&n) : 0; return settled(t && n == kstrlen(p) && !kstrncmp(t, p, n), now, 3000, t ? t : "nothing"); }
    if (word(&p, "tty")) { shell_launch_own(APP_TERMINAL, "Terminal"); return true; }
    if (word(&p, "saw")) {                                   /* SECONDS TEXT: the Terminal shows it */
        u32 s = (u32)num(&p); window_t *t = 0; while (*p == ' ') p++;
        for (int i = 0; i < MAX_WINDOWS; i++) { window_t *x = wm_get_window(i); if (x->active && x->app == APP_TERMINAL) t = x; }
        const char *tail = "no Terminal"; bool there = false; u32 l = (u32)kstrlen(p);
        if (t && t->text_buf) { for (u32 i = 0; i + l <= t->text_len && !there; i++) there = !kstrncmp(t->text_buf + i, p, l); tail = t->text_buf + (t->text_len > 300 ? t->text_len - 300 : 0); }
        return settled(there, now, s * 1000, tail);
    }
    if (word(&p, "clip")) { clip_set_text(p, (u32)kstrlen(p), false); return true; }
    if (word(&p, "heapis")) { u32 is = pmm_free_count(); i32 lost = ((i32)s_heap - (i32)is) * 4; ksprintf(got, "%d KB gone", lost); return settled(lost <= num(&p), now, 6000, got); }
    if (word(&p, "heap")) { if (s_since == now) wl_win_env(); if (now - s_since < 1500) return false; s_heap = pmm_free_count(); return true; }
    if (word(&p, "shot")) { if (s_since == now) { say("", 0); } return now - s_since >= 1700; }
    if (word(&p, "do")) {
        if (word(&p, "poweroff")) { extern void power_shutdown(void); power_shutdown(); }
        if (word(&p, "logout")) { g_session_action = SESSION_ACT_LOGOUT; return true; }
        if (!w) return true;
        if (word(&p, "max")) wm_maximize(w); else if (word(&p, "min")) wm_minimize(w); else if (word(&p, "restore")) { if (w->minimized) wm_minimize(w); else wm_focus(w); } else if (word(&p, "close")) wm_close(w);
        else if (word(&p, "full")) wm_set_fullscreen(w, !w->fullscreen); else if (word(&p, "snap")) wm_snap_focused(SNAP_LEFT);
        gui_damage_all_qa();
        return true;
    }
    s_failed++; say("FAIL: unknown: ", 0);
    return true;
}
void wl_win_qa(void) {
    static bool over, busy, in; u32 now = timer_ms();
    if (over || in) return;
    if (s_last && now - s_last > s_gap) s_gap = now - s_last;
    s_last = now;
    if (!s_at) { if (!s_wait) s_wait = now; if (now - s_wait < 800) return; script_load(); s_at = s_text; }
    if (!busy) {
        if (now - s_wait < 50) return;                       /* one thing at a time, as a person would */
        do {
            u32 n = 0;
            if (s_at >= s_end) { ksprintf(s_line, "[wl-qa] done, %u failed\n", s_failed); serial_write(s_line); over = true; return; }
            while (s_at < s_end && *s_at != '\n') { if (*s_at != '\r' && n < sizeof s_line - 1) s_line[n++] = *s_at; s_at++; }
            s_at++; s_line[n] = 0;
        } while (!s_line[0] || s_line[0] == '#');
        busy = true; s_since = now;
    }
    in = true; bool next = step(now); in = false;
    if (next) { busy = false; s_wait = timer_ms(); }
    if (s_later[0]) { char at[256]; kstrcpy(at, s_later); s_later[0] = 0; fassoc_open(at); }
}
#endif
