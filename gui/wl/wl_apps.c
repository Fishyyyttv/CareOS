/* CareOS gui/wl/wl_apps.c -- see wl_apps.h. */
#include "wl_apps.h"
#include "wl_careos.h"
#include "dentry.h"
#include "careshell.h"
#include "ui.h"
#include "tokens.h"
#include "../../kernel/linux/lx_kio.h"
#include "../../apps/usearch.h"

uint32_t *web_image_decode(const unsigned char *data, size_t len, int *ow, int *oh, int *shrink);
void web_image_free(uint32_t *px);
int linux_split_args(char *line, char **argv, int max);
#include "../webopen.h"

static void *zalloc(size_t n) { void *p = kmalloc(n); if (p) kmemset(p, 0, n); return p; }

/* ---- The programs --------------------------------------------------------------------
 * Those with a .desktop file, read once from the Linux disk, and after them the
 * ones only seen as a window. A number stays the same program until restart. */
#define PROGS 128
#define NAMED 96                               /* .desktop files take no more than this */
typedef struct { dentry_t d; bool file, no_icon; u32 run_ms, run_flow; } prog_t;
static prog_t *s_prog[PROGS];                  /* [0] stays NULL */
#define ICONS 48
static struct { u16 prog; u8 size; u32 *px; } s_icon[ICONS];
static u32 s_icon_next;
static u32 s_n = 1, s_home[NAMED], s_nhome;
static bool s_read;

static bool less(const char *a, const char *b) {
    for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y || !x) return (u8)x < (u8)y; }
}
static void read_dir(const char *dir) {
    static char text[16384]; char name[256], path[320];
    for (u64 at = 0; lxk_dir(dir, &at, name); ) {
        u32 l = (u32)kstrlen(name);
        if (l <= 8 || kstrcmp(name + l - 8, ".desktop") || s_n >= NAMED) continue;
        ksprintf(path, "%s/%s", dir, name); name[l - 8] = 0;
        u32 at = 1; while (at < s_n && kstrcmp(s_prog[at]->d.id, name)) at++;
        if (at < s_n && s_prog[at]->file) continue;               /* the first directory wins */
        i64 n = lxk_file(path, text, sizeof text);
        prog_t *p = n > 0 ? (prog_t *)zalloc(sizeof *p) : 0;
        if (!p) continue;
        if (!dentry_parse(name, text, (u32)n, &p->d)) { kfree(p); continue; }
        p->file = true;
        if (at < s_n) { *s_prog[at] = *p; kfree(p); p = s_prog[at]; }           /* seen before: as a window, or it was installed once */
        else s_prog[s_n++] = p;
        if (p->d.shown) {
            u32 k = s_nhome++;
            for (; k && less(p->d.name, s_prog[s_home[k - 1]]->d.name); k--) s_home[k] = s_home[k - 1];
            s_home[k] = at;
        }
    }
}
static void progs(void) {
    if (s_read) return;
    task_hold();                                                  /* a slow disk is no reason to end CareShell */
    s_read = true;
    read_dir("/usr/local/share/applications"); read_dir("/usr/share/applications");
    task_release();
}
/* Something was installed or removed: the numbers stay, what they stand for is read anew. */
void wl_apps_again(void) {
    for (u32 i = 1; i < s_n; i++) s_prog[i]->file = false;
    for (u32 i = 0; i < ICONS; i++) { kfree(s_icon[i].px); s_icon[i].px = 0; }
    s_nhome = 0; s_read = false; progs();
}
const char *wl_prog_name(u32 i) { return i < PROGS && s_prog[i] ? s_prog[i]->d.name : "Linux program"; }
u32 wl_home_count(void) { progs(); return s_nhome; }
u32 wl_home_prog(u32 i) { return i < s_nhome ? s_home[i] : 0; }
u32 wl_prog_of(const char *id) {
    progs();
    if (!id[0]) return 0;
    for (u32 i = 1; i < s_n; i++) if (dentry_is(&s_prog[i]->d, id)) return i;
    prog_t *p = s_n < PROGS ? (prog_t *)zalloc(sizeof *p) : 0;
    if (!p) return 0;
    kstrncpy(p->d.id, id, sizeof p->d.id - 1);
    const char *nm = id; for (const char *c = id; *c; c++) if (*c == '.' && c[1]) nm = c + 1;      /* org.gnome.Maps */
    kstrncpy(p->d.name, nm, sizeof p->d.name - 1);
    s_prog[s_n] = p;
    return s_n++;
}
u32 wl_prog_installed(const char *id) {
    progs();
    for (u32 i = 1; i < s_n; i++) if (s_prog[i]->file && dentry_is(&s_prog[i]->d, id)) return i;
    return 0;
}
bool wl_prog_multi(u32 i) { return i < PROGS && s_prog[i] && s_prog[i]->file && s_prog[i]->d.multi; }
#define ARRIVES_MS 60000u                      /* a slow program's first window may take this long */
u32 wl_prog_flow(u32 i) {
    const prog_t *p = i < PROGS ? s_prog[i] : 0;
    return p && p->run_ms && timer_ms() - p->run_ms < ARRIVES_MS && p->run_flow < wm_desktop_count() ? p->run_flow : g_current_desktop;
}
int wl_prog_run(u32 i, const char *opt, const char *arg, u32 *session) {
    if (i >= PROGS || !s_prog[i] || !s_prog[i]->file) return -LX_ENOENT;
    const dentry_t *d = &s_prog[i]->d;
    char line[320], *av[19];
    int n = dentry_exec(d->exec, d->name, line, sizeof line) ? linux_split_args(line, av, 16) : 0;
#ifdef CAREOS_QA_WL
    extern char webopen_qa_prog[64];
    if (webopen_qa_prog[0] && i == webopen_firefox()) { kstrcpy(line, webopen_qa_prog); n = linux_split_args(line, av, 16); }
#endif
    s_prog[i]->run_ms = timer_ms() | 1; s_prog[i]->run_flow = g_current_desktop;
    if (n && opt) av[n++] = (char *)(uintptr_t)opt;
    if (n && arg) av[n++] = (char *)(uintptr_t)arg;
    av[n] = 0;
    return n ? linux_start(av[0], n, av, wl_win_env(), session) : -LX_EINVAL;
}
static void start_now(u32 i, u32 unused) {
    (void)unused;
    if (i >= PROGS || !s_prog[i] || !s_prog[i]->file) return;
    if (i == webopen_firefox()) { webopen_new_window(); return; }
    window_t *w = s_prog[i]->d.multi ? 0 : wm_find_prog(APP_LINUX, i);
    if (w && !(w->wl_close && timer_ms() - w->wl_close_at < 5000)) { shell_come(w); return; }      /* it has one window: that one, here */
    char why[96]; int e = wl_prog_run(i, 0, 0, 0);
    if (!e) return;
    ksprintf(why, "It could not be started (%d).", e);
    notify_push(s_prog[i]->d.name, why, COL_RED);
}
void wl_prog_start(u32 i) { careshell_post(start_now, i, 0); }     /* not in CareShell: it may be ended half-way */

/* ---- Icons ---------------------------------------------------------------------------- */

/* The picture as the disk has it: the smallest one that is large enough, else the largest. */
static u32 *load(const dentry_t *d, i32 want, i32 *w, i32 *h) {
    static const u16 SZ[] = { 16, 22, 24, 32, 48, 64, 96, 128, 256, 512 };
    enum { N = sizeof SZ / sizeof *SZ };
    if (!d->icon[0]) return 0;
    u32 cap = 512u << 10; u8 *file = (u8 *)kmalloc(cap); char path[224];
    if (!file) return 0;
    i64 n = -1;
    if (d->icon[0] == '/') n = lxk_file(d->icon, file, cap);
    else if (!kstrchr(d->icon, '/')) {
        i32 first = 0; while (first < N - 1 && SZ[first] < want) first++;
        for (i32 k = 0; k < N && n <= 0; k++) {
            i32 i = first + k < N ? first + k : N - 1 - k;
            ksprintf(path, "/usr/share/icons/hicolor/%ux%u/apps/%s.png", (u32)SZ[i], (u32)SZ[i], d->icon);
            n = lxk_file(path, file, cap);
        }
        if (n <= 0) { ksprintf(path, "/usr/share/pixmaps/%s.png", d->icon); n = lxk_file(path, file, cap); }
    }
    int pw = 0, ph = 0, by; u32 *px = n > 0 ? web_image_decode(file, (size_t)n, &pw, &ph, &by) : 0;
    kfree(file);
    *w = pw; *h = ph;
    return px;
}
/* Every pixel is the mean of what it covers, see-through parts counting less. */
static u32 *fit(const u32 *src, i32 w, i32 h, i32 size) {
    u32 *px = (u32 *)zalloc((size_t)size * size * 4u);
    if (!px) return 0;
    i32 big = w > h ? w : h, ow = (size * w + big / 2) / big, oh = (size * h + big / 2) / big;
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    for (i32 y = 0; y < oh; y++) for (i32 x = 0; x < ow; x++) {
        i32 x0 = x * w / ow, x1 = ((x + 1) * w + ow - 1) / ow, y0 = y * h / oh, y1 = ((y + 1) * h + oh - 1) / oh;
        u64 a = 0, r = 0, g = 0, b = 0, n = 0;
        for (i32 v = y0; v < y1 && v < h; v++) for (i32 u = x0; u < x1 && u < w; u++) {
            u32 c = src[v * w + u], ca = c >> 24;
            a += ca; r += (c >> 16 & 255) * ca; g += (c >> 8 & 255) * ca; b += (c & 255) * ca; n++;
        }
        if (a) px[(y + (size - oh) / 2) * size + x + (size - ow) / 2] = (u32)(a / n) << 24 | (u32)(r / a) << 16 | (u32)(g / a) << 8 | (u32)(b / a);
    }
    return px;
}
static const u32 *icon(u32 prog, i32 size) {
    prog_t *p = s_prog[prog];
    if (!p || p->no_icon) return 0;
    for (u32 i = 0; i < ICONS; i++) if (s_icon[i].px && s_icon[i].prog == prog && s_icon[i].size == size) return s_icon[i].px;
    i32 w, h;
    task_hold();
    u32 *src = load(&p->d, size, &w, &h), *px = src ? fit(src, w, h, size) : 0;
    if (src) web_image_free(src); else p->no_icon = true;
    task_release();
    if (!px) return 0;
    u32 k = s_icon_next++ % ICONS;
    kfree(s_icon[k].px);
    s_icon[k].prog = (u16)prog; s_icon[k].size = (u8)size; s_icon[k].px = px;
    return px;
}
void wl_prog_icon(u32 prog, i32 x, i32 y, i32 size) {
    if (prog >= PROGS) prog = 0;
    if (size < 12) return;
    if (size > 128) size = 128;
    i32 real = size, h = size, rx = x, ry = y;
    gfx_zoom_box(&rx, &ry, &real, &h);
    real = real < 12 ? 12 : real > 128 ? 128 : real;
    const u32 *px = icon(prog, real);
    if (px) { gfx_blend_argb_box(x, y, size, size, px, real, real); return; }
    /* none of its own: a tile with its first letter */
    char c[2] = { wl_prog_name(prog)[0], 0 };
    if (c[0] >= 'a' && c[0] <= 'z') c[0] = (char)(c[0] - 32);
    if (c[0] <= ' ' || c[0] > '~') c[0] = 'L';
    u32 slot = size >= 40 ? 4 : size >= 24 ? 2 : 0;
    gfx_rect_rounded(x, y, size, size, (size * 27 + 50) / 100, g_theme->ac);
    i32 tw = gfx_str_role_width(c, FONT_ROLE_UI, slot, FONT_W_BOLD);
    gfx_str_role(x + (size - tw) / 2, gfx_role_label_y(y, size, FONT_ROLE_UI, slot, FONT_W_BOLD), c, g_theme->ac_ink, FONT_ROLE_UI, slot, FONT_W_BOLD);
}

/* ---- Universal Search -------------------------------------------------------------------- */
static void search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    for (u32 i = 0; i < wl_home_count(); i++) {
        const dentry_t *d = &s_prog[s_home[i]]->d;
        const char *t[] = { d->name, d->id, d->comment, NULL };
        us_result_t r; us_result_init(&r, US_K_APP);
        r.score = q->text[0] ? us_match_any(q->text, t) : 40;
        if (r.score <= 0) continue;
        us_set(r.title, sizeof r.title, d->name);
        us_set(r.subtitle, sizeof r.subtitle, d->comment[0] ? d->comment : "Linux program");
        r.id = US_LINUX + s_home[i];
        us_emit(out, &r);
    }
}
static bool activate(const us_result_t *r, u32 act, void *ctx) { (void)act; (void)ctx; wl_prog_start(r->id - US_LINUX); return true; }
void wl_apps_register(void) { us_register_provider(&(us_provider_t){ "linux", US_K_APP, 120, search, activate, NULL }); }
