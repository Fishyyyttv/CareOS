/* CareOS v9 -- apps/app_terminal.c -- Terminal application
 *
 * v10 look (Phase 3 spec §1): Mono 14 body, the prompt drawn as pills, help
 * as a grid of cards built from the command table, a "did you mean" card,
 * a Tab-completion popover, a status bar, and a title-bar toolbar (cwd pill,
 * colour-scheme menu). Rich lines are stored in the scrollback as marked
 * lines (TERM_MARK, see term_layout.h) and drawn here; plain output stays
 * plain text, and output can never forge a marker (term_out sanitises). */
#include "../gui/admin.h"
#include "../kernel/linux/lx_kio.h"
#include "../gui/widgethost.h"
#include "theme.h"
#include "../gui/canvas.h"
#include "apps_common.h"
#include "shellprefs.h"
#include "../gui/look.h"
#include "version.h"
#include "native.h"
#include "klog.h"
#include "term_layout.h"
#include "term_cmds.h"
#include "usearch.h"
#include "../kernel/recovery.h"
#include "usb.h"
#include "font.h"
#include "perf.h"
#include "ui.h"
#include "pip/pip.h"
#include "../gui/textglue.h"

/* -- Terminal Themes & Customization --------------------------------------
 * Each theme carries its own foreground so text stays legible on its own
 * background (important for the Light theme). Colours are integer rgb()
 * literals from well-known palettes -- no floating point, no heap. */
typedef struct {
    const char *name;
    u32 bg;       /* terminal background            */
    u32 text;     /* primary output text            */
    u32 dim;      /* dimmed / secondary text         */
    u32 prompt;   /* prompt + accent colour          */
    u32 input_bg; /* input-bar background            */
    u32 cursor;   /* blinking cursor / selection     */
    u32 border;   /* divider between output & input  */
} term_theme_t;

static const term_theme_t g_term_themes[] = CD_TERM_SCHEMES;

#define TERM_THEME_COUNT (sizeof(g_term_themes) / sizeof(g_term_themes[0]))
#define TERM_THEME_LIGHT 4u

static u32 g_term_theme_idx = 0;   /* Default: Care Dark */
static u8  g_term_opacity   = 235; /* Default 92% (spec §1) */

/* Colours the renderer derives from the active theme. Care Dark / Care Light
 * use the canvas values; the classic palettes get blends of their own. */
#include "tokens.h"
typedef struct {
    u32 bg, text, dim, muted, accent, cursor, card;
    u32 pill_u, pill_u_ink, pill_c, pill_c_ink;
    u32 status, line, pop, pop_sel;
    bool light;
} term_pal_t;

static term_pal_t term_pal(void) {
    const term_theme_t *t = &g_term_themes[g_term_theme_idx];
    term_pal_t p;
    p.light = g_term_theme_idx == TERM_THEME_LIGHT;
    p.bg = t->bg; p.text = t->text; p.dim = t->dim; p.accent = t->prompt; p.cursor = t->prompt;
    /* The two Care themes follow Dusk / Daylight and the Flow accent: the
     * terminal surface, neutral text, and the accent on the prompt and caret. */
    if (g_term_theme_idx == 0 || p.light) {
        p.light = !g_theme->is_dark;
        p.bg = g_theme->term; p.text = g_theme->ink; p.dim = g_theme->ink2; p.muted = g_theme->tx3;
        p.accent = g_theme->ac_tx; p.cursor = g_theme->ac; p.card = g_theme->card;
        p.pill_u = g_theme->ac; p.pill_u_ink = g_theme->ac_ink;
        p.pill_c = g_theme->card; p.pill_c_ink = g_theme->ink2;
        p.status = g_theme->pane; p.line = g_theme->line;
        p.pop = g_theme->pop; p.pop_sel = g_theme->hover2;
        return p;
    }
    p.muted = ui_mix(t->bg, t->text, 150);
    p.card = ui_mix(t->bg, t->text, 22);
    p.pill_u = t->prompt; p.pill_u_ink = t->bg;
    p.pill_c = ui_mix(t->bg, t->cursor, 70); p.pill_c_ink = t->text;
    p.status = ui_mix(t->bg, t->text, 10); p.line = ui_mix(t->bg, t->text, 28);
    p.pop = ui_mix(t->bg, t->text, 30); p.pop_sel = ui_mix(t->bg, t->text, 55);
    return p;
}

static u32 term_group_col(u32 g, bool light) {
    static const u32 dark[TG_COUNT] = CD_TERM_GROUPS_D, lite[TG_COUNT] = CD_TERM_GROUPS_L;
    return g < TG_COUNT ? (light ? lite[g] : dark[g]) : 0;
}

static struct fs_node *term_cwd=NULL;

/* -- Scrollback, wrapping and scrolling state (per Terminal window) --------
 * Output is capped at TERM_SCROLLBACK_MAX bytes (oldest lines dropped). The
 * buffer is wrapped into visual lines for the current width; that layout is
 * cached and rebuilt only when the text, width, font or scale changes. */
#define TERM_SCROLLBACK_MAX  (256u * 1024u)
#define TERM_SCROLLBACK_KEEP (192u * 1024u)
#define TERM_SLOT            2u          /* Mono 14 */
#define TERM_COMP_MAX        8u
#define TERM_RUN_MAX         6u

typedef struct {
    term_vline_t *lines;
    u32  cap, n;                   /* allocated / used visual lines */
    u32  key_len, key_font, key_scale;
    i32  key_width;
    bool follow;                   /* stick to the newest output */
    /* v10 interaction state */
    bool menu_open;                /* colour-scheme menu */
    rect_t menu_btn;               /* its toolbar button, as last drawn */
    bool comp_open;                /* Tab-completion popover */
    u32  comp_n, comp_sel;
    term_comp_t comp[TERM_COMP_MAX];
    char comp_text[TERM_COMP_MAX][96];
    char sugg[256];                /* Enter on an empty line runs this */
    u32  run_n;                    /* "Run it" buttons as last drawn */
    rect_t run_r[TERM_RUN_MAX];
    u32  run_off[TERM_RUN_MAX];
    u32  scroll_ms;                /* last wheel / page scroll */
    struct fs_node *cwd;           /* this session's folder (term_cwd is swapped in per call) */
    bool cwd_set;
    /* Selection over the scrollback: byte offsets into text_buf. It is
     * dropped when the scrollback changes (new output, or trimming). */
    bool sel_on, sel_drag;
    u32  sel_anchor, sel_caret;
    u32  sel_seen_len;             /* text_len when the selection was made */
} term_state_t;

typedef struct { i32 lh, mono_lh, pad_x, pad_y, status_h, text_y, text_h, text_x, text_w; u32 vis; } term_metrics_t;

static term_state_t *term_st(window_t *w) {
    if (!w->term_state) {
        term_state_t *st = (term_state_t *)kmalloc(sizeof(term_state_t));
        if (!st) return NULL;
        kmemset(st, 0, sizeof *st);
        st->follow = true;
        st->key_len = 0xFFFFFFFFu;
        w->term_state = st;
    }
    return (term_state_t *)w->term_state;
}

static void term_invalidate(window_t *w) {
    term_state_t *st = term_st(w);
    if (st) st->key_len = 0xFFFFFFFFu;
}

/* Append raw bytes (markers allowed), then cap the scrollback. */
static void term_raw(window_t *w, const char *s) {
    win_append(w, s);
    if (w->text_len > TERM_SCROLLBACK_MAX) {
        w->text_len = term_trim(w->text_buf, w->text_len, TERM_SCROLLBACK_MAX, TERM_SCROLLBACK_KEEP);
        term_invalidate(w);            /* content shifted; same length can hide it */
    }
}

/* All ordinary output goes through here: marker bytes in file contents or
 * logs become '?', so only the shell itself can start a rich line. */
static void term_out(window_t *w, const char *s) {
    char tmp[128]; u32 n = 0;
    for (; *s; s++) {
        char c = *s;
        if (c == TERM_MARK || c == TERM_SEP) c = '?';
        tmp[n++] = c;
        if (n == sizeof tmp - 1) { tmp[n] = '\0'; term_raw(w, tmp); n = 0; }
    }
    if (n) { tmp[n] = '\0'; term_raw(w, tmp); }
}

/* recovery_command() reports through a plain callback; route it to this window. */
static window_t *g_rec_w;
static void rec_term_out(const char *s) { if (g_rec_w) term_out(g_rec_w, s); }

/* The ONE place Terminal geometry is computed (draw, Enter, wheel and
 * PgUp/PgDn used to disagree, which hid the newest lines after Enter). */
static term_metrics_t term_metrics(window_t *w) {
    rect_t cr = wm_client_rect(w);
    term_metrics_t m;
    i32 sc = (i32)GFX_FONT_SCALE;
    m.mono_lh  = gfx_role_line_h(FONT_ROLE_MONO, TERM_SLOT);
    m.lh       = (m.mono_lh * 4 + 2) / 3;             /* ~1.7 x 14 px */
    m.pad_x    = (cr.w >= 560 ? 26 : 14) * sc;
    m.pad_y    = (cr.h >= 360 ? 22 : 10) * sc;
    m.status_h = cr.h >= 220 ? 28 * sc : 0;
    m.text_x   = cr.x + m.pad_x;
    m.text_y   = cr.y + m.pad_y;
    m.text_w   = cr.w - m.pad_x * 2;
    m.text_h   = cr.h - m.pad_y - m.status_h - 6 * sc;
    if (m.text_w < 40) m.text_w = 40;
    if (m.text_h < m.lh) m.text_h = m.lh;
    m.vis = (u32)(m.text_h / m.lh);
    if (m.vis == 0) m.vis = 1;
    return m;
}

static i32 term_char_w(char c) { return gfx_str_role_width_n(&c, 1, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR); }

/* -- Rich-line geometry ---------------------------------------------------- */
#define HELP_GAP 10
static i32 term_help_cols(i32 width) { return width >= 600 ? 3 : width >= 380 ? 2 : 1; }

/* Height of each card row of the help grid for this width; returns the
 * grid height. row_h gets one entry per row (at most TG_COUNT). */
static i32 term_help_layout(i32 width, i32 *card_w, i32 *row_h, i32 *rows) {
    i32 cols = term_help_cols(width);
    i32 cw = (width - (cols - 1) * HELP_GAP) / cols;
    i32 title_h = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 total = 0, nrows = (TG_COUNT + cols - 1) / cols;
    for (i32 r = 0; r < nrows; r++) {
        i32 mh = 0;
        for (i32 c = 0; c < cols; c++) {
            u32 g = (u32)(r * cols + c);
            if (g >= TG_COUNT) break;
            char line[160]; term_help_line(g, line, sizeof line);
            i32 h = 12 + title_h + 4 +
                    gfx_str_role_wrap(0, 0, cw - 28, line, COL_TRANSPARENT, FONT_ROLE_MONO, 1, FONT_W_REGULAR, 2) + 12;
            if (h > mh) mh = h;
        }
        row_h[r] = mh;
        total += mh + (r ? HELP_GAP : 0);
    }
    *card_w = cw; *rows = nrows;
    return total;
}

/* The card fills two rows (36 px minimum), with 4 px above and below. */
#define SUGG_ROWS 2
static u32 term_rows_cb(const char *line, u32 len, void *ctx) {
    const term_metrics_t *m = (const term_metrics_t *)ctx;
    if (len < 2) return 1;
    i32 h = m->lh;
    if (line[1] == 'H') {
        i32 cw, rh[TG_COUNT], nr;
        h = 6 + term_help_layout(m->text_w, &cw, rh, &nr) + 6;
    } else if (line[1] == 'D') {
        return SUGG_ROWS;
    }
    return (u32)((h + m->lh - 1) / m->lh);
}

/* Re-wrap only when the text, width, font or scale changed. */
static void term_relayout(window_t *w, term_state_t *st, const term_metrics_t *m) {
    u32 font = font_active_index() | (u32)theme_num(LK_FONT_MONO) << 8, scale = GFX_FONT_SCALE;
    i32 width = m->text_w;
    if (st->lines && st->key_len == w->text_len && st->key_width == width &&
        st->key_font == font && st->key_scale == scale) return;
    term_metrics_t mc = *m;
    u32 need = term_wrap_rich(w->text_buf, w->text_len, width, term_char_w, term_rows_cb, &mc, st->lines, st->cap);
    if (need > st->cap) {
        u32 cap = need + need / 2 + 64;
        term_vline_t *nl = (term_vline_t *)kmalloc(cap * sizeof(term_vline_t));
        if (nl) {
            if (st->lines) kfree(st->lines);
            st->lines = nl; st->cap = cap;
            need = term_wrap_rich(w->text_buf, w->text_len, width, term_char_w, term_rows_cb, &mc, st->lines, cap);
        }
    }
    st->n = need < st->cap ? need : st->cap;
    st->key_len = w->text_len; st->key_width = width; st->key_font = font; st->key_scale = scale;
}

/* Visual rows including the live prompt: it sits on the empty line after
 * the final '\n' (or on its own row when output ends mid-line). */
static u32 term_total_rows(window_t *w, const term_state_t *st) {
    u32 n = st->n ? st->n : 1;
    bool ends_nl = w->text_len == 0 || w->text_buf[w->text_len - 1] == '\n';
    return ends_nl ? n : n + 1;
}

/* Scroll by delta visual lines (positive = back in history, like the wheel). */
void app_terminal_scroll(window_t *w, i32 delta) {
    term_state_t *st = term_st(w);
    if (!st) return;
    term_metrics_t m = term_metrics(w);
    term_relayout(w, st, &m);
    u32 total = term_total_rows(w, st);
    u32 max_scroll = total > m.vis ? total - m.vis : 0;
    i32 ns = (i32)w->scroll - delta;
    if (ns < 0) ns = 0;
    if ((u32)ns >= max_scroll) { ns = (i32)max_scroll; st->follow = true; }
    else st->follow = false;
    w->scroll = (u32)ns;
    st->scroll_ms = timer_ms();
}

/* A Linux program running in a terminal (see term_linux). */
#define TERM_JOBS 6
typedef struct { window_t *w; lx_job_t j; bool cr, installs, chained; u8 esc; char next[4][256]; u32 n_next; } term_job_t;
static term_job_t s_jobs[TERM_JOBS];
static term_job_t *term_job(const window_t *w) {
    for (u32 i = 0; i < TERM_JOBS; i++) if (s_jobs[i].w == w) return &s_jobs[i];
    return NULL;
}
void app_terminal_close(window_t *w) {
    term_state_t *st = (term_state_t *)w->term_state;
    term_job_t *job = term_job(w);
    if (job) { linux_job_drop(&job->j, true); job->w = NULL; }
    if (!st) return;
    if (st->lines) kfree(st->lines);
    kfree(st);
    w->term_state = NULL;
}

/* Command history: 32-entry ring shared by all terminal windows. s_hist_idx
 * is the browse position while pressing Up/Down; == s_hist_count means "not
 * browsing" (the live line). s_hist_draft keeps the half-typed line so Down
 * past the newest entry gives it back. */
#define TERM_HIST 32
static char s_term_hist[TERM_HIST][256];
static u32  s_hist_count = 0;   /* total ever pushed (ring index = n % TERM_HIST) */
static u32  s_hist_idx   = 0;
static char s_hist_draft[256];

static void term_hist_push(const char *line){
    if(!line[0]) return;
    /* Skip immediate duplicates, like bash's ignoredups. */
    if(s_hist_count && !kstrcmp(s_term_hist[(s_hist_count-1)%TERM_HIST],line)) return;
    us_note_command(line);   /* Universal Search keeps its own searchable ring */
    kstrncpy(s_term_hist[s_hist_count%TERM_HIST],line,255);
    s_term_hist[s_hist_count%TERM_HIST][255]='\0';
    s_hist_count++;
}

static void term_set_input(window_t *w,const char *s){
    kstrncpy(w->input_buf,s,255); w->input_buf[255]='\0';
    w->input_len=kstrlen(w->input_buf);
    w->cursor_pos=w->input_len;
}

/* Insert c at the cursor, shifting the tail right. */
static void term_insert(window_t *w,char c){
    if(w->input_len>=255) return;
    if(w->cursor_pos>w->input_len) w->cursor_pos=w->input_len;
    for(u32 i=w->input_len+1;i>w->cursor_pos;i--) w->input_buf[i]=w->input_buf[i-1];
    w->input_buf[w->cursor_pos++]=c;
    w->input_len++;
}

/* Delete the char at index i, shifting the tail left. */
static void term_erase_at(window_t *w,u32 i){
    if(i>=w->input_len) return;
    for(u32 j=i;j<w->input_len;j++) w->input_buf[j]=w->input_buf[j+1];
    w->input_len--;
}

static void term_path(struct fs_node *n,char *buf){
    vfs_get_path(n,buf,64); if(!buf[0]){buf[0]='/';buf[1]='\0';}
}

static struct fs_node *term_default_home(void){
    char path[64];
    if(user_current_uid()==0){
        kstrcpy(path,"/root");
    } else {
        kstrcpy(path,"/home/");
        kstrcat(path,user_current_name());
    }
    struct fs_node *h=vfs_resolve_path(path);
    return h ? h : vfs_root();
}

void term_ip_to_str(u32 ip, char *out){
    char a[6],b[6],c[6],d[6];
    out[0]='\0';
    kutoa((ip>>24)&0xff,a,10);
    kutoa((ip>>16)&0xff,b,10);
    kutoa((ip>>8)&0xff,c,10);
    kutoa(ip&0xff,d,10);
    kstrcpy(out,a); kstrcat(out,"."); kstrcat(out,b);
    kstrcat(out,"."); kstrcat(out,c); kstrcat(out,"."); kstrcat(out,d);
}

static int term_parse_ipv4(const char *s, u32 *out){
    if(!s || !out) return -1;
    u32 nums[4]={0,0,0,0};
    int n=0; u32 cur=0; bool have=false;
    while(*s){
        if(*s>='0'&&*s<='9'){
            cur=cur*10u+(u32)(*s-'0');
            if(cur>255u) return -1;
            have=true;
        } else if(*s=='.'){
            if(!have || n>=3) return -1;
            nums[n++]=cur; cur=0; have=false;
        } else return -1;
        s++;
    }
    if(!have || n!=3) return -1;
    nums[3]=cur;
    *out=(nums[0]<<24)|(nums[1]<<16)|(nums[2]<<8)|nums[3];
    return 0;
}

/* -- Rich lines ------------------------------------------------------------ */
/* "~" for the home folder, "~/x" below it, otherwise the absolute path. */
static void term_cwd_display(struct fs_node *n, char *out, u32 cap) {
    char p[64], home[64];
    term_path(n, p);
    app_home_path(home);
    u32 hl = (u32)kstrlen(home);
    if (!kstrncmp(p, home, hl) && (p[hl] == '\0' || p[hl] == '/')) {
        out[0] = '~'; out[1] = '\0';
        kstrncpy(out + 1, p + hl, cap - 2); out[cap - 1] = '\0';
    } else {
        kstrncpy(out, p, cap - 1); out[cap - 1] = '\0';
    }
}

/* The prompt as a rich line: user pill, cwd pill, then the command. */
static void term_emit_prompt(window_t *w, const char *cmdline) {
    char cwd[64]; term_cwd_display(term_cwd, cwd, sizeof cwd);
    char head[4] = { TERM_MARK, 'P', '\0', '\0' };
    char sep[2] = { TERM_SEP, '\0' };
    char safe[256]; u32 k = 0;
    for (; cmdline[k] && k < sizeof safe - 1; k++)
        safe[k] = (cmdline[k] == TERM_MARK || cmdline[k] == TERM_SEP) ? '?' : cmdline[k];
    safe[k] = '\0';
    term_raw(w, head); term_raw(w, user_current_name()); term_raw(w, sep);
    term_raw(w, cwd); term_raw(w, sep); term_raw(w, safe); term_raw(w, "\n");
}

/* "Did you mean" card. kind 'c' = command, 'f' = file. display is what the
 * card shows, command what Run it (or Enter on an empty line) executes. */
static void term_emit_suggest(window_t *w, char kind, const char *typed,
                              const char *display, const char *command) {
    char head[4] = { TERM_MARK, 'D', kind, '\0' };
    char sep[2] = { TERM_SEP, '\0' };
    term_raw(w, head); term_out(w, typed); term_raw(w, sep);
    term_out(w, display); term_raw(w, sep); term_out(w, command); term_raw(w, "\n");
    term_state_t *st = term_st(w);
    if (st) { kstrncpy(st->sugg, command, sizeof st->sugg - 1); st->sugg[sizeof st->sugg - 1] = '\0'; }
}

/* Depth-limited search for a file or folder called name under dir. */
static struct fs_node *term_find_named(struct fs_node *dir, const char *name, bool want_dir, u32 depth) {
    if (!dir || dir->type != FS_DIR || depth == 0) return NULL;
    char p[64]; vfs_get_path(dir, p, sizeof p);
    if (p[0]) vfs_resolve_path(p);                 /* loads ext2 children */
    for (u32 i = 0; i < dir->child_count; i++) {
        struct fs_node *c = dir->children[i];
        if (!kstrcmp(c->name, name) && ((c->type == FS_DIR) == want_dir)) return c;
    }
    for (u32 i = 0; i < dir->child_count; i++) {
        struct fs_node *c = dir->children[i];
        if (c->type != FS_DIR || c->name[0] == '.') continue;
        struct fs_node *f = term_find_named(c, name, want_dir, depth - 1);
        if (f) return f;
    }
    return NULL;
}

/* "cmd x" failed because x does not exist here: offer the same name found
 * under ~. Returns true when a card was shown. */
static bool term_suggest_path(window_t *w, const char *cmd, const char *arg, bool want_dir) {
    const char *base = arg;
    for (const char *q = arg; *q; q++) if (*q == '/' && q[1]) base = q + 1;
    struct fs_node *f = term_find_named(term_default_home(), base, want_dir, 5);
    if (!f) return false;
    char abs[64]; term_path(f, abs);
    if (!kstrcmp(abs, arg)) return false;
    char disp[96], run[128];
    term_cwd_display(f, disp, sizeof disp);
    kstrcpy(run, cmd); kstrcat(run, " "); kstrcat(run, abs);
    term_emit_suggest(w, 'f', arg, disp, run);
    return true;
}


/* "theme <x>": a number, the whole name without spaces ("caredark"), or its
 * first word ("solarized"), case-insensitively. -1 when nothing matches. */
static int term_theme_lookup(const char *arg) {
    if (arg[0] >= '0' && arg[0] <= '9') {
        int num = katoi(arg);
        return (num >= 1 && num <= (int)TERM_THEME_COUNT) ? num - 1 : -1;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (u32 i = 0; i < TERM_THEME_COUNT; i++) {
            const char *nm = g_term_themes[i].name;
            u32 a = 0, b = 0; bool ok = true;
            while (arg[a] && nm[b]) {
                if (nm[b] == ' ') { if (pass == 1) break; b++; continue; }
                char x = arg[a], y = nm[b];
                if (x >= 'A' && x <= 'Z') x += 32;
                if (y >= 'A' && y <= 'Z') y += 32;
                if (x != y) { ok = false; break; }
                a++; b++;
            }
            if (!ok || arg[a]) continue;
            if (pass == 0 && nm[b] == '\0') return (int)i;
            if (pass == 1 && (nm[b] == '\0' || nm[b] == ' ')) return (int)i;
        }
    }
    return -1;
}

/* look: the theme tokens (gui/look.c). */
static void cmd_look(window_t *w, int argc, char **argv) {
    char b[200], v[LOOK_TEXT_MAX];
    const char *a = argc >= 2 ? argv[1] : "list";
    if (!kstrcmp(a, "list")) {
        for (int i = 0; i < LK_COUNT; i++) {
            const look_def_t *d = look_def(i);
            look_show(i, theme_num(i), theme_text(i), v, sizeof v);
            ksprintf(b, "%-22s %-12s %s%s\n", d->name, v[0] ? v : "-", d->what, theme_changed(d->name) ? "  (yours)" : "");
            term_out(w, b);
        }
        term_out(w, "usage: look set <name> <value> | reset <name|all> | save <file> | load <file>\n");
    } else if (!kstrcmp(a, "set") && argc >= 4) {
        const look_def_t *d = look_def(look_find(argv[2]));
        if (!d) term_out(w, "look: no such name. Type look to see them all.\n");
        else if (theme_set(argv[2], argv[3])) term_out(w, "ok\n");
        else if (d->fixed) term_out(w, "look: this one cannot be changed yet\n");
        else if (d->type == LT_COLOR) term_out(w, "look: a colour looks like ff7a59\n");
        else if (d->type == LT_WORD) { ksprintf(b, "look: one of: %s\n", d->words); term_out(w, b); }
        else if (d->type == LT_TEXT) term_out(w, look_find(argv[2]) == LK_WALL_PATH ? "look: no picture there\n" : "look: not available\n");
        else { char lo[16], hi[16]; look_show(look_find(argv[2]), d->lo, "", lo, sizeof lo); look_show(look_find(argv[2]), d->hi, "", hi, sizeof hi);
               ksprintf(b, "look: a number from %s to %s\n", lo, hi); term_out(w, b); }
    } else if (!kstrcmp(a, "reset") && argc >= 3) {
        term_out(w, theme_unset(argv[2]) ? "ok\n" : "look: no such name\n");
    } else if (!kstrcmp(a, "save") && argc >= 3) {
        static char t[LOOK_FILE_MAX]; u32 n = theme_save(t, sizeof t);
        struct fs_node *f = argv[2][0] == '/' ? vfs_resolve_path(argv[2]) : vfs_find(term_cwd, argv[2]);
        if (!f && argv[2][0] != '/') f = vfs_mkfile(term_cwd, argv[2]);
        if (!f || f->type != FS_FILE || !n) { term_out(w, "look: could not write there (use a name in this folder)\n"); return; }
        term_out(w, vfs_write(f, t, n) < 0 ? "look: could not write\n" : "saved\n");
    } else if (!kstrcmp(a, "load") && argc >= 3) {
        struct fs_node *f = argv[2][0] == '/' ? vfs_resolve_path(argv[2]) : vfs_find(term_cwd, argv[2]);
        if (!f || f->type != FS_FILE) term_out(w, "look: no such file\n");
        else term_out(w, theme_load(vfs_file_str(f), (u32)f->size) ? "ok\n" : "look: not a look file, or it is damaged; nothing changed\n");
    } else term_out(w, "usage: look [list] | set <name> <value> | reset <name|all> | save <file> | load <file>\n");
}

/* widget: the .cwidget files on the desktop (gui/widgethost.c). */
static void cmd_widget(window_t *w, int argc, char **argv) {
    char b[320];
    const char *a = argc >= 2 ? argv[1] : "list";
    if (!kstrcmp(a, "list")) {
        wh_info_t v;
        for (u32 i = 0; i < widgethost_count(); i++) {
            if (!widgethost_info(i, &v)) continue;
            ksprintf(b, "%-14s %-8s %s", v.name, v.paused ? "paused" : v.on ? "on" : "off", v.user ? "yours" : "built in");
            term_out(w, b);
            if (v.draws) { ksprintf(b, "   drawn %u times, %u.%02u ms on average, %u.%02u at most", v.draws, v.mean_us / 1000, v.mean_us / 10 % 100, v.worst_us / 1000, v.worst_us / 10 % 100); term_out(w, b); }
            term_out(w, "\n");
            if (v.err[0]) { if (v.err_line) ksprintf(b, "    line %u: %s\n", v.err_line, v.err); else ksprintf(b, "    %s\n", v.err); term_out(w, b); }
        }
        term_out(w, "usage: widget on|off|edit <name> | reload\nYour own go into ~/Widgets/<name>.cwidget and show up when you save them.\n");
        return;
    }
    if (!kstrcmp(a, "reload")) { widgethost_reload(); term_out(w, "ok\n"); return; }
    int i = argc >= 3 ? widgethost_find(argv[2]) : -1;
    if (argc < 3) term_out(w, "usage: widget [list] | on|off|edit <name> | reload\n");
    else if (i < 0) term_out(w, "widget: no such widget. Type widget to see them all.\n");
    else if (!kstrcmp(a, "on") || !kstrcmp(a, "off")) { widgethost_set((u32)i, !kstrcmp(a, "on")); term_out(w, "ok\n"); }
    else if (!kstrcmp(a, "edit")) { const char *bad = widgethost_edit((u32)i); term_out(w, bad ? bad : "ok"); term_out(w, "\n"); }
    else term_out(w, "usage: widget [list] | on|off|edit <name> | reload\n");
}

/* -- Linux programs in the terminal ----------------------------------------
 * What a program writes appears as it comes; while it runs, a typed line goes
 * to it, Ctrl+C ends it and Ctrl+D says there is no more. */
int linux_split_args(char *line, char **argv, int max);
static void term_exec(window_t *w, char *line);
static bool term_is_cmd(const char *s) { for (u32 i = 0; i < TERM_CMD_COUNT; i++) if (!kstrcmp(TERM_CMDS[i].name, s)) return true; return false; }

static bool term_linux(window_t *w, int argc, char **argv, bool admin, bool installs) {
    term_job_t *t = term_job(NULL);
    if (!t) { term_out(w, "Too many programs are running in terminals.\n"); return false; }
    kmemset(t, 0, sizeof *t);
    char *talk[3] = { argv[0], (char *)(uintptr_t)"-i", NULL };       /* alone, these are for talking to */
    if (argc == 1 && (!kstrcmp(argv[0], "python3") || !kstrcmp(argv[0], "python") || !kstrcmp(argv[0], "node") || !kstrcmp(argv[0], "bash") || !kstrcmp(argv[0], "sh"))) { argv = talk; argc = 2; }
    int e = linux_job_start(&t->j, term_cwd, argc, argv, admin);
    if (e) {
        char m[200];
        if (!lxk_disk()) kstrcpy(m, "Linux programs need the CareOS Linux disk, and this computer has none.\n");
        else if (installs) ksprintf(m, "The app installer is not on this Linux disk (%d).\n", e);
        else ksprintf(m, "%.100s could not be started (%d).\n", argv[0], e);
        term_out(w, m);
        return false;
    }
    t->w = w; t->installs = installs;
    return true;
}
/* Back to the start of the last line. */
static void term_line_again(window_t *w) {
    u32 k = w->text_len;
    while (k && w->text_buf[k - 1] != '\n') k--;
    if (k != w->text_len) { w->text_len = k; w->text_buf[k] = '\0'; term_invalidate(w); }
}
static void term_job_text(window_t *w, term_job_t *t, const char *s, u32 n) {
    char tmp[256]; u32 k = 0;
    for (u32 i = 0; i < n; i++) {
        char c = s[i];
        if (t->esc) {                                    /* colours and the like: left out */
            if (t->esc == 1) t->esc = c == '[' ? 2 : c == ']' ? 3 : 0;
            else if (t->esc == 2) { if (c >= '@' && c <= '~') t->esc = 0; }
            else if (c == 0x07) t->esc = 0; else if (c == 0x1B) t->esc = 1;
            continue;
        }
        if (c == 0x1B) { t->esc = 1; continue; }
        if (k > sizeof tmp - 10 || c == '\r' || c == '\b' || t->cr) { tmp[k] = '\0'; term_out(w, tmp); k = 0; }
        if (t->cr && c != '\r') { t->cr = false; if (c != '\n') term_line_again(w); }
        if (c == '\r') t->cr = true;
        else if (c == '\b') { if (w->text_len && w->text_buf[w->text_len - 1] != '\n') { w->text_buf[--w->text_len] = '\0'; term_invalidate(w); } }
        else if (c == '\t') { do tmp[k++] = ' '; while (k % 8); }
        else if (c == '\n' || (u8)c >= 32) tmp[k++] = c;
    }
    tmp[k] = '\0'; term_out(w, tmp);
}
static void term_line_end(window_t *w) { if (w->text_len && w->text_buf[w->text_len - 1] != '\n') term_raw(w, "\n"); }
static void term_job_end(term_job_t *t, bool stop, int code) {
    window_t *w = t->w; char next[4][256]; u32 n = t->n_next, from = t->chained && code; bool installs = t->installs;       /* a && b */
    kmemcpy(next, t->next, sizeof next);
    linux_job_drop(&t->j, stop);
    t->w = NULL;
    term_line_end(w);
    term_raw(w, "\n");
    if (installs) { extern void wl_apps_again(void); wl_apps_again(); }        /* Home shows what is there now */
    for (u32 i = from; i < n && !stop; i++) app_terminal_run(w, next[i]);
}
bool app_terminal_tick(void) {
    bool any = false;
    for (u32 i = 0; i < TERM_JOBS; i++) {
        term_job_t *t = &s_jobs[i]; char b[2048]; u32 n; int code = 0;
        if (!t->w) continue;
        bool over = linux_job_over(&t->j, &code);        /* asked first: what it wrote before is all there */
        for (u32 k = 0; k < 16 && (n = linux_job_read(&t->j, b, sizeof b)); k++) { term_job_text(t->w, t, b, n); any = true; }
        if (linux_job_waiting(&t->j)) continue;
        if (over && code && !t->installs) { char m[64]; ksprintf(m, code > 128 ? "(ended by signal %d)\n" : "(ended with code %d)\n", code > 128 ? code - 128 : code); term_line_end(t->w); term_out(t->w, m); }
        if (over || linux_job_window(&t->j)) { term_job_end(t, false, over ? code : 0); any = true; }
    }
    return any;
}

/* -- care, sudo, apt: with administrator rights ----------------------------- */
static bool term_word(const char *a, const char *const *list) { for (; *list; list++) if (!kstrcmp(a, *list)) return true; return false; }
static bool term_care(window_t *w, const char *typed) {
    static const char *const names[] = { "care", "sudo", "apt", "apt-get", "dpkg", NULL }, *const apts[] = { "apt", "apt-get", "dpkg", NULL },
        *const change[] = { "install", "add", "-i", "remove", "uninstall", "purge", "-r", "autoremove", "update", "upgrade", NULL },
        *const look[] = { "search", "list", "info", "show", NULL };
    char line[256], *all[20], **av = all + 2;            /* room for the installer's name in front */
    kstrncpy(line, typed, sizeof line - 1); line[sizeof line - 1] = '\0';
    int ac = linux_split_args(line, av, 17);
    if (!ac || !term_word(av[0], names)) return false;
    bool care = !kstrcmp(av[0], "care"), apt = term_word(av[0], apts);
    if (!apt) { av++; ac--; }
    if (ac && !kstrcmp(av[0], "-k")) { admin_forget(); term_out(w, "The password will be asked for again.\n"); return true; }
    if (ac && care) {                                    /* a script, as ever */
        struct fs_node *f = av[0][0] == '/' ? vfs_resolve_path(av[0]) : vfs_find(term_cwd, av[0]);
        u32 l = (u32)kstrlen(av[0]);
        bool named = (l > 3 && !kstrcmp(av[0] + l - 3, ".cl")) || (l > 5 && !kstrcmp(av[0] + l - 5, ".care"));
        if (named || (f && f->type == FS_FILE && !term_word(av[0], change) && !term_word(av[0], look))) return false;
    }
    if (ac && term_word(av[0], apts)) { apt = true; if (ac > 1 || kstrcmp(av[0], "dpkg")) { av++; ac--; } }
    if (!ac) {
        term_out(w, "care install <app>     download an app and put it in Home (care install discord)\n"
                    "care install <file>    install a .deb you downloaded\n"
                    "care remove <app>      take it out again\n"
                    "care search <words>    look for apps\n"
                    "care list              what you installed\n"
                    "care update            newer versions of what you installed\n"
                    "care <command>         run any command as administrator\n"
                    "care <script.care>     run a Care script\n");
        return true;
    }
    while (ac > 1 && (!kstrcmp(av[0], "-y") || !kstrcmp(av[0], "--yes"))) { av++; ac--; }
    bool ch = term_word(av[0], change);
    if (ch || term_word(av[0], look)) {
        if (ch) {
            char what[200]; kstrcpy(what, "care"); for (int i = 0; i < ac && kstrlen(what) + 40 < sizeof what; i++) { kstrcat(what, " "); u32 l = (u32)kstrlen(what), m = (u32)kstrlen(av[i]); if (m > 39) kstrcat(what, "..."); kstrcat(what, m > 39 ? av[i] + m - 36 : av[i]); (void)l; }       /* the end of a long one: that is its name */
            if (!admin_ask(what)) { term_out(w, "Not allowed: nothing was changed.\n"); return true; }
        }
        /* this version's own, which may be newer than the disk */
        av[-1] = (char *)(uintptr_t)(vfs_resolve_path("/System/linux/care-apps") ? "/careos/System/linux/care-apps" : "/usr/lib/careos/care-apps"); av[-2] = (char *)(uintptr_t)"python3"; av[ac] = NULL;
        term_linux(w, ac + 2, av - 2, ch, true);
        return true;
    }
    if (apt) { term_out(w, "That is not something the app installer knows. Type care to see what it does.\n"); return true; }
    const char *at = typed; while (*at == ' ') at++;
    while (*at && *at != ' ') at++;
    while (*at == ' ') at++;
    if (term_is_cmd(av[0]) && kstrcmp(av[0], "linux")) { char rest[256]; kstrcpy(rest, at); term_exec(w, rest); return true; }    /* CareOS's own commands may do all they can as it is */
    if (!kstrcmp(av[0], "linux") && ac > 1) { av++; ac--; }
    if (!linux_program_there(av[0])) { char m[160]; ksprintf(m, "%.100s: command not found\n", av[0]); term_out(w, m); return true; }
    if (!admin_ask(at)) { term_out(w, "Not allowed: it was not run.\n"); return true; }
    av[ac] = NULL;
    term_linux(w, ac, av, true, false);
    return true;
}

/* A folder as it was typed: from here, from home (~) or from the top. */
static struct fs_node *term_folder(const char *p) {
    struct fs_node *d = term_cwd;
    if (*p == '/') return vfs_resolve_path(p);
    if (*p == '~' && (!p[1] || p[1] == '/')) { d = term_default_home(); p++; }
    while (d && *p) {
        char s[FS_NAME_MAX]; u32 n = 0;
        while (*p == '/') p++;
        while (*p && *p != '/') { if (n + 1 >= sizeof s) return NULL; s[n++] = *p++; }
        s[n] = '\0';
        if (!n || !kstrcmp(s, ".")) continue;
        d = !kstrcmp(s, "..") ? (d->parent ? d->parent : d) : vfs_find(d, s);
    }
    return d;
}
/* -- Lines for the shell ----------------------------------------------------
 * CareOS's own commands take one line as it is. What has pipes, > or && in it,
 * or options only Linux's file commands know, goes to bash; so does what is
 * started by its path. */
typedef struct { bool shell, dash; const char *then, *rest; } term_look_t;     /* then: the first && or ; and what is behind */
static term_look_t term_look(const char *l) {
    term_look_t r = { 0 }; char q = 0;
    for (const char *p = l; *p; p++) {
        if (*p == '\\' && q != '\'' && p[1]) { p++; r.shell = true; continue; }
        if (q) { if (*p == q) q = 0; else if (q == '"' && (*p == '$' || *p == '`')) r.shell = true; continue; }
        if (*p == '"' || *p == '\'') { q = *p; continue; }
        if (*p == '-' && p > l && p[-1] == ' ') r.dash = true;
        if (kstrchr("|><&;$`*()", *p)) r.shell = true;
        if (!r.then && (*p == ';' || (*p == '&' && p[1] == '&'))) { r.then = p; r.rest = p + (*p == '&' ? 2 : 1); }
    }
    return r;
}
static const char *term_get(const char *cmd) {            /* well known, and how to get it */
    static const char *const known[][2] = {
        { "node", "node" }, { "npm", "node" }, { "npx", "node" }, { "nodejs", "node" }, { "pip", "pip" }, { "pip3", "pip" }, { "gcc", "gcc" }, { "g++", "gcc" },
        { "cc", "gcc" }, { "make", "gcc" }, { "git", "git" }, { "go", "go" }, { "rustc", "rust" }, { "cargo", "rust" }, { "java", "java" }, { "javac", "java" },
        { "ruby", "ruby" }, { "gem", "ruby" }, { "php", "php" }, { "lua", "lua" }, { "ghc", "haskell" }, { "code", "vscode" },
        { "sed", "tools" }, { "grep", "tools" }, { "awk", "tools" }, { "find", "tools" }, { "less", "tools" }, { "nano", "tools" }, { "tree", "tools" }, { "unzip", "tools" }, { "zip", "tools" }, { "xz", "tools" }, { "diff", "tools" }, { "file", "tools" }, { "which", "tools" } };
    for (u32 i = 0; i < sizeof known / sizeof known[0]; i++) if (!kstrcmp(cmd, known[i][0])) return known[i][1];
    return NULL;
}
static bool term_shell(window_t *w, const char *line) {
    static const char *const files[] = { "ls", "cat", "mkdir", "rm", "touch", "echo", "pwd", "ps", "date", "uname", "whoami", "curl", NULL },
        *const ours[] = { "cd", "care", "sudo", "apt", "apt-get", NULL }, *const words[] = { "for", "while", "if", "export", "source", ".", "[", "test", "true", "false", "time", "exec", NULL };
    char first[64]; u32 n = 0;
    while (*line == ' ') line++;
    while (line[n] && !kstrchr(" |><&;()\"'", line[n]) && n + 1 < sizeof first) { first[n] = line[n]; n++; }
    first[n] = '\0';
    if (!lxk_disk()) return false;
    term_look_t k = term_look(line);
    if (term_word(first, ours)) {                         /* these are CareOS's: one part after the other */
        if (!k.then) return false;
        char one[256]; u32 l = (u32)(k.then - line); if (l > 255) l = 255;
        kmemcpy(one, line, l); while (l && one[l - 1] == ' ') l--; one[l] = '\0';
        bool both = *k.then == '&', cd = !kstrcmp(first, "cd");
        const char *at = one + 2; while (*at == ' ') at++;
        struct fs_node *to = cd ? (*at ? term_folder(at) : term_default_home()) : NULL;
        char rest[256]; kstrncpy(rest, k.rest, 255); rest[255] = '\0';
        term_exec(w, one);
        term_job_t *t = term_job(w);
        if (t) { if (t->n_next < 4) { const char *r = rest; while (*r == ' ') r++; kstrcpy(t->next[t->n_next++], r); t->chained = both; } }
        else if (!both || (cd && to && to == term_cwd)) term_exec(w, rest);
        return true;
    }
    char *av[4] = { (char *)(uintptr_t)"bash", (char *)(uintptr_t)"-c", (char *)(uintptr_t)line, NULL };
    bool there = first[0] && linux_program_there(first);
    if (term_is_cmd(first)) {
        if (!term_word(first, files) || !there || !(k.shell || (k.dash && kstrcmp(first, "curl")))) return false;
    } else if (!kstrcmp(first, "print") && line[n] == '(') {
        av[0] = (char *)(uintptr_t)"python3";             /* a line of Python */
    } else if (!kstrcmp(first, "console.log") && linux_program_there("node")) {
        av[0] = (char *)(uintptr_t)"node"; av[1] = (char *)(uintptr_t)"-e";
    } else if (!there) {
        const char *get = term_get(first);
        if (get) { char m[160]; ksprintf(m, "%s is not installed yet. Get it with: care install %s\n", first, get); term_out(w, m); return true; }
        if (!kstrchr(first, '/') && !kstrchr(first, '=') && !term_word(first, words)) return false;
    } else if (!k.shell) return false;
    term_linux(w, 3, av, false, false);
    return true;
}

static void term_exec(window_t *w,char *line){
    if(!term_cwd) term_cwd=term_default_home();
    if (term_shell(w, line)) return;
    if (term_care(w, line)) return;
    { const char *q=line; while(*q==' ')q++;
      if(!kstrncmp(q,"linux ",6)){                       /* quotes group words here */
        char *av[17]; int ac=linux_split_args(line, av, 16);
        if(ac>1){ av[ac]=NULL; term_linux(w, ac-1, av+1, false, false); return; }
      } }
    char whole[256]; kstrncpy(whole, line, sizeof whole - 1); whole[sizeof whole - 1] = '\0';
    char *argv[8]; int argc=0; char *p=line;
    while(*p){while(*p==' ')p++;if(!*p)break;argv[argc++]=p;if(argc>=8)break;while(*p&&*p!=' ')p++;if(*p)*p++='\0';}
    if(!argc) return;
    const char *cmd=argv[0];

    if(!kstrcmp(cmd,"linux")){
        extern void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap);
        static char out[8192]; linux_command(term_cwd, argc, argv, out, sizeof out);
        term_out(w, out); return;
    }
    if(!kstrcmp(cmd,"native")){
        char out[4096]; native_command(term_cwd, argc, argv, out, sizeof out);
        term_out(w, out);
    }
    else if(!kstrcmp(cmd,"clear")){win_clear(w);}
    else if(!kstrcmp(cmd,"theme") || !kstrcmp(cmd,"termtheme")){
        if(argc<2 || !kstrcmp(argv[1],"list")){
            char cntbuf[4]; kutoa(TERM_THEME_COUNT, cntbuf, 10);
            term_out(w,"Terminal Theme Presets:\n");
            for(u32 i=0; i<TERM_THEME_COUNT; i++){
                char num[4]; kutoa(i+1, num, 10);
                term_out(w, " "); term_out(w, num); term_out(w, ". ");
                term_out(w, g_term_themes[i].name);
                if(i == g_term_theme_idx) term_out(w, "  [active]");
                term_out(w, "\n");
            }
            term_out(w,"usage: theme <name|1-"); term_out(w,cntbuf);
            term_out(w,">   (or a name: care, solarized, nord, gruvbox, carelight...)\n");
            term_out(w,"tip: Ctrl+T cycles themes\n");
            return;
        }
        int chosen = term_theme_lookup(argv[1]);
        if(chosen >= 0 && (u32)chosen < TERM_THEME_COUNT){
            g_term_theme_idx = (u32)chosen;
            term_out(w, "Terminal theme set to ");
            term_out(w, g_term_themes[g_term_theme_idx].name);
            term_out(w, "\n");
        } else {
            term_out(w, "theme: unknown preset. Use 'theme list' to view options.\n");
        }
    }
    else if(!kstrcmp(cmd,"opacity") || !kstrcmp(cmd,"transparency")){
        if(argc<2){
            char valbuf[16];
            u32 pct = (g_term_opacity * 100) / 255;
            kutoa(pct, valbuf, 10);
            term_out(w, "Current terminal opacity: ");
            term_out(w, valbuf);
            term_out(w, "% (alpha ");
            kutoa(g_term_opacity, valbuf, 10);
            term_out(w, valbuf);
            term_out(w, "/255)\nusage: opacity <0-100>\n");
            return;
        }
        int val = katoi(argv[1]);
        if(val < 0) val = 0;
        if(val > 255) val = 255;
        if(val <= 100 && kstrlen(argv[1]) <= 3){
            val = (val * 255) / 100;
        }
        g_term_opacity = (u8)val;
        u32 pct = (g_term_opacity * 100) / 255;
        char valbuf[16];
        kutoa(pct, valbuf, 10);
        term_out(w, "Terminal opacity set to ");
        term_out(w, valbuf);
        term_out(w, "%\n");
    }
    else if(!kstrcmp(cmd,"ls")){
        struct fs_node *d=(argc>=2&&argv[1][0]!='/')?vfs_find(term_cwd,argv[1]):(argc>=2?vfs_resolve_path(argv[1]):term_cwd);
        if(!d){term_out(w,"ls: not found\n");return;}
        for(u32 i=0;i<d->child_count;i++){
            term_out(w,d->children[i]->name);
            term_out(w,d->children[i]->type==FS_DIR?"/  ":"  ");
        }
        term_out(w,"\n");
    }
    else if(!kstrcmp(cmd,"cd")){
        const char *dest=(argc<2)?"~":argv[1];
        struct fs_node *nd=term_folder(dest);
        if(nd&&nd->type==FS_DIR) term_cwd=nd;
        else if(!term_suggest_path(w,"cd",dest,true)) term_out(w,"cd: not found\n");
    }
    else if(!kstrcmp(cmd,"clip")){
        const char *sub = argc>=2 ? argv[1] : "list";
        if(!kstrcmp(sub,"list")){
            if(!clip_count()){ term_out(w,"clipboard is empty\n"); return; }
            for(u32 i=0;i<clip_count();i++){
                char n[8], d[96]; kutoa(i+1,n,10); clip_describe(i,d,sizeof d);
                term_out(w,n); term_out(w,". "); term_out(w,d); term_out(w,"\n");
            }
        } else if(!kstrcmp(sub,"copy")){
            if(argc<3){ term_out(w,"usage: clip copy <text>\n"); return; }
            char buf[200]; buf[0]=0;
            for(int i=2;i<argc;i++){ if(i>2) kstrcat(buf," "); kstrcat(buf,argv[i]); }
            clip_set_source(APP_TERMINAL); clip_set_text(buf,(u32)kstrlen(buf),false); clip_set_source(APP_NONE);
            term_out(w,"copied\n");
        } else if(!kstrcmp(sub,"paste")){
            u32 pl=0; const char *pt=clip_text(&pl);
            if(!pt){ term_out(w, clip_kind()==CLIP_IMAGE ? "(image on clipboard)\n" : "clipboard is empty\n"); return; }
            term_out(w,pt); term_out(w,"\n");
        } else if(!kstrcmp(sub,"pin") && argc>=3){
            u32 i=(u32)katoi(argv[2]); if(i>=1 && i<=clip_count()){ clip_pin_toggle(i-1); term_out(w,"toggled pin\n"); } else term_out(w,"clip: no such entry\n");
        } else if(!kstrcmp(sub,"use") && argc>=3){
            u32 i=(u32)katoi(argv[2]); if(i>=1 && clip_promote(i-1)) term_out(w,"entry is now current\n"); else term_out(w,"clip: no such entry\n");
        } else if(!kstrcmp(sub,"clear")){ clip_clear_unpinned(); term_out(w,"cleared (pinned kept)\n"); }
        else term_out(w,"usage: clip [list|copy <text>|paste|pin <n>|use <n>|clear]   (Win+V opens history)\n");
    }
    else if(!kstrcmp(cmd,"assoc")){
        if(argc>=4 && !kstrcmp(argv[1],"set")){
            app_id_t a2=fassoc_app_from_name(argv[3]);
            if(a2!=APP_NONE && fassoc_set_default(argv[2],a2)) term_out(w,"default app updated\n");
            else term_out(w,"assoc: unknown extension or app\n");
            return;
        }
        for(u32 i=0;i<fassoc_type_count();i++){
            const char *e,*m,*l; app_id_t d;
            if(!fassoc_type_at(i,&e,&m,&l,&d)) continue;
            term_out(w,e); term_out(w,"  "); term_out(w,m); term_out(w,"  ->  "); term_out(w,fassoc_app_name(d)); term_out(w,"\n");
        }
        term_out(w,"usage: assoc [set <ext> <app>]\n");
    }
    else if(!kstrcmp(cmd,"open")){
        if(argc<2){ term_out(w,"usage: open <file>\n"); return; }
        struct fs_node *f=argv[1][0]=='/'?vfs_resolve_path(argv[1]):vfs_find(term_cwd,argv[1]);
        if(!f||f->type!=FS_FILE){ term_out(w,"open: file not found\n"); return; }
        char fp[FS_PATH_MAX]; vfs_get_path(f,fp,sizeof fp);
        if(!fassoc_open(fp)) fassoc_chooser_open(fp);
    }
    else if(!kstrcmp(cmd,"pwd")){char pp[64];term_path(term_cwd,pp);term_out(w,pp);term_out(w,"\n");}
    else if(!kstrcmp(cmd,"cat")){
        if(argc<2){term_out(w,"usage: cat <file>\n");return;}
        struct fs_node *f=argv[1][0]=='/'?vfs_resolve_path(argv[1]):vfs_find(term_cwd,argv[1]);
        if(!f){ if(!term_suggest_path(w,"cat",argv[1],false)) term_out(w,"cat: not found\n"); return;}
        if(f->type==FS_DIR){term_out(w,"cat: is a directory\n");return;}
        const char *txt=vfs_file_str(f);
        term_out(w,txt);
        if(f->size&&txt[f->size-1]!='\n') term_out(w,"\n");
    }
    else if(!kstrcmp(cmd,"mkdir")){if(argc<2)return;struct fs_node *d=vfs_mkdir(term_cwd,argv[1]);if(!d)term_out(w,"mkdir: failed\n");}
    else if(!kstrcmp(cmd,"rm")){
        if(argc<2){term_out(w,"usage: rm [-f] <path>  (-f deletes permanently; otherwise to Trash)\n");return;}
        bool force=false; int pi=1;
        if(argv[1][0]=='-'){ force=(!kstrcmp(argv[1],"-f")||!kstrcmp(argv[1],"-rf")); pi=2; }
        if(pi>=argc){term_out(w,"rm: missing path\n");return;}
        struct fs_node *f=argv[pi][0]=='/'?vfs_resolve_path(argv[pi]):vfs_find(term_cwd,argv[pi]);
        if(!f){term_out(w,"rm: not found\n");return;}
        if(!force){
            int tr=trash_put(f);
            if(tr==0){term_out(w,"rm: moved to Trash (trash restore <name>)\n");return;}
            if(tr==-6){term_out(w,"rm: Trash is full - run 'trash empty' or use rm -f\n");return;}
        }
        if(vfs_delete(f)!=0) term_out(w,"rm: failed\n");
    }
    else if(!kstrcmp(cmd,"fsck")||!kstrcmp(cmd,"trash")||!kstrcmp(cmd,"backup")||!kstrcmp(cmd,"restore")||
            !kstrcmp(cmd,"config")||!kstrcmp(cmd,"recovery")){
        g_rec_w=w; recovery_command(argc,argv,rec_term_out);
    }
    else if(!kstrcmp(cmd,"touch")){
        if(argc<2)return; struct fs_node *f=vfs_mkfile(term_cwd,argv[1]); if(!f) term_out(w,"touch: failed\n");
    }
    else if(!kstrcmp(cmd,"echo")){
        for(int i=1;i<argc;i++){term_out(w,argv[i]);if(i<argc-1)term_out(w," ");}term_out(w,"\n");
    }
    else if(!kstrcmp(cmd,"ps")){
        term_out(w,"  PID  STATE    NAME\n");
        for(u32 i=0;i<MAX_TASKS;i++){
            task_t *t=task_get(i+1); if(!t||t->state==TASK_DEAD) continue;
            char line[48]; char n[8]; kstrcpy(line,"  "); kutoa(t->id,n,10); kstrcat(line,n);
            while(kstrlen(line)<7) kstrcat(line," ");
            const char *st[]={"UNUSED","READY","RUN","BLOCK","SLEEP","ZOMBIE","DEAD"};
            kstrcat(line,t->state<=TASK_DEAD?st[t->state]:"?");
            while(kstrlen(line)<16) kstrcat(line," ");
            kstrcat(line,t->name); kstrcat(line,"\n");
            term_out(w,line);
        }
    }
    else if(!kstrcmp(cmd,"carepkg")||!kstrcmp(cmd,"pkg")){ 
        if(argc<2){term_out(w,"usage: carepkg <cmd> [pkg]\n");return;}
        carepkg_run(argv[1],argc>=3?argv[2]:"");
    }
    else if(!kstrcmp(cmd,"whoami")){ term_out(w,user_current_name()); term_out(w,"\n"); }
    else if(!kstrcmp(cmd,"ifconfig")){
        if(net_is_up()){
            u32 ip=net_get_ip(); char b[4][5];
            kutoa((ip>>24)&0xff,b[0],10); kutoa((ip>>16)&0xff,b[1],10);
            kutoa((ip>>8)&0xff,b[2],10); kutoa(ip&0xff,b[3],10);
            term_out(w,"eth0: "); term_out(w,b[0]); term_out(w,".");
            term_out(w,b[1]); term_out(w,"."); term_out(w,b[2]);
            term_out(w,"."); term_out(w,b[3]); term_out(w,"\n");
        } else term_out(w,"eth0: down\nlo: 127.0.0.1\n");
    }
    else if(!kstrcmp(cmd,"uname"))  term_out(w,CAREOS_NAME " (" CAREOS_VERSION ", " CAREOS_CODENAME ") " CAREOS_ARCH "\n");
    else if(!kstrcmp(cmd,"date")){
        rtc_time_t t; rtc_read(&t); char b[8];
        kutoa(t.year,b,10); term_out(w,b); term_out(w,"-");
        kutoa(t.month,b,10); if(t.month<10) term_out(w,"0"); term_out(w,b); term_out(w,"-");
        kutoa(t.day,b,10); if(t.day<10) term_out(w,"0"); term_out(w,b); term_out(w," ");
        kutoa(t.hour,b,10); if(t.hour<10) term_out(w,"0"); term_out(w,b); term_out(w,":");
        kutoa(t.minute,b,10); if(t.minute<10) term_out(w,"0"); term_out(w,b); term_out(w,"\n");
    }
    else if(!kstrcmp(cmd,"free")){
        char b[12]; term_out(w,"     total    used    free\nMem: ");
        kutoa((u32)(kheap_size()/1024),b,10); term_out(w,b); term_out(w,"K  ");
        kutoa(kmem_used()/1024,b,10); term_out(w,b); term_out(w,"K  ");
        kutoa(kmem_free_bytes()/1024,b,10); term_out(w,b); term_out(w,"K\n");
        term_out(w,"Peak: "); kutoa(kmem_peak()/1024,b,10); term_out(w,b);
        term_out(w,"K  largest free block: ");
        kutoa(kmem_largest_free()/1024,b,10); term_out(w,b); term_out(w,"K\n");
    }
    else if(!kstrcmp(cmd,"res")){
        char b[512]; res_status_text(b,sizeof(b)); term_out(w,b);
    }
    else if(!kstrcmp(cmd,"uptime")){
        u32 sec = timer_ms() / 1000;
        char b[12];
        term_out(w,"Uptime: "); kutoa(sec,b,10); term_out(w,b); term_out(w," seconds\n");
    }
    else if(!kstrcmp(cmd,"sysinfo")){
        if(argc>1 && !kstrcmp(argv[1],"--version")){
            term_out(w,CAREOS_NAME " (" CAREOS_VERSION ", " CAREOS_CODENAME ") " CAREOS_ARCH "\n");
        } else if(argc>1 && !kstrcmp(argv[1],"--cpu")){
            term_out(w,"CPU: Generic x86\n");
        } else if(argc>1 && !kstrcmp(argv[1],"--mem")){
            char b[12]; term_out(w,"Memory Free: ");
            kutoa(kmem_free_bytes()/1024,b,10); term_out(w,b); term_out(w,"K\n");
        } else {
            term_out(w,"usage: sysinfo [--version|--cpu|--mem]\n");
        }
    }
    else if(!kstrcmp(cmd,"network")){
        if(argc>1 && !kstrcmp(argv[1],"--status")){
            static const char *const HOW[]={"no adapter","no cable or no link","asking for an address","address from DHCP","no DHCP answer, default address","set by hand"};
            net_status_t n; net_status(&n);
            char b[24];
            term_out(w,net_is_up()?"Network is UP: ":"Network is DOWN: "); term_out(w,HOW[n.how]); term_out(w,"\n");
            if(n.ip){
                term_ip_to_str(n.ip,b);      term_out(w,"address "); term_out(w,b);
                term_ip_to_str(n.gateway,b); term_out(w,"  gateway "); term_out(w,b);
                term_ip_to_str(n.dns,b);     term_out(w,"  dns "); term_out(w,b); term_out(w,"\n");
            }
            if(n.how==NET_DHCP){ kutoa(n.left_s,b,10); term_out(w,"lease: "); term_out(w,b); term_out(w," s left\n"); }
        } else if(argc>1 && !kstrcmp(argv[1],"--ip")){
            if(net_is_up()){
                char ip[24]; term_ip_to_str(net_get_ip(),ip);
                term_out(w,"IP: "); term_out(w,ip); term_out(w,"\n");
            } else {
                term_out(w,"Not connected.\n");
            }
        } else {
            term_out(w,"usage: network [--status|--ip]\n");
        }
    }
    else if(!kstrcmp(cmd,"dmesg") || !kstrcmp(cmd,"logview")){
        /* centralized log (kernel/klog.c): levels, tags, filters, crash reports */
        term_out(w, klog_command(argc, argv));
    }
    else if(!kstrcmp(cmd,"settings")){
        const careos_settings_t *cfg=settings_get();
        if(argc<2 || !kstrcmp(argv[1],"show")){
            char n[12];
            term_out(w,"theme="); kutoa(cfg->theme,n,10); term_out(w,n);
            term_out(w," mouse="); kutoa(cfg->mouse_sensitivity,n,10); term_out(w,n); term_out(w,"%\n");
            term_out(w,"boot_fast="); term_out(w,cfg->boot_fast?"1":"0");
            term_out(w," clock24="); term_out(w,cfg->clock_24h?"1":"0");
            term_out(w," wallpaper="); kutoa(cfg->wallpaper,n,10); term_out(w,n); term_out(w,"\n");
            return;
        }
        if(!kstrcmp(argv[1],"set")){
            if(argc<4){ term_out(w,"usage: settings set <theme|mouse|boot_fast|clock24|wallpaper|dns> <value>\n"); return; }
            if(!kstrcmp(argv[2],"theme")) settings_set_theme((u32)katoi(argv[3]));
            else if(!kstrcmp(argv[2],"mouse")) settings_set_mouse_sensitivity((u32)katoi(argv[3]));
            else if(!kstrcmp(argv[2],"boot_fast")) settings_set_boot_fast(!kstrcmp(argv[3],"1")||!kstrcmp(argv[3],"on")||!kstrcmp(argv[3],"true"));
            else if(!kstrcmp(argv[2],"clock24")) settings_set_clock_24h(!kstrcmp(argv[3],"1")||!kstrcmp(argv[3],"on")||!kstrcmp(argv[3],"true"));
            else if(!kstrcmp(argv[2],"wallpaper")) { void wallpics_none(void); wallpics_none(); settings_set_wallpaper((u32)katoi(argv[3])); }
            else if(!kstrcmp(argv[2],"dns")){
                u32 dns=0;
                if(term_parse_ipv4(argv[3],&dns)!=0){ term_out(w,"settings: invalid IPv4\n"); return; }
                net_set_dns_server(dns);
            } else { term_out(w,"settings: unknown key\n"); return; }
            term_out(w,"settings saved\n");
            return;
        }
        term_out(w,"usage: settings [show|set]\n");
    }
    else if(!kstrcmp(cmd,"wifi")){
        if(argc<2){ term_out(w,"usage: wifi <scan|status|connect|disconnect>\n"); return; }
        if(!kstrcmp(argv[1],"scan")){
            term_out(w,"CareHome-5G  WPA2  92%\nOfficeMesh  WPA2  81%\nCoffeeShopGuest  Open 58%\n");
            return;
        }
        if(!kstrcmp(argv[1],"status")){
            const careos_settings_t *cfg=settings_get();
            term_out(w,"wifi: "); term_out(w,cfg->wifi_connected?"connected":"disconnected");
            if(cfg->wifi_ssid[0]){ term_out(w," ssid="); term_out(w,cfg->wifi_ssid); }
            term_out(w,"\n");
            if(net_is_up()){
                char ip[24]; term_ip_to_str(net_get_ip(),ip);
                term_out(w,"ip: "); term_out(w,ip); term_out(w,"\n");
            }
            return;
        }
        if(!kstrcmp(argv[1],"connect")){
            if(argc<3){ term_out(w,"usage: wifi connect <ssid> [password]\n"); return; }
            const char *pw=(argc>=4)?argv[3]:"";
            settings_set_wifi_profile(argv[2],pw,true);
            if(!net_trylock()){ term_out(w,"network busy (page loading) - try again\n"); return; }
            int rc=net_dhcp_renew(); net_unlock();
            if(rc==0){ term_out(w,"wifi profile saved; asking for an address\n"); }
            else term_out(w,"wifi profile saved; no link now\n");
            return;
        }
        if(!kstrcmp(argv[1],"disconnect")){
            settings_set_wifi_profile("","",false);
            net_set_ip((127u<<24)|(0u<<16)|(0u<<8)|1u,(255u<<24)|(0u<<16)|(0u<<8)|0u,0);
            net_set_dns_server(0);
            term_out(w,"wifi disconnected\n");
            return;
        }
        term_out(w,"wifi: unknown action\n");
    }
    else if(!kstrcmp(cmd,"usb")){
        char nb[16];
        if(!usb_available()){ term_out(w,"no xHCI controller\n"); return; }
        term_out(w,"xHCI up, devices: "); kutoa(usb_device_count(),nb,10); term_out(w,nb); term_out(w,"\n");
        if(usbstor_present()){
            term_out(w,"storage: "); term_out(w,usbstor_model()); term_out(w,", sectors: ");
            kutoa(usbstor_sectors(),nb,10); term_out(w,nb); term_out(w,"\n");
        }
    }
    else if(!kstrcmp(cmd,"play")||!kstrcmp(cmd,"volume")||!kstrcmp(cmd,"audio")){
        char aout[768]; extern bool audio_term_cmd(int,char**,struct fs_node*,char*,u32);
        if(audio_term_cmd(argc,argv,term_cwd,aout,sizeof aout)&&aout[0]) term_out(w,aout);
    }
    else if(!kstrcmp(cmd,"care")){
        argc=linux_split_args(whole, argv, 8);           /* a name in quotes may have spaces */
        if(argc<2){term_out(w,"usage: care <file.cl>\n");return;}
        struct fs_node *f=argv[1][0]=='/'?vfs_resolve_path(argv[1]):vfs_find(term_cwd,argv[1]);
        if(!f||f->type!=FS_FILE){ if(!term_suggest_path(w,"care",argv[1],false)) term_out(w,"care: file not found\n"); return;}
        char outbuf[2048];
        if(care_lang_exec_buf(vfs_file_str(f),f->size,outbuf,sizeof(outbuf))!=0)
            term_out(w,"care: script error\n");
        else if(outbuf[0]) term_out(w,outbuf);
    }
    else if(!kstrcmp(cmd,"help")){
        /* The card grid is drawn from the command table (term_cmds.c). */
        char head[3] = { TERM_MARK, 'H', '\0' };
        term_raw(w, head); term_raw(w, "\n");
        term_out(w,"More: theme list, opacity <0-100>, sysinfo --cpu, perf on|off.\n");
        term_out(w,"Tab completes commands and paths; Ctrl+T cycles themes.\n");
    }
    else if(!kstrcmp(cmd,"ping")){
        if(argc<2){term_out(w,"usage: ping <host>\n");return;}
        if(!net_trylock()){ term_out(w,"network busy (page loading) - try again\n"); return; }
        term_out(w,"PING "); term_out(w,argv[1]); term_out(w,"\n");
        for(int i=0;i<3;i++){
            icmp_ping(net_get_ip(),i); timer_wait(200);
            term_out(w,"64 bytes: icmp_seq="); char n[4]; kutoa((u32)i,n,10);
            term_out(w,n); term_out(w," time=~1ms\n");
        }
        net_unlock();
    }
    else if(!kstrcmp(cmd,"curl")){
        if(argc<2){term_out(w,"usage: curl <url>\n");return;}
        if(!net_trylock()){ term_out(w,"network busy (page loading) - try again\n"); return; }
        term_out(w,"Fetching...\n");
        char resp[1024]; int n=http_get("example.com",80,"/",resp,sizeof(resp));
        net_unlock();
        if(n>0){term_out(w,resp);}else term_out(w,"Failed.\n");
    }
    else if(!kstrcmp(cmd,"canvas")){         /* the spatial desktop, until it has its own controls */
        const char *a = argc >= 2 ? argv[1] : "";
        const camera_t *c = canvas_camera();
        char b[96];
        if(!kstrcmp(a,"on") || !kstrcmp(a,"off")) {
            shellprefs_set_spatial(a[1] == 'n');   /* kept, as the Settings switch keeps it */
            term_out(w, canvas_on() ? "canvas on\n" : "canvas off\n");
        } else if(!kstrcmp(a,"demo")) {
            int n = argc >= 3 ? katoi(argv[2]) : 12;
            n = (int)canvas_demo(n > 0 ? (u32)n : 0u);
            canvas_fit();
            ksprintf(b, "opened %d windows\n", n); term_out(w, b);
        } else if(!canvas_on()) {
            term_out(w, "usage: canvas on|off|demo [n]|fit|here|zoom <percent>|look <x> <y>\n");
        } else if(!kstrcmp(a,"fit"))  canvas_fit();
        else if(!kstrcmp(a,"here")) canvas_show(w);
        else if(!kstrcmp(a,"zoom") && argc >= 3) {
            int pct = katoi(argv[2]);
            canvas_look(c->x, c->y, (u32)(pct < 1 ? 1 : pct > 400 ? 400 : pct) * CAMERA_ONE / 100u);
        } else if(!kstrcmp(a,"look") && argc >= 4)
            canvas_look((i64)katoi(argv[2]) * 65536, (i64)katoi(argv[3]) * 65536, c->zoom);
        else {
            ksprintf(b, "looking at %d, %d   zoom %d%%\n", (int)(c->x >> 16), (int)(c->y >> 16), (int)(c->zoom * 100u / CAMERA_ONE));
            term_out(w, b);
        }
    }
    else if(!kstrcmp(cmd,"look")) cmd_look(w, argc, argv);
    else if(!kstrcmp(cmd,"widget") || !kstrcmp(cmd,"widgets")) cmd_widget(w, argc, argv);
    else if(!kstrcmp(cmd,"perf")){
        if(argc >= 2 && !kstrcmp(argv[1], "on")) {
            perf_hud_set(true);
            term_out(w, "perf HUD on (Ctrl+Alt+P toggles)\n");
        } else if(argc >= 2 && !kstrcmp(argv[1], "off")) {
            perf_hud_set(false);
            term_out(w, "perf HUD off\n");
        } else if(argc >= 2 && !kstrcmp(argv[1], "bench")) {
            term_out(w, "running 10 s benchmark... result in notification and on serial\n");
            perf_bench_start(argc >= 3 ? argv[2] : NULL);
        } else {
            term_out(w, "usage: perf on|off|bench [url]\n");
        }
    }
    else if (linux_program_there(cmd)) {                  /* a program of the Linux disk needs no word before it */
        char *av[17]; int ac = linux_split_args(whole, av, 16); av[ac] = NULL;
        term_linux(w, ac, av, false, false);
    }
    else {
        const char *s = term_suggest_cmd(cmd);
        if (s) {
            char run[256]; kstrcpy(run, s);
            for (int i = 1; i < argc; i++) {
                if (kstrlen(run) + kstrlen(argv[i]) + 2 >= sizeof run) break;
                kstrcat(run, " "); kstrcat(run, argv[i]);
            }
            term_emit_suggest(w, 'c', cmd, run, run);
        } else {
            term_out(w,cmd); term_out(w,": command not found\n");
        }
        pip_event(PE_CONFUSED);              /* Pip: unknown command */
    }
}

/* -- Session --------------------------------------------------------------- */
static void term_init_impl(window_t *w){
    win_clear(w); term_cwd=term_default_home();
    term_invalidate(w);
    w->cursor_pos=0; s_hist_idx=s_hist_count;
    const char *nm = user_current_name();
    user_profile_t prof;
    if (user_profile_get(nm, &prof) && prof.display_name[0]) nm = prof.display_name;
    char head[3] = { TERM_MARK, 'W', '\0' };
    term_raw(w, head); term_out(w, nm); term_raw(w, "\n\n");
}

/* Run one command line as if typed: echo it as a prompt line, execute, then
 * leave one blank row before the next prompt. */
static void term_submit(window_t *w, const char *line_in) {
    char line[256]; kstrncpy(line, line_in, 255); line[255] = '\0';
    term_state_t *st = term_st(w);
    term_emit_prompt(w, line);
    term_hist_push(line);
    s_hist_idx = s_hist_count; s_hist_draft[0] = '\0';
    if (st) { st->sugg[0] = '\0'; st->comp_open = false; }
    if (line[0]) {
        term_exec(w, line);
        if (!term_job(w)) {
            if (w->text_len && w->text_buf[w->text_len - 1] != '\n') term_raw(w, "\n");
            if (w->text_len) term_raw(w, "\n");
        }
    }
    w->input_len = 0; w->input_buf[0] = '\0'; w->cursor_pos = 0;
    if (st) st->follow = true;
}

/* Run a command in this terminal as if it was typed (Files: Run in Terminal). */
static void term_run_impl(window_t *w, const char *cmd) {
    term_job_t *t = term_job(w);                         /* one is running: after it */
    if (!t) term_submit(w, cmd);
    else if (t->n_next < 4) { kstrncpy(t->next[t->n_next], cmd, 255); t->next[t->n_next++][255] = '\0'; }
}

/* Field idx (0-based) of a rich line's TERM_SEP-separated payload. */
static void term_field(const char *s, u32 len, u32 idx, char *out, u32 cap) {
    u32 f = 0, n = 0;
    for (u32 i = 0; i < len; i++) {
        if (s[i] == TERM_SEP) { if (f == idx) break; f++; continue; }
        if (f == idx && n + 1 < cap) out[n++] = s[i];
    }
    out[n] = '\0';
}

/* -- Completion ------------------------------------------------------------ */
static bool term_is_path_cmd(const char *in) {
    static const char *const cmds[] = { "cd ", "ls ", "cat ", "rm ", "care " };
    for (u32 i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
        if (!kstrncmp(in, cmds[i], kstrlen(cmds[i]))) return true;
    return false;
}

static void term_complete(window_t *w) {
    term_state_t *st = term_st(w);
    if (!st) return;
    if (st->comp_open && st->comp_n) { st->comp_sel = (st->comp_sel + 1) % st->comp_n; return; }
    char in[256]; kstrncpy(in, w->input_buf, 255); in[255] = '\0';
    u32 n = 0;
    i32 sp = -1;
    for (i32 i = 0; in[i]; i++) if (in[i] == ' ') sp = i;
    if (sp >= 0 && term_is_path_cmd(in)) {
        const char *tok = in + sp + 1;
        i32 slash = -1;
        for (i32 i = 0; tok[i]; i++) if (tok[i] == '/') slash = i;
        char dirpart[96] = "", base[64];
        if (slash >= 0) { kstrncpy(dirpart, tok, (u32)slash + 1); dirpart[slash + 1] = '\0'; }
        kstrncpy(base, tok + slash + 1, 63); base[63] = '\0';
        char dpath[128];
        if (dirpart[0] == '/') kstrcpy(dpath, dirpart);
        else { term_path(term_cwd, dpath); if (kstrcmp(dpath, "/")) kstrcat(dpath, "/"); kstrcat(dpath, dirpart); }
        u32 dl = (u32)kstrlen(dpath);
        if (dl > 1 && dpath[dl - 1] == '/') dpath[dl - 1] = '\0';
        struct fs_node *d = vfs_resolve_path(dpath);
        u32 bl = (u32)kstrlen(base);
        if (d && d->type == FS_DIR) {
            for (u32 i = 0; i < d->child_count && n < TERM_COMP_MAX; i++) {
                struct fs_node *c = d->children[i];
                if (kstrncmp(c->name, base, bl)) continue;
                if (c->name[0] == '.' && base[0] != '.') continue;
                char *t = st->comp_text[n];
                u32 pre = (u32)(tok - in);
                if (pre > 60) pre = 60;
                kstrncpy(t, in, pre); t[pre] = '\0';
                kstrcat(t, dirpart);
                u32 tl = (u32)kstrlen(t);
                kstrncpy(t + tl, c->name, 94 - tl); t[94] = '\0';
                if (c->type == FS_DIR) kstrcat(t, "/");
                st->comp[n].text = t;
                st->comp[n].hint = c->type == FS_DIR ? "folder" : "file";
                n++;
            }
        }
    } else {
        u32 idx[TERM_COMP_MAX];
        u32 total = term_comp_match(in, TERM_COMPS, TERM_COMP_COUNT, idx, TERM_COMP_MAX);
        n = total < TERM_COMP_MAX ? total : TERM_COMP_MAX;
        for (u32 i = 0; i < n; i++) {
            kstrncpy(st->comp_text[i], TERM_COMPS[idx[i]].text, 95); st->comp_text[i][95] = '\0';
            st->comp[i].text = st->comp_text[i];
            st->comp[i].hint = TERM_COMPS[idx[i]].hint;
        }
    }
    if (n == 0) return;
    if (n == 1) { term_set_input(w, st->comp_text[0]); return; }
    u32 all[TERM_COMP_MAX];
    for (u32 i = 0; i < n; i++) all[i] = i;
    u32 common = term_comp_common(st->comp, all, n);
    if (common > (u32)kstrlen(in) && common < 256) {
        char pre[256]; kstrncpy(pre, st->comp_text[0], common); pre[common] = '\0';
        term_set_input(w, pre);
    }
    st->comp_n = n; st->comp_sel = 0; st->comp_open = true;
}

static void term_comp_accept(window_t *w, term_state_t *st) {
    if (st->comp_sel < st->comp_n) term_set_input(w, st->comp_text[st->comp_sel]);
    st->comp_open = false;
}

/* -- Drawing --------------------------------------------------------------- */
static i32 term_pill(const term_metrics_t *m, i32 x, i32 y, const char *s, u32 bg, u32 ink, font_weight_t wt) {
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 tw = gfx_str_role_width(s, FONT_ROLE_MONO, TERM_SLOT, wt);
    gfx_rect_rounded(x, y, tw + 16 * sc, m->mono_lh, 6 * sc, bg);
    gfx_str_role(x + 8 * sc, y, s, ink, FONT_ROLE_MONO, TERM_SLOT, wt);
    return tw + 16 * sc;
}

/* User and cwd pills on the row at y; returns where the command starts. */
/* What Terminal fills its window with: the canvas turns it into glass. */
u32 app_terminal_ground(void) { return term_pal().bg; }

static i32 term_draw_pills(const term_metrics_t *m, const term_pal_t *p, i32 y,
                           const char *user, const char *cwd) {
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 py = y + (m->lh - m->mono_lh) / 2, x = m->text_x;
    x += term_pill(m, x, py, user, p->pill_u, p->pill_u_ink, FONT_W_BOLD) + 8 * sc;
    x += term_pill(m, x, py, cwd, p->pill_c, p->pill_c_ink, FONT_W_REGULAR) + 8 * sc;
    return x;
}

/* Draw s from *x if it fits before limit (else as much as fits, then stop). */
static void term_seg(i32 *x, i32 limit, i32 y, const char *s, u32 col, font_role_t role, u32 slot, font_weight_t wt) {
    if (*x >= limit) return;
    i32 tw = gfx_str_role_width(s, role, slot, wt);
    if (*x + tw <= limit) { gfx_str_role(*x, y, s, col, role, slot, wt); *x += tw; return; }
    gfx_str_role_fit(*x, y, limit - *x, s, col, role, slot, wt);
    *x = limit;
}

static void term_draw_help(const term_metrics_t *m, const term_pal_t *p, i32 y) {
    i32 cw, rh[TG_COUNT], nr;
    term_help_layout(m->text_w, &cw, rh, &nr);
    i32 cols = term_help_cols(m->text_w), yy = y + 6;
    i32 title_h = gfx_role_line_h(FONT_ROLE_UI, 1);
    u32 cmd_col = ui_mix(p->card, p->text, 215);
    for (i32 r = 0; r < nr; r++) {
        for (i32 c = 0; c < cols; c++) {
            u32 g = (u32)(r * cols + c);
            if (g >= TG_COUNT) break;
            i32 x = m->text_x + c * (cw + HELP_GAP);
            gfx_rect_rounded(x, yy, cw, rh[r], TK_R(14), p->card);
            gfx_str_role_fit(x + 14, yy + 12, cw - 28, term_group_name(g), term_group_col(g, p->light),
                             FONT_ROLE_UI, 1, FONT_W_BOLD);
            char line[160]; term_help_line(g, line, sizeof line);
            gfx_str_role_wrap(x + 14, yy + 12 + title_h + 4, cw - 28, line, cmd_col,
                              FONT_ROLE_MONO, 1, FONT_W_REGULAR, 2);
        }
        yy += rh[r] + HELP_GAP;
    }
}

static void term_draw_suggest(term_state_t *st, const term_metrics_t *m, const term_pal_t *p,
                              const char *s, u32 len, u32 off, i32 y) {
    char typed[64], disp[96];
    char kind = len > 2 ? s[2] : 'c';
    term_field(s + 3, len > 3 ? len - 3 : 0, 0, typed, sizeof typed);
    term_field(s + 3, len > 3 ? len - 3 : 0, 1, disp, sizeof disp);
    const u32 red = CD_TERM_STOP;
    i32 cx = m->text_x, cy = y + 4, cw = m->text_w, ch = SUGG_ROWS * m->lh - 8;
    if (ch < 36) ch = 36;
    gfx_rect_rounded(cx, cy, cw, ch, TK_R(12), ui_mix(p->bg, red, p->light ? 34 : 26));
    gfx_rect_rounded_outline(cx, cy, cw, ch, TK_R(12), ui_mix(p->bg, red, 77));
    u32 icol = p->light ? CD_TERM_ERR_L : CD_TERM_ERR_D;
    i32 icx = cx + 14 + 9, icy = cy + ch / 2;
    gfx_circle(icx, icy, 8, icol);
    gfx_rect(icx - 1, icy - 5, 2, 6, icol);
    gfx_rect(icx - 1, icy + 3, 2, 2, icol);
    /* Run it */
    const char *lbl = "Run it";
    i32 bw = gfx_str_role_width(lbl, FONT_ROLE_UI, 1, FONT_W_BOLD) + 24, bh = 28;
    i32 bx = cx + cw - 8 - bw, by = cy + (ch - bh) / 2;
    gfx_rect_rounded(bx, by, bw, bh, TK_R(9), CD_CARE);
    gfx_str_role(bx + 12, gfx_role_label_y(by, bh, FONT_ROLE_UI, 1, FONT_W_REGULAR), lbl,
                 CD_CARE_INK, FONT_ROLE_UI, 1, FONT_W_BOLD);
    if (st->run_n < TERM_RUN_MAX) {
        st->run_r[st->run_n] = rect_make(bx, by, bw, bh);
        st->run_off[st->run_n] = off;
        st->run_n++;
    }
    /* Message */
    i32 x = icx + 9 + 10, limit = bx - 10;
    i32 uy = gfx_role_label_y(cy, ch, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    i32 my = gfx_role_label_y(cy, ch, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    u32 accent = p->light ? CD_TERM_WARM_L : CD_TERM_WARM_D;
    if (kind == 'f') term_seg(&x, limit, uy, "Can't find ", p->text, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    term_seg(&x, limit, my, typed, p->text, FONT_ROLE_MONO, 1, FONT_W_BOLD);
    term_seg(&x, limit, uy, kind == 'f' ? " here. Did you mean " : " isn't a command. Did you mean ",
             p->text, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    term_seg(&x, limit, my, disp, accent, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    term_seg(&x, limit, uy, "?", p->text, FONT_ROLE_UI, 1, FONT_W_REGULAR);
}

/* A rich line whose block starts at row top y. */
static void term_draw_rich(window_t *w, term_state_t *st, const term_metrics_t *m,
                           const term_pal_t *p, const term_vline_t *vl, i32 y) {
    const char *s = w->text_buf + vl->off;
    u32 len = vl->len;
    i32 ty = y + (m->lh - m->mono_lh) / 2;
    switch (s[1]) {
    case 'P': {
        char user[48], cwd[64], cmd[256];
        term_field(s + 2, len - 2, 0, user, sizeof user);
        term_field(s + 2, len - 2, 1, cwd, sizeof cwd);
        term_field(s + 2, len - 2, 2, cmd, sizeof cmd);
        i32 x = term_draw_pills(m, p, y, user, cwd);
        term_seg(&x, m->text_x + m->text_w, ty, cmd, p->text, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        break;
    }
    case 'W': {
        char name[48]; term_field(s + 2, len - 2, 0, name, sizeof name);
        i32 x = m->text_x, lim = m->text_x + m->text_w;
        term_seg(&x, lim, ty, "Welcome back, ", p->dim, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        term_seg(&x, lim, ty, name, p->dim, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        term_seg(&x, lim, ty, ". " CAREOS_NAME " - Type ", p->dim, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        term_seg(&x, lim, ty, "help", p->light ? CD_TERM_WARM_L : CD_TERM_WARM_D,
                 FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        term_seg(&x, lim, ty, " to see what I can do.", p->dim, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        break;
    }
    case 'H': term_draw_help(m, p, y); break;
    case 'D': term_draw_suggest(st, m, p, s, len, vl->off, y); break;
    default: break;
    }
}

/* Colour-scheme menu geometry (shared by draw and click). */
#define TMENU_W   232
#define TMENU_IH  34
static rect_t term_menu_rect(window_t *w, const term_state_t *st) {
    rect_t cr = wm_client_rect(w);
    i32 h = (i32)TERM_THEME_COUNT * TMENU_IH + 12;
    i32 x = st->menu_btn.x + st->menu_btn.w - TMENU_W;
    if (x + TMENU_W > cr.x + cr.w - 8) x = cr.x + cr.w - 8 - TMENU_W;
    if (x < cr.x + 8) x = cr.x + 8;
    return rect_make(x, cr.y + 6, TMENU_W, h);
}

static void term_swatches(i32 x, i32 y, const term_theme_t *t) {
    gfx_rect_rounded(x, y, 10, 10, 3, t->cursor);
    gfx_rect_rounded(x + 13, y, 10, 10, 3, t->prompt);
    gfx_rect_rounded(x + 26, y, 10, 10, 3, t->border);
}

static void term_draw_menu(window_t *w, term_state_t *st) {
    rect_t r = term_menu_rect(w, st);
    gfx_shadow_soft(r.x, r.y, r.w, r.h, 14);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(14), g_theme->raised);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R(14), ui_mix(g_theme->raised, g_theme->ink, 30));
    i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1);
    for (u32 i = 0; i < TERM_THEME_COUNT; i++) {
        i32 iy = r.y + 6 + (i32)i * TMENU_IH;
        if (i == g_term_theme_idx)
            gfx_rect_rounded(r.x + 6, iy, r.w - 12, TMENU_IH, TK_R(9), ui_mix(g_theme->raised, g_theme->ink, 26));
        term_swatches(r.x + 16, iy + (TMENU_IH - 10) / 2, &g_term_themes[i]);
        gfx_str_role(r.x + 62, iy + (TMENU_IH - lh) / 2, g_term_themes[i].name, g_theme->ink,
                     FONT_ROLE_UI, 1, i == g_term_theme_idx ? FONT_W_BOLD : FONT_W_REGULAR);
        if (i == g_term_theme_idx) ui_glyph(UI_GLYPH_CHECK, r.x + r.w - 32, iy + (TMENU_IH - 16) / 2, 16, g_theme->care);
    }
}

static void term_draw_popover(term_state_t *st, const term_metrics_t *m, const term_pal_t *p,
                              rect_t cr, i32 x, i32 live_y) {
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 ih = 30 * sc, pw = 320 * sc, ph = (i32)st->comp_n * ih + 12 * sc;
    i32 px = x - 12 * sc, py = live_y + m->lh + 4 * sc;
    if (px + pw > cr.x + cr.w - 8) px = cr.x + cr.w - 8 - pw;
    if (px < cr.x + 8) px = cr.x + 8;
    if (py + ph > cr.y + cr.h - m->status_h - 4) py = live_y - ph - 4 * sc;
    gfx_shadow_soft(px, py, pw, ph, 14);
    gfx_rect_rounded(px, py, pw, ph, 14 * sc, p->pop);
    gfx_rect_rounded_outline(px, py, pw, ph, 14 * sc, ui_mix(p->pop, p->text, 30));
    i32 mlh = gfx_role_line_h(FONT_ROLE_MONO, 1), ulh = gfx_role_line_h(FONT_ROLE_UI, 0);
    for (u32 i = 0; i < st->comp_n; i++) {
        i32 iy = py + 6 * sc + (i32)i * ih;
        if (i == st->comp_sel) gfx_rect_rounded(px + 6 * sc, iy, pw - 12 * sc, ih, 9 * sc, p->pop_sel);
        const char *hint = i == st->comp_sel ? "Enter" : st->comp[i].hint;
        i32 hw = gfx_str_role_width(hint, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(px + pw - 16 * sc - hw, iy + (ih - ulh) / 2, hint, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role_fit(px + 16 * sc, iy + (ih - mlh) / 2, pw - 40 * sc - hw, st->comp[i].text,
                         i == st->comp_sel ? p->text : ui_mix(p->pop, p->text, 215), FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    }
}

/* -- Selection ------------------------------------------------------------ */
static bool term_sel(window_t *w, term_state_t *st, u32 *a, u32 *b) {
    if (!st || !st->sel_on) return false;
    if (st->sel_seen_len != w->text_len) { st->sel_on = false; return false; }
    u32 x = st->sel_anchor, y = st->sel_caret;
    if (x > w->text_len) x = w->text_len;
    if (y > w->text_len) y = w->text_len;
    *a = x < y ? x : y; *b = x < y ? y : x;
    return *b > *a;
}

/* The scrollback offset under (x, y). Rich rows (cards, help) count as
 * their start; the live prompt row and below as the end. */
static u32 term_pos_at(window_t *w, term_state_t *st, i32 x, i32 y) {
    term_metrics_t m = term_metrics(w);
    i32 row = (y - m.text_y) / m.lh;
    if (y < m.text_y) row = -1;
    i32 li_i = (i32)w->scroll + row;
    if (li_i < 0) li_i = 0;
    u32 li = (u32)li_i;
    if (li >= st->n) return w->text_len;
    while (li > 0 && st->lines[li].len == TERM_VL_CONT) li--;
    const term_vline_t *vl = &st->lines[li];
    if (vl->len >= 2 && w->text_buf[vl->off] == TERM_MARK) return vl->off;
    if (vl->len == TERM_VL_CONT) return vl->off;
    i32 cw = term_char_w('M'); if (cw < 1) cw = 1;
    i32 col = (x - m.text_x + cw / 2) / cw;
    if (col < 0) col = 0;
    return vl->off + ((u32)col < vl->len ? (u32)col : vl->len);
}

/* Copy the selection; markers of rich lines are left out. */
static bool term_copy_sel(window_t *w, term_state_t *st) {
    u32 a, b;
    if (!term_sel(w, st, &a, &b)) return false;
    u32 n = b - a; if (n > CLIP_TEXT_MAX) n = CLIP_TEXT_MAX;
    char *tmp = (char *)kmalloc(n + 1);
    if (!tmp) return false;
    /* Plain text as it is; a prompt line as "user:~$ command"; other
     * rich lines (cards) as their fields with spaces between. */
    u32 o = 0, field = 0;
    char kind = 0;
    for (u32 i = a; i < a + n && o < n; i++) {
        char c = w->text_buf[i];
        bool sol = i == 0 || w->text_buf[i - 1] == '\n';
        if (sol) { kind = 0; field = 0; }
        if (sol && c == TERM_MARK) { kind = i + 1 < w->text_len ? w->text_buf[i + 1] : '?'; i++; continue; }
        if (kind && c == TERM_SEP) {
            const char *sep = kind == 'P' ? (field == 0 ? ":" : "$ ") : " ";
            for (; *sep && o < n; sep++) tmp[o++] = *sep;
            field++;
            continue;
        }
        if (c == '\n' || c == '\t' || ((u8)c >= 32 && (u8)c < 127)) tmp[o++] = c;
    }
    clip_set_source(APP_TERMINAL);
    clip_set_text(tmp, o, false);
    clip_set_source(APP_NONE);
    kfree(tmp);
    return true;
}

static void term_draw_impl(window_t *w){
    rect_t cr = wm_client_rect(w);
    term_pal_t p = term_pal();
    term_metrics_t m = term_metrics(w);
    i32 sc = (i32)GFX_FONT_SCALE;

    /* Body with configurable transparency (92 % by default). */
    if (g_term_opacity >= 253 || glass_on()) gfx_rect(cr.x, cr.y, cr.w, cr.h, p.bg);
    else if (g_term_opacity > 0) gfx_rect_blend(cr.x, cr.y, cr.w, cr.h, p.bg, g_term_opacity);

    term_state_t *st = term_st(w);
    if (!st) return;
    term_relayout(w, st, &m);
    u32 total = term_total_rows(w, st);
    u32 max_scroll = total > m.vis ? total - m.vis : 0;
    if (st->follow || w->scroll > max_scroll) w->scroll = max_scroll;
    if (w->scroll == max_scroll) st->follow = true;
    st->run_n = 0;

    gfx_set_clip(cr.x, m.text_y, cr.w, m.text_h);
    u32 sa = 0, sb = 0;
    bool have_sel = term_sel(w, st, &sa, &sb);
    for (u32 li = w->scroll; li < st->n && li < w->scroll + m.vis; li++) {
        i32 y = m.text_y + (i32)(li - w->scroll) * m.lh;
        const term_vline_t *vl = &st->lines[li];
        if (vl->len == TERM_VL_CONT) {
            if (li != w->scroll) continue;           /* drawn by its head */
            u32 h = li;
            while (h > 0 && st->lines[h].len == TERM_VL_CONT) h--;
            term_draw_rich(w, st, &m, &p, &st->lines[h], y - (i32)(li - h) * m.lh);
            continue;
        }
        if (vl->len >= 2 && w->text_buf[vl->off] == TERM_MARK) {
            if (have_sel && sa <= vl->off && sb > vl->off)          /* a selected card or prompt line */
                text_sel_band(m.text_x - 4, m.text_x + m.text_w, y + 1, m.lh - 2);
            term_draw_rich(w, st, &m, &p, vl, y);
            continue;
        }
        if (have_sel && sb > vl->off && sa <= vl->off + vl->len) {
            i32 cw = term_char_w('M');
            u32 c0 = sa > vl->off ? sa - vl->off : 0, c1 = (sb < vl->off + vl->len ? sb : vl->off + vl->len) - vl->off;
            i32 x1 = m.text_x + (i32)c1 * cw + (sb > vl->off + vl->len ? cw / 2 : 0);
            text_sel_band(m.text_x + (i32)c0 * cw, x1, y + (m.lh - m.mono_lh) / 2 - 1, m.mono_lh + 2);
        }
        char tmp[1024];
        u32 len = vl->len < sizeof(tmp) - 1 ? vl->len : (u32)sizeof(tmp) - 1;
        kmemcpy(tmp, w->text_buf + vl->off, len); tmp[len] = '\0';
        gfx_str_role(m.text_x, y + (m.lh - m.mono_lh) / 2, tmp, p.text, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
    }

    /* The live prompt: pills, the input (scrolled to keep the cursor in
     * view) and a block cursor. */
    u32 live = total - 1;
    i32 live_y = 0, cmd_x = 0;
    bool live_vis = live >= w->scroll && live < w->scroll + m.vis;
    if (live_vis) {
        live_y = m.text_y + (i32)(live - w->scroll) * m.lh;
        char cwd[64]; term_cwd_display(term_cwd, cwd, sizeof cwd);
        cmd_x = term_job(w) ? m.text_x : term_draw_pills(&m, &p, live_y, user_current_name(), cwd);
        i32 cw_ch = term_char_w('M');
        i32 avail = m.text_x + m.text_w - cmd_x - cw_ch;
        if (avail < cw_ch * 4) avail = cw_ch * 4;
        u32 cp = w->cursor_pos > w->input_len ? w->input_len : w->cursor_pos;
        u32 first = 0;
        while (first < cp && gfx_str_role_width_n(w->input_buf + first, cp - first, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR) > avail)
            first++;
        i32 ty = live_y + (m.lh - m.mono_lh) / 2;
        i32 cx = cmd_x + gfx_str_role_width_n(w->input_buf + first, cp - first, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        u32 phase = (timer_ms() / 10) % 100;     /* 1 s blink, eased */
        u8 ca = (u8)(phase < 50 ? 255 - phase * 3 : 105 + (phase - 50) * 3);
        if (w->focused) gfx_rect_blend(cx, ty, cw_ch, m.mono_lh, p.cursor, ca);
        else gfx_rect_rounded_outline(cx, ty, cw_ch, m.mono_lh, 2, p.cursor);
        gfx_set_clip(cmd_x, m.text_y, avail + cw_ch, m.text_h);
        gfx_str_role(cmd_x, ty, w->input_buf + first, p.text, FONT_ROLE_MONO, TERM_SLOT, FONT_W_REGULAR);
        gfx_set_clip(cr.x, m.text_y, cr.w, m.text_h);
    }
    gfx_set_clip(cr.x, cr.y, cr.w, cr.h);      /* the rest stays inside this terminal's own area */

    /* Thin rounded scrollbar while scrolled back or just after scrolling. */
    if (total > m.vis && (!st->follow || timer_ms() - st->scroll_ms < 1200)) {
        i32 th = m.text_h * (i32)m.vis / (i32)total; if (th < 24) th = 24;
        i32 ty2 = m.text_y + (i32)((i64)(m.text_h - th) * (i64)w->scroll / (i64)(max_scroll ? max_scroll : 1));
        gfx_rect_rounded_blend(cr.x + cr.w - 8 * sc, ty2, 4 * sc, th, 2 * sc, p.text, 90);
    }

    /* Status bar */
    if (m.status_h) {
        i32 sy = cr.y + cr.h - m.status_h;
        if (g_term_opacity >= 253 || glass_on()) gfx_rect(cr.x, sy, cr.w, m.status_h, p.status);
        else gfx_rect_blend(cr.x, sy, cr.w, m.status_h, p.status, g_term_opacity);
        gfx_hline(cr.x, sy, cr.w, p.line);
        i32 ty = gfx_role_label_y(sy, m.status_h, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        i32 x = cr.x + 16 * sc;
        gfx_str_role(x, ty, "CareOS shell 9.0", p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        x += gfx_str_role_width("CareOS shell 9.0", FONT_ROLE_UI, 0, FONT_W_REGULAR) + 16 * sc;
        static const char *const chips[] = { "Tab complete", "Ctrl+T theme" };
        i32 rx = cr.x + cr.w - 16 * sc;
        for (u32 i = 0; i < 2; i++) {
            i32 cw2 = gfx_str_role_width(chips[i], FONT_ROLE_UI, 0, FONT_W_REGULAR);
            if (rx - cw2 < x + 120 * sc) break;
            rx -= cw2;
            gfx_str_role(rx, ty, chips[i], p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            rx -= 16 * sc;
        }
        char path[64]; term_path(term_cwd, path);
        gfx_str_role_fit(x, ty, rx - x - 8 * sc, path, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    if (st->comp_open && live_vis && st->comp_n) term_draw_popover(st, &m, &p, cr, cmd_x, live_y);
    if (st->menu_open) term_draw_menu(w, st);
    gfx_clear_clip();
}

/* Title-bar toolbar: the session pill (one session: no tabs exist) and the
 * colour scheme, which opens the theme menu. */
static bool term_toolbar_impl(window_t *w, rect_t bar) {
    term_state_t *st = term_st(w);
    if (!st) return false;
    i32 h = TK_BTN_SM_H, y = bar.y + (bar.h - h) / 2;
    i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 pmx, pmy; wm_pointer(&pmx, &pmy);
    /* The two Care themes follow the system, so they are named after it. */
    const char *tn = (g_term_theme_idx == 0 || g_term_theme_idx == TERM_THEME_LIGHT)
                   ? (g_theme->is_dark ? "Dusk" : "Daylight") : g_term_themes[g_term_theme_idx].name;
    i32 bw = 12 + 36 + 8 + gfx_str_role_width(tn, FONT_ROLE_UI, 1, FONT_W_BOLD) + 12;
    i32 bx = bar.x + bar.w - bw;
    if (bx < bar.x + 140) {
        st->menu_btn = rect_make(0, 0, 0, 0);
        bx = bar.x + bar.w + 8;
    } else {
        st->menu_btn = rect_make(bx, y, bw, h);
        if (st->menu_open || rect_contains(st->menu_btn, pmx, pmy)) gfx_rect_rounded(bx, y, bw, h, TK_R_CONTROL, g_theme->hover);
        term_swatches(bx + 12, y + (h - 10) / 2, &g_term_themes[g_term_theme_idx]);
        gfx_str_role(bx + 12 + 36 + 8, y + (h - lh) / 2, tn, g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
    /* "~ <basename>" inside the home folder (home itself: "~ <user>"),
     * otherwise the folder name, or "/" for the root. */
    char cwd[64], lbl[72];
    term_cwd_display(term_cwd, cwd, sizeof cwd);
    const char *base = cwd;
    for (const char *q = cwd; *q; q++) if (*q == '/' && q[1]) base = q + 1;
    if (!kstrcmp(cwd, "~")) { kstrcpy(lbl, "~ "); kstrncpy(lbl + 2, user_current_name(), 40); lbl[42] = '\0'; }
    else if (cwd[0] == '~') { kstrcpy(lbl, "~ "); kstrcat(lbl, base); }
    else kstrcpy(lbl, base);
    /* Title, then where the shell is: the bar's ".ttl" and ".sub". */
    i32 tw = gfx_str_role_width("Terminal", FONT_ROLE_UI, 1, FONT_W_BOLD);
    i32 room = bx - 8 - bar.x;
    if (room >= tw) {
        gfx_str_role(bar.x, y + (h - lh) / 2, "Terminal", w->focused ? g_theme->ink : g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (room > tw + 40)
            gfx_str_role_fit(bar.x + tw + 9, gfx_role_label_y(y, h, FONT_ROLE_UI, 0, FONT_W_REGULAR), room - tw - 9, lbl, g_theme->tx3,
                             FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
    return true;
}

bool app_terminal_toolbar_click(window_t *w, i32 x, i32 y) {
    term_state_t *st = term_st(w);
    if (!st) return false;
    if (st->menu_btn.w && rect_contains(st->menu_btn, x, y)) {
        st->menu_open = !st->menu_open;
        st->comp_open = false;
        return true;
    }
    st->menu_open = false;
    return false;
}

static void term_click_impl(window_t *w, i32 x, i32 y) {
    term_state_t *st = term_st(w);
    if (!st) return;
    if (st->menu_open) {
        rect_t r = term_menu_rect(w, st);
        if (rect_contains(r, x, y)) {
            i32 i = (y - r.y - 6) / TMENU_IH;
            if (i >= 0 && (u32)i < TERM_THEME_COUNT) g_term_theme_idx = (u32)i;
        }
        st->menu_open = false;
        return;
    }
    for (u32 i = 0; i < st->run_n; i++) {
        if (!rect_contains(st->run_r[i], x, y)) continue;
        u32 off = st->run_off[i];
        if (off + 3 >= w->text_len || w->text_buf[off] != TERM_MARK) return;
        u32 len = 0;
        while (off + len < w->text_len && w->text_buf[off + len] != '\n') len++;
        char cmd[256];
        term_field(w->text_buf + off + 3, len - 3, 2, cmd, sizeof cmd);
        if (cmd[0]) term_submit(w, cmd);
        return;
    }
    st->comp_open = false;
    /* Press in the output: a fresh selection point (double click: a word,
     * triple: the line), extended by dragging. */
    term_metrics_t m = term_metrics(w);
    if (y >= m.text_y && y < m.text_y + m.text_h) {
        u32 pos = term_pos_at(w, st, x, y), n = gui_click_count(x, y);
        bool keep = keyboard_shift_held() && st->sel_on && st->sel_seen_len == w->text_len;
        tedit_t t; kmemset(&t, 0, sizeof t);
        t.buf = w->text_buf; t.len = t.cap = w->text_len; t.multiline = true;
        t.anchor = keep ? st->sel_anchor : pos; t.caret = keep ? st->sel_caret : pos;
        tedit_click(&t, pos, n, keep, (tdrag_t *)&w->tdrag);
        st->sel_anchor = t.anchor; st->sel_caret = t.caret;
        st->sel_on = true; st->sel_drag = true; w->text_drag = true;
        st->sel_seen_len = w->text_len;
    }
}

static void term_drag_impl(window_t *w, i32 x, i32 y) {
    term_state_t *st = term_st(w);
    if (!st || !st->sel_drag || !st->sel_on) return;
    term_metrics_t m = term_metrics(w);
    if (y < m.text_y) app_terminal_scroll(w, 1);                 /* drag past the edge scrolls */
    else if (y >= m.text_y + m.text_h) app_terminal_scroll(w, -1);
    tedit_t t; kmemset(&t, 0, sizeof t);
    t.buf = w->text_buf; t.len = t.cap = w->text_len; t.multiline = true;
    t.anchor = st->sel_anchor; t.caret = st->sel_caret;
    tedit_drag(&t, term_pos_at(w, st, x, y), (const tdrag_t *)&w->tdrag);
    st->sel_anchor = t.anchor; st->sel_caret = t.caret;
}

static void term_key_impl(window_t *w,char c){
    if(w->cursor_pos>w->input_len) w->cursor_pos=w->input_len;
    u8 k=(u8)c;
    term_state_t *st = term_st(w);
    term_job_t *job = term_job(w);
    if (job) {
        if (c == '\n' || k == 0x04) {
            char in[258]; u32 n = w->input_len < 256 ? w->input_len : 256; kmemcpy(in, w->input_buf, n);
            if (c == '\n') in[n++] = '\n';
            if (!linux_job_type(&job->j, in, n, k == 0x04)) return;        /* it has not read what was typed before */
            in[n] = '\0'; term_out(w, in);
            w->input_len = 0; w->input_buf[0] = '\0'; w->cursor_pos = 0;
            if (st) st->follow = true;
            return;
        }
        if (c == 0x03 && !term_copy_sel(w, st)) { term_out(w, "^C"); term_job_end(job, true, 0); w->input_len = 0; w->input_buf[0] = '\0'; w->cursor_pos = 0; return; }
        if (c == '\t' || k == KEY_NAV_UP || k == KEY_NAV_DOWN) return;
    }
    if (st && st->menu_open) {
        if (k == 0x1B) { st->menu_open = false; return; }
        if (k == KEY_NAV_UP || k == KEY_NAV_DOWN) {
            g_term_theme_idx = (g_term_theme_idx + (k == KEY_NAV_UP ? TERM_THEME_COUNT - 1 : 1)) % TERM_THEME_COUNT;
            return;
        }
        if (c == '\n') { st->menu_open = false; return; }
        st->menu_open = false;
    }
    if (st && st->comp_open) {
        if (k == KEY_NAV_UP)   { st->comp_sel = (st->comp_sel + st->comp_n - 1) % st->comp_n; return; }
        if (k == KEY_NAV_DOWN || c == '\t') { st->comp_sel = (st->comp_sel + 1) % st->comp_n; return; }
        if (c == '\n') { term_comp_accept(w, st); return; }
        if (k == 0x1B) { st->comp_open = false; return; }
        st->comp_open = false;                       /* typing closes it */
    }
    if(c=='\t'){ term_complete(w); return; }
    if(k==KEY_NAV_UP){
        if(s_hist_count==0) return;
        u32 oldest=(s_hist_count>TERM_HIST)?s_hist_count-TERM_HIST:0;
        if(s_hist_idx>s_hist_count) s_hist_idx=s_hist_count;
        if(s_hist_idx==s_hist_count){ kstrncpy(s_hist_draft,w->input_buf,255); s_hist_draft[255]='\0'; }
        if(s_hist_idx>oldest) s_hist_idx--;
        term_set_input(w,s_term_hist[s_hist_idx%TERM_HIST]);
        return;
    }
    if(k==KEY_NAV_DOWN){
        if(s_hist_idx>=s_hist_count) return;
        s_hist_idx++;
        term_set_input(w,(s_hist_idx==s_hist_count)?s_hist_draft:s_term_hist[s_hist_idx%TERM_HIST]);
        return;
    }
    if(k==KEY_NAV_LEFT){ if(w->cursor_pos>0) w->cursor_pos--; return; }
    if(k==KEY_NAV_RIGHT){ if(w->cursor_pos<w->input_len) w->cursor_pos++; return; }
    if(k==KEY_NAV_HOME){ w->cursor_pos=0; return; }
    if(k==KEY_NAV_END){ w->cursor_pos=w->input_len; return; }
    if(k==KEY_NAV_DELETE){ term_erase_at(w,w->cursor_pos); return; }
    if(k==KEY_NAV_PGUP || k==KEY_NAV_PGDN){
        term_metrics_t m = term_metrics(w);
        i32 step = (i32)m.vis - 1; if (step < 1) step = 1;
        app_terminal_scroll(w, k==KEY_NAV_PGUP ? step : -step);
        return;
    }

    if(c=='\n'){
        if (w->input_len == 0 && st && st->sugg[0]) {
            char run[256]; kstrcpy(run, st->sugg);
            term_submit(w, run);                     /* Enter runs the suggestion */
        } else {
            char line[256]; kstrcpy(line, w->input_buf);
            term_submit(w, line);
        }
    } else if(c=='\b'){
        if(w->cursor_pos>0){ w->cursor_pos--; term_erase_at(w,w->cursor_pos); }
    } else if(c==0x0C){ /* Ctrl+L: Clear */
        win_clear(w);
        term_invalidate(w);
        if (st) { st->follow = true; st->sugg[0] = '\0'; }
    } else if(c==0x14){ /* Ctrl+T: cycle terminal color theme */
        g_term_theme_idx = (g_term_theme_idx + 1) % TERM_THEME_COUNT;
        notify_push("Terminal Theme", g_term_themes[g_term_theme_idx].name,
                    g_term_themes[g_term_theme_idx].prompt);
    } else if(c==0x03){ /* Ctrl+C: copy the highlighted text, else cancel the line */
        if (term_copy_sel(w, st)) {
            st->sel_on = false;
        } else {
            char line[260]; kstrncpy(line, w->input_buf, 255); line[255] = '\0';
            kstrcat(line, "^C");
            term_emit_prompt(w, line);
            w->input_len = 0; w->input_buf[0] = '\0'; w->cursor_pos = 0;
            if (st) { st->sugg[0] = '\0'; st->comp_open = false; st->follow = true; }
        }
    } else if(c==0x01){ /* Ctrl+A: select the whole scrollback */
        if (st && w->text_len) { st->sel_on = true; st->sel_anchor = 0; st->sel_caret = w->text_len; st->sel_seen_len = w->text_len; }
    } else if(c==0x16){ /* Ctrl+V: Paste */
        u32 pl = 0; const char *pt = clip_text(&pl);
        for (u32 i=0; pt && i<pl; i++) {
            char cc = pt[i];
            if (cc == '\n' && i + 1 < pl) cc = ' ';               /* one line: the prompt runs on Enter */
            if (cc >= 32 && cc < 127) term_insert(w, cc);
        }
    } else if(c>=32&&c<127){
        term_insert(w,c);
    }
}

/* -- Public entry points ---------------------------------------------------
 * The shell logic keeps the working folder in one static (term_cwd). Each
 * session owns its folder in term_state_t, swapped in around every call, so
 * several Terminals (windows, or sessions embedded in the Editor) never share
 * a cwd. */
static void term_enter(window_t *w) {
    term_state_t *st = term_st(w);
    if (st && st->cwd_set) term_cwd = st->cwd;
}
static void term_leave(window_t *w) {
    term_state_t *st = term_st(w);
    if (st) { st->cwd = term_cwd; st->cwd_set = true; }
}

void app_terminal_init(window_t *w)                      { term_init_impl(w); term_leave(w); }
void app_terminal_draw(window_t *w)                      { term_enter(w); term_draw_impl(w); term_leave(w); }
void app_terminal_key(window_t *w, char c)               { term_enter(w); term_key_impl(w, c); term_leave(w); }
void app_terminal_click(window_t *w, i32 x, i32 y)       { term_enter(w); term_click_impl(w, x, y); term_leave(w); }
void app_terminal_drag(window_t *w, i32 x, i32 y)        { term_drag_impl(w, x, y); }
void app_terminal_release(window_t *w) {
    term_state_t *st = term_st(w);
    if (!st) return;
    st->sel_drag = false;
    u32 a, b;
    if (!term_sel(w, st, &a, &b)) st->sel_on = false;   /* a plain click leaves no selection */
}
/* Right-click: Copy (when text is highlighted), Paste into the prompt, Select all. */
bool app_terminal_rclick(window_t *w, i32 x, i32 y) {
    term_state_t *st = term_st(w);
    if (!st) return false;
    u32 a, b;
    bool sel = term_sel(w, st, &a, &b);
    textmenu_open(w, x, y, TM_EDITABLE | TM_NO_CUT | (sel ? TM_HAS_SEL : 0));
    return true;
}
void app_terminal_run(window_t *w, const char *cmd)      { term_enter(w); term_run_impl(w, cmd); term_leave(w); }
bool app_terminal_toolbar(window_t *w, rect_t bar)       { term_enter(w); bool r = term_toolbar_impl(w, bar); term_leave(w); return r; }

/* Start this session in `path` (a directory); ignored if it does not resolve. */
void app_terminal_set_cwd(window_t *w, const char *path) {
    struct fs_node *d = path && path[0] ? vfs_resolve_path(path) : NULL;
    term_state_t *st = term_st(w);
    if (!st || !d || d->type != FS_DIR) return;
    st->cwd = d; st->cwd_set = true;
}
