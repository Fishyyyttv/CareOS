/* CareOS v9 -- apps/app_browser.c -- Web Browser */
#include "../gui/textglue.h"
#include "../gui/canvas.h"
#include "apps_common.h"
#include "http_parse.h"
#include "audio_dec.h"
#include "media_play.h"
#include "browser_fetch.h"
#include "../gui/careflow/careflow_runner.h"
#include "font.h"
#include "ui.h"
#include "usearch.h"
#include "../web/engine/web.h"
#include "pip/pip.h"

/* ── Layout ──────────────────────────────────────────────────────── */
#define BROW_BAR_H    44      /* canvas .tbar */
#define BROW_STAT_H   24
#define BROW_CONT_MAX 65536      /* must match window_t.browser_content[] */
#define BROW_RESP_SZ  131072     /* raw HTTP response incl. headers */
#define BROW_LINK_MAX 64
#define BROW_TAB_H    30
#define BROW_FIND_H   28
#define BROW_BM_BTN   32
#define FW  ((i32)(FONT_W * GFX_FONT_SCALE))
#define FH  ((i32)(FONT_H * GFX_FONT_SCALE))


/* ── Link hit areas (rebuilt each draw) ─────────────────────────── */
typedef struct { i32 x,y,w,h; char url[192]; } blink_t;
static blink_t g_links[BROW_LINK_MAX];
static u32     g_nlinks;

/* ── Static buffers ─────────────────────────────────────────────── */
/* Raw responses live in the fetch worker's buffer (apps/browser_fetch.c). */
#define g_resp (browser_fetch_buffer())
static char g_status[96] = "Ready";
static bool s_redirecting = false;  /* navigate() called for a redirect or fallback */
static char s_url_before_edit[BROW_URL_MAX]; /* URL to restore if a Ctrl+L edit is cancelled */
static u32  s_keep_inst, s_keep_tab;      /* the window and tab whose last frame stays up while the next page loads */

/* ── Native engine (Weave) glue ──────────────────────────────────────
 * Pages are built by the fetch task (browser_fetch.c); the GUI only lays
 * out (on resize / image arrival) and paints. Pages go back to the fetch
 * module for freeing because its task may still be loading their images. */
static void browser_engine_drop(window_t *w) {
    if (w->browser_page) {
        browser_fetch_release_page(w->browser_page);
        w->browser_page = NULL;
    }
    w->bview_valid = false;
}

/* Viewport for page layout: the last painted content area, or a default. */
static void browser_viewport(window_t *w, i32 *vw, i32 *vh) {
    *vw = w->bview_w > 64 ? w->bview_w : 1024;
    *vh = w->bview_h > 64 ? w->bview_h : 700;
}

/* Install a page built from local HTML (error pages). It must not reference
 * external resources: this runs on the GUI task. */
static void browser_engine_load(window_t *w, const char *url, const char *html, u32 len) {
    browser_engine_drop(w);
    browser_engine_init();
    i32 vw, vh; browser_viewport(w, &vw, &vh);
    w->browser_page = web_page_load(url, html, len, vw, vh);
    if (w->browser_page && web_page_title(w->browser_page)[0])
        kstrncpy(w->browser_title, web_page_title(w->browser_page), 127);
}

/* Anything that can run page JavaScript (timers, event handlers) goes
 * through browser_js_call(): the GUI task's own stack is too small. */
typedef struct { web_page_t *pg; int x, y; u32 key; char *url; size_t cap; int r; } js_input_t;
static void js_step_cb(void *p)  { web_page_step((web_page_t *)p); }
static void js_click_cb(void *a) { js_input_t *in = a; in->r = web_page_click(in->pg, in->x, in->y, in->url, in->cap); }
static void js_key_cb(void *a)   { js_input_t *in = a; in->r = web_page_key(in->pg, in->key, in->url, in->cap); }

static void relayout_cb(void *a) { js_input_t *in = a; web_page_relayout_if_needed(in->pg, in->x, in->y); }
typedef struct { web_page_t *pg; u32 *px; int w, h, scroll; } paint_req_t;
static void paint_cb(void *a) { paint_req_t *p = a; web_page_paint(p->pg, p->px, p->w, p->h, p->w, 0, p->scroll); }

typedef struct { web_page_t *pg; u32 *px; int w, h, stride, rx, ry, scroll; } region_req_t;
static void region_cb(void *a) { region_req_t *r = a; web_page_paint_region(r->pg, r->px, r->w, r->h, r->stride, r->rx, r->ry, r->scroll); }
static void exit_fs_cb(void *a) { web_page_exit_fullscreen((web_page_t *)a); }

static int engine_click(web_page_t *pg, int x, int y, char *url, size_t cap) {
    js_input_t in = { pg, x, y, 0, url, cap, WEB_ACT_NONE };
    browser_js_call(js_click_cb, &in);
    return in.r;
}

static void js_key_unfocused_cb(void *a) { js_input_t *in = a; in->r = web_page_key_unfocused(in->pg, in->key, in->url, in->cap); }
static int engine_key_unfocused(web_page_t *pg, u32 key, char *url, size_t cap) {
    js_input_t in = { pg, 0, 0, key, url, cap, WEB_ACT_NONE };
    browser_js_call(js_key_unfocused_cb, &in);
    return in.r;
}

static int engine_key(web_page_t *pg, u32 key, char *url, size_t cap) {
    js_input_t in = { pg, 0, 0, key, url, cap, WEB_ACT_NONE };
    browser_js_call(js_key_cb, &in);
    return in.r;
}

/* ── Forward declarations ────────────────────────────────────────── */
static void app_browser_navigate(window_t *w, const char *url);
static void browser_save_tab(window_t *w);

/* ── String helpers ──────────────────────────────────────────────── */
static const char *bs_strstr(const char *hay, const char *needle) {
    if (!needle || !*needle) return hay;
    u32 nl = kstrlen(needle);
    while (*hay) {
        if (kstrncmp(hay, needle, nl) == 0) return hay;
        hay++;
    }
    return NULL;
}

static int bs_memcmp(const void *a, const void *b, u32 n) {
    const u8 *p = (const u8*)a, *q = (const u8*)b;
    for (u32 i = 0; i < n; i++) {
        if (p[i] < q[i]) return -1;
        if (p[i] > q[i]) return 1;
    }
    return 0;
}

static const char *bs_mfind(const char *hay, u32 hlen,
                             const char *needle, u32 nlen) {
    if (nlen == 0 || hlen < nlen) return NULL;
    for (u32 i = 0; i <= hlen - nlen; i++)
        if (bs_memcmp(hay + i, needle, nlen) == 0) return hay + i;
    return NULL;
}

/* ── URL utilities ───────────────────────────────────────────────── */
static void url_encode(const char *s, char *d, u32 max) {
    static const char hex[] = "0123456789ABCDEF";
    u32 n = 0;
    while (*s && n + 4 < max) {
        u8 c = (u8)*s++;
        if ((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')
            ||c=='-'||c=='_'||c=='.'||c=='~') { d[n++]=(char)c; }
        else if (c == ' ') { d[n++] = '+'; }
        else { d[n++]='%'; d[n++]=hex[c>>4]; d[n++]=hex[c&15]; }
    }
    d[n] = '\0';
}

static void extract_href(const char *attrs, char *href, u32 max) {
    href[0] = '\0';
    const char *p = attrs;
    while (*p) {
        if (kstrncmp(p,"href=",5)==0 || kstrncmp(p,"HREF=",5)==0) {
            p += 5;
            while (*p == ' ') p++;
            char q = 0;
            if (*p == '"' || *p == '\'') q = *p++;
            u32 i = 0;
            while (*p && i < max-1) {
                if (q && *p == q) break;
                if (!q && (*p == ' ' || *p == '>')) break;
                href[i++] = *p++;
            }
            href[i] = '\0';
            return;
        }
        p++;
    }
}

/* Case-insensitive lookup of a named attribute's value within a tag's attribute
 * string. Matches only at a token boundary so "type" won't match inside another
 * attribute name. Returns true and fills `out` when found. */
static bool extract_attr(const char *attrs, const char *key, char *out, u32 max) {
    u32 klen = (u32)kstrlen(key);
    const char *p = attrs;
    while (*p) {
        bool boundary = (p == attrs) || p[-1]==' ' || p[-1]=='\t' || p[-1]=='\n';
        if (boundary) {
            u32 i = 0;
            while (i < klen && p[i]) {
                char a=p[i], b=key[i];
                if (a>='A'&&a<='Z') a+=32;
                if (b>='A'&&b<='Z') b+=32;
                if (a!=b) break;
                i++;
            }
            if (i == klen && p[klen]=='=') {
                const char *v = p + klen + 1;
                char q = 0;
                if (*v=='"'||*v=='\'') q=*v++;
                u32 o = 0;
                while (*v && o < max-1) {
                    if (q && *v==q) break;
                    if (!q && (*v==' '||*v=='>')) break;
                    /* Decode the handful of entities that show up in visible
                     * attribute values (e.g. value="Next Page &gt;"). */
                    if (*v=='&') {
                        if      (kstrncmp(v,"&gt;",4)==0)   { out[o++]='>'; v+=4; continue; }
                        else if (kstrncmp(v,"&lt;",4)==0)   { out[o++]='<'; v+=4; continue; }
                        else if (kstrncmp(v,"&amp;",5)==0)  { out[o++]='&'; v+=5; continue; }
                        else if (kstrncmp(v,"&quot;",6)==0) { out[o++]='"'; v+=6; continue; }
                        else if (kstrncmp(v,"&#39;",5)==0)  { out[o++]='\'';v+=5; continue; }
                        else if (kstrncmp(v,"&nbsp;",6)==0) { out[o++]=' '; v+=6; continue; }
                    }
                    out[o++]=*v++;
                }
                out[o]='\0';
                return true;
            }
        }
        p++;
    }
    out[0]='\0';
    return false;
}

static void extract_title(const char *html, char *title, u32 max) {
    title[0] = '\0';
    const char *p = html;
    while (*p) {
        if (p[0]=='<' && (p[1]=='t'||p[1]=='T') && (p[2]=='i'||p[2]=='I')
            && (p[3]=='t'||p[3]=='T') && (p[4]=='l'||p[4]=='L')
            && (p[5]=='e'||p[5]=='E')) {
            while (*p && *p != '>') p++;
            if (*p == '>') p++;
            u32 i = 0;
            while (*p && *p != '<' && i < max-1) title[i++] = *p++;
            title[i] = '\0';
            return;
        }
        p++;
    }
}

/* ── History ─────────────────────────────────────────────────────── */
static void history_push(window_t *w, const char *url) {
    us_note_url(url, w->browser_title);   /* Universal Search browser history */
    /* don't push duplicates */
    if (w->browser_history_count > 0 &&
        kstrcmp(w->browser_history[w->browser_history_count-1], url) == 0)
        return;
    if (w->browser_history_count >= 10) {
        for (int i = 0; i < 9; i++)
            kstrncpy(w->browser_history[i], w->browser_history[i+1], BROW_URL_MAX - 1);
        w->browser_history_count = 9;
    }
    kstrncpy(w->browser_history[w->browser_history_count], url, BROW_URL_MAX - 1);
    w->browser_history_count++;
    w->browser_history_pos = w->browser_history_count - 1;
}

/* ── HTML renderer ───────────────────────────────────────────────── */
typedef struct {
    i32  cx, cy;
    i32  base_lm, lm, rm;
    i32  ct, cb;
    u32  fg;
    bool bold, link, pre, skip;
    int  hlevel, indent;
    char href[192];
    i32  lsx, lsy;
    /* Table support */
    bool in_table;
    i32  col_idx, ncols, table_col_w;
    /* Form support */
    bool in_form;
    char form_action[192];
} rctx_t;

static i32 r_lh(rctx_t *c) {
    if (c->hlevel == 1) return FH * 2 + 6;
    if (c->hlevel == 2) return FH + 10;
    if (c->hlevel >= 3) return FH + 6;
    return FH + 4;
}

static void r_nl(rctx_t *c) { c->cy += r_lh(c); c->cx = c->lm; }

static void r_char(rctx_t *c, char ch) {
    if (c->skip) return;
    if (ch == '\n') { r_nl(c); return; }
    if (c->cx + FW > c->rm) { c->cy += r_lh(c); c->cx = c->lm; }
    if (c->cy >= c->ct && c->cy + FH <= c->cb) {
        u32 col;
        if (c->link)           col = COL_PRIMARY;
        else if (c->bold)      col = COL_ACCENT;
        else if (c->hlevel==1) col = COL_TEXT;
        else if (c->hlevel==2) col = COL_ACCENT;
        else                   col = c->fg;
        gfx_char(c->cx, c->cy, ch, col, COL_TRANSPARENT);
    }
    c->cx += FW;
}

static void r_word(rctx_t *c, const char *w, int len) {
    if (c->skip || len == 0) return;
    i32 ww = (i32)len * FW;
    if (c->cx + ww > c->rm && c->cx > c->lm) { c->cy += r_lh(c); c->cx = c->lm; }
    for (int i = 0; i < len; i++) r_char(c, w[i]);
}

static bool tag_eq(const char *a, const char *b) { return kstrcmp(a,b)==0; }

static i32 render_html(rctx_t *c, const char *html) {
    const char *p = html;
    char word[128]; int wi = 0;

#define FLUSH() do { if (wi>0) { r_word(c,word,wi); wi=0; } } while(0)

    while (*p) {
        if (*p == '<') {
            FLUSH();
            p++;
            /* comment */
            if (p[0]=='!'&&p[1]=='-'&&p[2]=='-') {
                p += 3;
                while (*p && !(p[0]=='-'&&p[1]=='-'&&p[2]=='>')) p++;
                if (*p) p += 3;
                continue;
            }
            /* doctype / PI */
            if (*p == '!' || *p == '?') {
                while (*p && *p != '>') p++;
                if (*p) p++;
                continue;
            }
            bool closing = (*p == '/');
            if (closing) p++;

            /* tag name (lowercased) */
            char name[32]={0}; int ni=0;
            while (*p&&*p!='>'&&*p!=' '&&*p!='\t'&&*p!='\n'&&*p!='/') {
                char ch = *p++;
                if (ch>='A'&&ch<='Z') ch+=32;
                if (ni<31) name[ni++]=ch;
            }
            name[ni]='\0';

            /* attributes (preserve case) */
            char attrs[256]={0}; int ai=0;
            while (*p && *p != '>') { if (ai<255) attrs[ai++]=*p; p++; }
            if (*p=='>') p++;
            attrs[ai]='\0';

            if (!closing) {
                if (tag_eq(name,"head")||tag_eq(name,"script")||tag_eq(name,"style"))
                    { c->skip=true; continue; }
                if (c->skip) continue;

                if (name[0]=='h'&&name[1]>='1'&&name[1]<='6'&&name[2]=='\0') {
                    if (c->cx>c->lm) r_nl(c);
                    c->cy += (name[1]<='2' ? 8 : 4);
                    c->hlevel = name[1]-'0';
                    c->cx = c->lm;
                }
                else if (tag_eq(name,"b")||tag_eq(name,"strong")) { c->bold=true; }
                else if (tag_eq(name,"i")||tag_eq(name,"em"))      { c->fg=COL_DIM; }
                else if (tag_eq(name,"a")) {
                    c->link=true; c->lsx=c->cx; c->lsy=c->cy;
                    extract_href(attrs, c->href, sizeof(c->href));
                }
                else if (tag_eq(name,"p")||tag_eq(name,"div")||
                         tag_eq(name,"article")||tag_eq(name,"section")||
                         tag_eq(name,"main")||tag_eq(name,"header")) {
                    if (c->cx>c->lm) r_nl(c);
                    if (c->cy>c->ct) { c->cy+=FH/2; }
                    c->cx=c->lm;
                }
                else if (tag_eq(name,"br"))  { r_nl(c); }
                else if (tag_eq(name,"hr")) {
                    if (c->cx>c->lm) r_nl(c);
                    c->cy+=4;
                    if (c->cy>=c->ct && c->cy<c->cb)
                        gfx_hline(c->lm, c->cy, c->rm-c->lm, COL_BORDER);
                    c->cy+=8; c->cx=c->lm;
                }
                else if (tag_eq(name,"li")) {
                    if (c->cx>c->lm) r_nl(c);
                    c->cy+=2;
                    i32 bx = c->lm - FW;
                    if (bx >= c->base_lm && c->cy>=c->ct && c->cy<c->cb)
                        gfx_circle_fill(bx+FW/2, c->cy+FH/2, 3, COL_PRIMARY);
                }
                else if (tag_eq(name,"ul")||tag_eq(name,"ol")) {
                    if (c->cx>c->lm) r_nl(c);
                    if (c->indent < 6) c->indent++;
                    c->lm = c->base_lm + c->indent*FW*3;
                    c->cx = c->lm;
                }
                else if (tag_eq(name,"blockquote")) {
                    if (c->cx>c->lm) r_nl(c);
                    if (c->indent < 6) c->indent++;
                    c->lm = c->base_lm + c->indent*FW*3;
                    c->cx = c->lm;
                    if (c->cy>=c->ct && c->cy<c->cb)
                        gfx_rect(c->lm-FW/2, c->cy, 3, FH*4, COL_PRIMARY);
                }
                else if (tag_eq(name,"pre")||tag_eq(name,"code")) {
                    c->pre=true; c->fg=COL_DIM; r_nl(c);
                }
                else if (tag_eq(name,"img")) {
                    i32 iw=60, ih=44;
                    if (c->cx+iw>c->rm) r_nl(c);
                    if (c->cy>=c->ct && c->cy+ih<=c->cb) {
                        gfx_rect_rounded(c->cx, c->cy, iw, ih, 4, COL_SURFACE2);
                        gfx_rect_rounded_outline(c->cx, c->cy, iw, ih, 4, COL_BORDER);
                        gfx_str(c->cx+4, c->cy+ih/2-FH/2, "[img]", COL_DIM, COL_TRANSPARENT);
                    }
                    c->cx += iw+4;
                }
                else if (tag_eq(name,"table")) {
                    if (c->cx>c->lm) r_nl(c);
                    c->in_table=true; c->col_idx=0; c->ncols=3;
                    c->table_col_w=(c->rm-c->lm)/3;
                }
                else if (tag_eq(name,"tr")) {
                    if (c->cx>c->lm) r_nl(c);
                    c->col_idx=0; c->cy+=2; c->cx=c->lm;
                }
                else if (tag_eq(name,"td")||tag_eq(name,"th")) {
                    /* Flow cells inline with a small gap rather than snapping to
                     * fixed column x-positions. The old grid math
                     * (lm + col_idx*table_col_w) pushed any table wider than 3
                     * columns -- e.g. DuckDuckGo Lite's region selector -- off
                     * the right margin, which is what scattered the layout. */
                    if (c->col_idx>0 && c->cx>c->lm) { r_char(c,' '); r_char(c,' '); }
                    c->col_idx++;
                    if (tag_eq(name,"th")) c->bold=true;
                }
                else if (tag_eq(name,"form")) {
                    c->in_form=true;
                    const char *ap=bs_strstr(attrs,"action=");
                    if(ap){ ap+=7; char q2=0;
                        if(*ap=='"'||*ap=='\'') q2=*ap++;
                        u32 ai=0;
                        while(*ap&&ai<191){
                            if(q2&&*ap==q2) break;
                            if(!q2&&(*ap==' '||*ap=='>')) break;
                            c->form_action[ai++]=*ap++;
                        }
                        c->form_action[ai]='\0';
                    }
                }
                else if (tag_eq(name,"input")) {
                    char itype[16]; extract_attr(attrs,"type",itype,sizeof(itype));
                    for(char*t=itype;*t;t++) if(*t>='A'&&*t<='Z') *t+=32;
                    if(itype[0]=='\0') kstrcpy(itype,"text");

                    if (tag_eq(itype,"hidden")) {
                        /* Invisible control: draw nothing (these were showing up
                         * as a scatter of empty boxes on form-heavy pages). */
                    }
                    else if (tag_eq(itype,"submit")||tag_eq(itype,"button")||tag_eq(itype,"reset")) {
                        char val[48]; if(!extract_attr(attrs,"value",val,sizeof(val))) kstrcpy(val,"Submit");
                        i32 bw2=(i32)kstrlen(val)*FW+16; if(bw2<40) bw2=40;
                        i32 bh2=FH+8;
                        if(c->cx+bw2>c->rm) r_nl(c);
                        if(c->cy>=c->ct&&c->cy+bh2<=c->cb){
                            gfx_rect_rounded(c->cx,c->cy,bw2,bh2,4,COL_PRIMARY);
                            gfx_str_clipped(c->cx+8,c->cy+4,bw2-12,val,COL_WHITE,COL_TRANSPARENT);
                        }
                        c->cx+=bw2+6;
                    }
                    else if (tag_eq(itype,"checkbox")||tag_eq(itype,"radio")) {
                        bool is_radio = tag_eq(itype,"radio");
                        bool checked  = bs_strstr(attrs,"checked") != 0;
                        i32 sz=FH+2;
                        if(c->cx+sz>c->rm) r_nl(c);
                        if(c->cy>=c->ct&&c->cy+sz<=c->cb){
                            gfx_rect_rounded_outline(c->cx,c->cy,sz,sz, is_radio?sz/2:3, COL_BORDER);
                            if(checked) gfx_rect_rounded(c->cx+3,c->cy+3,sz-6,sz-6,2,COL_PRIMARY);
                        }
                        c->cx+=sz+4;
                    }
                    else { /* text / search / email / url / password / number ... */
                        char val[48];
                        if(!extract_attr(attrs,"value",val,sizeof(val)))
                            extract_attr(attrs,"placeholder",val,sizeof(val));
                        i32 iw2=150, ih2=FH+6;
                        if(c->cx+iw2>c->rm) r_nl(c);
                        if(c->cy>=c->ct&&c->cy+ih2<=c->cb){
                            gfx_rect_rounded(c->cx,c->cy,iw2,ih2,4,COL_INPUT_BG);
                            gfx_rect_rounded_outline(c->cx,c->cy,iw2,ih2,4,COL_BORDER);
                            if(val[0]) gfx_str_clipped(c->cx+5,c->cy+3,iw2-10,val,COL_DIM,COL_TRANSPARENT);
                        }
                        c->cx+=iw2+6;
                    }
                }
                else if (tag_eq(name,"button")) {
                    /* Draw a pill; the button's inner label renders on top of it
                     * as normal flow text, so don't hardcode a caption. */
                    i32 bw2=60, bh2=FH+8;
                    if(c->cx+bw2>c->rm) r_nl(c);
                    if(c->cy>=c->ct&&c->cy+bh2<=c->cb)
                        gfx_rect_rounded(c->cx,c->cy,bw2,bh2,4,COL_SURFACE2);
                }
                else if (tag_eq(name,"select")||tag_eq(name,"textarea")) {
                    /* Collapse into one control. Without this, a <select>'s dozens
                     * of <option> labels (e.g. DuckDuckGo Lite's country list) all
                     * spilled out as plain text. Skip the inner content. */
                    i32 iw2=150, ih2=FH+6;
                    if(c->cx+iw2>c->rm) r_nl(c);
                    if(c->cy>=c->ct&&c->cy+ih2<=c->cb){
                        gfx_rect_rounded(c->cx,c->cy,iw2,ih2,4,COL_INPUT_BG);
                        gfx_rect_rounded_outline(c->cx,c->cy,iw2,ih2,4,COL_BORDER);
                        if(tag_eq(name,"select"))
                            gfx_str(c->cx+iw2-13,c->cy+3,"v",COL_DIM,COL_TRANSPARENT);
                    }
                    c->cx+=iw2+6;
                    c->skip=true;   /* hide <option>/<textarea> body */
                }
            } else { /* closing */
                if (tag_eq(name,"head")||tag_eq(name,"script")||tag_eq(name,"style"))
                    { c->skip=false; continue; }
                /* Must clear the select/textarea skip BEFORE the generic skip
                 * guard below, or the guard would swallow this closing tag and
                 * leave the rest of the page hidden. */
                if (tag_eq(name,"select")||tag_eq(name,"textarea"))
                    { c->skip=false; continue; }
                if (c->skip) continue;

                if (name[0]=='h'&&name[1]>='1'&&name[1]<='6'&&name[2]=='\0') {
                    r_nl(c); c->cy+=6; c->cx=c->lm; c->hlevel=0;
                }
                else if (tag_eq(name,"b")||tag_eq(name,"strong")) { c->bold=false; }
                else if (tag_eq(name,"i")||tag_eq(name,"em"))      { c->fg=COL_TEXT; }
                else if (tag_eq(name,"a")) {
                    if (c->link && c->href[0] && g_nlinks < BROW_LINK_MAX) {
                        blink_t *bl = &g_links[g_nlinks++];
                        bl->x = c->lsx; bl->y = c->lsy;
                        bl->w = (c->lsy==c->cy) ? (c->cx-c->lsx) : (c->rm-c->lsx);
                        bl->h = c->cy+FH-c->lsy+4;
                        kstrncpy(bl->url, c->href, 191);
                    }
                    c->link=false; c->fg=COL_TEXT;
                }
                else if (tag_eq(name,"p")||tag_eq(name,"div")||
                         tag_eq(name,"article")||tag_eq(name,"section")||
                         tag_eq(name,"main")||tag_eq(name,"header")) {
                    if (c->cx>c->lm) r_nl(c);
                }
                else if (tag_eq(name,"ul")||tag_eq(name,"ol")||
                         tag_eq(name,"blockquote")) {
                    if (c->indent > 0) c->indent--;
                    c->lm = c->base_lm + c->indent*FW*3;
                    if (c->cx>c->lm) r_nl(c); else c->cx=c->lm;
                }
                else if (tag_eq(name,"pre")||tag_eq(name,"code")) {
                    c->pre=false; c->fg=COL_TEXT; r_nl(c);
                }
                else if (tag_eq(name,"table")) { c->in_table=false; if(c->cx>c->lm) r_nl(c); }
                else if (tag_eq(name,"td")||tag_eq(name,"th")) { if(tag_eq(name,"th")) c->bold=false; }
                else if (tag_eq(name,"form")) { c->in_form=false; }
            }
            continue;
        }

        /* HTML entities */
        if (*p == '&' && !c->skip) {
            const char *semi = p+1;
            while (*semi && *semi!=';' && (semi-p)<10) semi++;
            if (*semi == ';') {
                u32 el=(u32)(semi-p-1);
                char ent[10]={0};
                if (el<10) { kmemcpy(ent,p+1,el); ent[el]='\0'; }
                char ec=0;
                if (kstrcmp(ent,"amp")==0)   ec='&';
                else if (kstrcmp(ent,"lt")==0)    ec='<';
                else if (kstrcmp(ent,"gt")==0)    ec='>';
                else if (kstrcmp(ent,"quot")==0)  ec='"';
                else if (kstrcmp(ent,"apos")==0)  ec='\'';
                else if (kstrcmp(ent,"nbsp")==0)  ec=' ';
                else if (kstrcmp(ent,"mdash")==0||kstrcmp(ent,"ndash")==0) ec='-';
                else if (kstrcmp(ent,"copy")==0)  ec='c';
                else if (kstrcmp(ent,"reg")==0)   ec='R';
                else if (kstrcmp(ent,"laquo")==0) ec='<';
                else if (kstrcmp(ent,"raquo")==0) ec='>';
                else if (kstrcmp(ent,"hellip")==0) ec='.';
                else if (kstrcmp(ent,"trade")==0) ec='T';
                else if (kstrcmp(ent,"euro")==0)  ec='E';
                else if (ent[0]=='#'&&ent[1]>='0'&&ent[1]<='9') {
                    u32 n2=0;
                    for(u32 ei=1;ent[ei]>='0'&&ent[ei]<='9';ei++) n2=n2*10+(u32)(ent[ei]-'0');
                    if(n2>=32&&n2<127) ec=(char)n2;
                }
                if (ec && wi<127) word[wi++]=ec;
                p=semi+1; continue;
            }
        }

        /* whitespace */
        if (*p==' '||*p=='\t') {
            FLUSH();
            if (!c->skip && c->cx>c->lm) r_char(c,' ');
            p++; continue;
        }
        if (*p=='\n'||*p=='\r') {
            FLUSH();
            if (!c->skip && c->pre) r_nl(c);
            p++; continue;
        }

        /* regular char */
        if (!c->skip) {
            if (wi<127) word[wi++]=*p;
            else { FLUSH(); word[wi++]=*p; }
        }
        p++;
    }
    FLUSH();
#undef FLUSH
    return c->cy;
}

/* The certificate warning being shown: which window, for which host and address. */
static u32  s_cert_inst;
static char s_cert_host[160], s_cert_url[BROW_URL_MAX];

/* ── Navigation ──────────────────────────────────────────────────── */
static void video_page(window_t *w, const char *url);
static bool video_url(const char *url);

static void app_browser_navigate(window_t *w, const char *url) {
#ifdef CAREOS_QA_WEB
    { char m[200], u[120]; kstrncpy(u, url, sizeof u - 1); u[sizeof u - 1] = 0;
      ksprintf(m, "[qa-web] navigate %s (from %p)\n", u, __builtin_return_address(0)); serial_write(m); }
#endif
    /* "Open anyway" on the certificate warning: only that page can ask for it. */
    if (!kstrcmp(url, "about:proceed")) {
        if (s_cert_inst != w->instance_id || !s_cert_host[0]) return;
        static char go[BROW_URL_MAX];
        tls_allow_host(s_cert_host);
        kstrcpy(go, s_cert_url);
        s_cert_inst = 0; s_cert_host[0] = '\0';
        app_browser_navigate(w, go);
        return;
    }
    if (s_cert_inst == w->instance_id) s_cert_inst = 0;
    /* The page being left stays on screen until the next one is ready. */
    s_keep_inst = (w->browser_page && kstrncmp(url, "about:", 6) != 0) ? w->instance_id : 0;
    s_keep_tab = w->browser_tab_sel;
    browser_engine_drop(w);
    if (url != w->browser_url) { kstrncpy(w->browser_url, url, BROW_URL_MAX - 1); w->browser_url[BROW_URL_MAX - 1] = 0; }
    w->browser_scroll = 0;
    if (!s_redirecting) { w->browser_redirects = 0; }

    /* about: pages need no network; also stop any fetch still in flight. */
    if (kstrncmp(url, "about:", 6) == 0) {
        browser_fetch_cancel(w->instance_id);
        w->browser_content[0] = '\0';
        w->browser_content_ver++;
        kstrcpy(w->browser_title, "New Tab");
        kstrcpy(g_status, "about:home");
        w->browser_loading = false;
        return;
    }

    /* A video file: no need to fetch it as a page first; the player streams it. */
    if (video_url(url)) {
        browser_fetch_cancel(w->instance_id);
        video_page(w, url);
        return;
    }

    /* Hand the request to the fetch worker; app_browser_tick() applies the
     * result, so the desktop keeps running while the page loads. */
    char host[128] = {0};
    const char *h = url;
    if (!kstrncmp(url, "https://", 8)) h = url + 8;
    else if (!kstrncmp(url, "http://", 7)) h = url + 7;
    for (u32 i = 0; i < 127 && h[i] && h[i] != '/'; i++) host[i] = h[i];
    ksprintf(g_status, "Connecting to %s...", host);
    w->browser_loading = true;
    i32 vw, vh; browser_viewport(w, &vw, &vh);
    browser_fetch_set_viewport(vw, vh);
    browser_fetch_submit(w->instance_id, w->browser_tab_sel, url);
    pip_event(PE_LOADING);
}

/* smart dispatch: detect domain vs search query */
static void smart_navigate(window_t *w, const char *input) {
    if (!input || !*input) return;
    char url[512];
    w->browser_autohttps = false;

    if (kstrncmp(input,"http://",7)==0 || kstrncmp(input,"https://",8)==0
        || kstrncmp(input,"about:",6)==0) {
        kstrncpy(url, input, 511);
    } else {
        /* check if it looks like a domain (has dot, no spaces) */
        bool has_dot=false, has_space=false;
        for (const char *q=input; *q; q++) {
            if (*q=='.') has_dot=true;
            if (*q==' ') has_space=true;
        }
        if (has_dot && !has_space) {
            ksprintf(url, "https://%s", input);
            w->browser_autohttps = true;     /* fall back to http:// if it fails */
        } else {
            char enc[256];
            url_encode(input, enc, sizeof(enc));
            /* DuckDuckGo Lite: a JS-free, text-first results page built for
             * exactly this kind of browser. Served over HTTPS. */
            ksprintf(url, "https://lite.duckduckgo.com/lite/?q=%s", enc);
        }
    }

    w->browser_push_history = true;          /* recorded once the page arrives */
    app_browser_navigate(w, url);
}


/* ── Tab helpers ─────────────────────────────────────────────────── */
/* Keep a copy of the current page with tab ts (nothing while it is still
 * loading or for about: pages). If the copy cannot be allocated the tab is
 * simply marked unloaded and will fetch again -- pages are never mixed. */
static void tab_store_content(window_t *w, u32 ts) {
    if (w->browser_tab_content[ts]) { kfree(w->browser_tab_content[ts]); w->browser_tab_content[ts] = NULL; }
    w->browser_tab_loaded[ts] = false;
    w->browser_tab_len[ts] = 0;
    if (w->browser_loading || !kstrncmp(w->browser_url, "about:", 6) || !w->browser_url[0]) return;
    u32 len = (u32)kstrlen(w->browser_content);
    char *c = (char *)kmalloc(len + 1);
    if (!c) return;
    kmemcpy(c, w->browser_content, len + 1);
    w->browser_tab_content[ts] = c;
    w->browser_tab_len[ts] = len;
    w->browser_tab_loaded[ts] = true;          /* an empty page is still a loaded page */
}

/* Show tab ts: its kept page if it has one, otherwise load it. */
static void tab_show(window_t *w, u32 ts) {
    kstrncpy(w->browser_url,   w->browser_tab_url[ts],   255);
    kstrncpy(w->browser_title, w->browser_tab_title[ts], 127);
    w->browser_scroll = w->browser_tab_scroll[ts];
    w->browser_content_ver++;
    /* Pages are rebuilt by the fetch task (stylesheets come from its cache),
     * never on the GUI task. */
    if (kstrncmp(w->browser_url, "about:", 6) != 0 && w->browser_url[0]) {
        i32 keep_scroll = w->browser_scroll;
        app_browser_navigate(w, w->browser_url);
        w->browser_scroll = keep_scroll;
    } else {
        w->browser_content[0] = '\0';
        w->browser_loading = false;
    }
}

static void browser_save_tab(window_t *w) {
    u32 ts = w->browser_tab_sel;
    kstrncpy(w->browser_tab_url[ts],   w->browser_url,   255);
    kstrncpy(w->browser_tab_title[ts], w->browser_title,  47);
    w->browser_tab_scroll[ts] = w->browser_scroll;
    tab_store_content(w, ts);
}

static void browser_switch_tab(window_t *w, u32 idx) {
    if (idx >= w->browser_tab_count || idx == w->browser_tab_sel) return;
    if (w->browser_loading) { browser_fetch_cancel(w->instance_id); w->browser_loading = false; }
    browser_save_tab(w);
    w->browser_tab_sel = idx;
    tab_show(w, idx);
}

static void browser_open_tab(window_t *w) {
    if (w->browser_tab_count >= 4) return;
    if (w->browser_loading) { browser_fetch_cancel(w->instance_id); w->browser_loading = false; }
    browser_save_tab(w);
    u32 ni = w->browser_tab_count++;
    kstrcpy(w->browser_tab_url[ni],   "about:home");
    kstrcpy(w->browser_tab_title[ni], "New Tab");
    w->browser_tab_scroll[ni] = 0;
    w->browser_tab_loaded[ni] = false;
    w->browser_tab_sel  = ni;
    kstrcpy(w->browser_url,   "about:home");
    kstrcpy(w->browser_title, "New Tab");
    w->browser_content[0]    = '\0';
    w->browser_content_ver++;
    w->browser_scroll        = 0;
    w->browser_url_active    = true;
}

static void browser_close_tab(window_t *w, u32 idx) {
    if (w->browser_tab_count <= 1 || idx >= w->browser_tab_count) return;
    if (idx == w->browser_tab_sel && w->browser_loading) {
        browser_fetch_cancel(w->instance_id); w->browser_loading = false;
    }
    if (idx != w->browser_tab_sel) browser_save_tab(w);   /* keep the page we stay on */
    if (w->browser_tab_content[idx]) { kfree(w->browser_tab_content[idx]); w->browser_tab_content[idx] = NULL; }
    for (u32 k = idx; k < w->browser_tab_count - 1; k++) {
        kstrncpy(w->browser_tab_url[k],   w->browser_tab_url[k+1],   255);
        kstrncpy(w->browser_tab_title[k], w->browser_tab_title[k+1],  47);
        w->browser_tab_scroll[k]  = w->browser_tab_scroll[k+1];
        w->browser_tab_content[k] = w->browser_tab_content[k+1];
        w->browser_tab_len[k]     = w->browser_tab_len[k+1];
        w->browser_tab_loaded[k]  = w->browser_tab_loaded[k+1];
    }
    u32 last = w->browser_tab_count - 1;
    w->browser_tab_content[last] = NULL; w->browser_tab_loaded[last] = false; w->browser_tab_len[last] = 0;
    w->browser_tab_count--;
    if (w->browser_tab_sel > idx || w->browser_tab_sel >= w->browser_tab_count)
        w->browser_tab_sel = (w->browser_tab_sel > 0) ? w->browser_tab_sel - 1 : 0;
    if (w->browser_tab_sel >= w->browser_tab_count) w->browser_tab_sel = w->browser_tab_count - 1;
    tab_show(w, w->browser_tab_sel);
}

static void bookmarks_save(window_t *w) {
    char buf[2048]; u32 pos = 0;
    for (u32 bi = 0; bi < w->browser_bm_count; bi++) {
        const char *t = w->browser_bm_title[bi];
        const char *u = w->browser_bm_url[bi];
        u32 tl = (u32)kstrlen(t), ul = (u32)kstrlen(u);
        if (pos + tl + ul + 3 < 2047) {
            kmemcpy(buf+pos,t,tl); pos+=tl;
            buf[pos++]='|';
            kmemcpy(buf+pos,u,ul); pos+=ul;
            buf[pos++]='\n';
        }
    }
    buf[pos]='\0';
    char bm_path[64];
    ksprintf(bm_path, "/home/%s/.bookmarks", user_current_name());
    fs_node_t *f = vfs_resolve_path(bm_path);
    if (!f) {
        char home_path[48]; ksprintf(home_path, "/home/%s", user_current_name());
        fs_node_t *home = vfs_resolve_path(home_path);
        if (home) f = vfs_mkfile(home, ".bookmarks");
    }
    if (f) vfs_write(f, buf, pos);
}

/* ── Init ────────────────────────────────────────────────────────── */
void app_browser_init(window_t *w) {
    kstrcpy(w->browser_url,   "about:home");
    kstrcpy(w->browser_title, "New Tab");
    w->browser_content[0]    = '\0';
    w->browser_page         = NULL;
    w->browser_loading       = false;
    w->browser_url_active    = true;
    w->browser_scroll        = 0;
    w->browser_history_pos   = 0;
    w->browser_history_count = 0;
    /* Tabs */
    w->browser_tab_count = 1;
    w->browser_tab_sel   = 0;
    kstrcpy(w->browser_tab_url[0],   "about:home");
    kstrcpy(w->browser_tab_title[0], "New Tab");
    w->browser_tab_scroll[0] = 0;
    /* Bookmarks */
    w->browser_bm_count = 0;
    w->browser_bm_open  = false;
    /* Find */
    w->browser_find_active  = false;
    w->browser_find_len     = 0;
    w->browser_find_count   = 0;
    w->browser_find_cur     = 0;
    /* Source view */
    w->browser_source_view  = false;
    /* Load bookmarks from VFS */
    char bm_path[64];
    ksprintf(bm_path, "/home/%s/.bookmarks", user_current_name());
    fs_node_t *bmf = vfs_resolve_path(bm_path);
    if (bmf) {
        char buf[1024]; vfs_read(bmf, buf, sizeof(buf)-1); buf[1023]='\0';
        char *line = buf;
        while (*line && w->browser_bm_count < 8) {
            char *nl = kstrchr(line, '\n');
            if (nl) *nl = '\0';
            char *bar = kstrchr(line, '|');
            if (bar) {
                *bar = '\0';
                kstrncpy(w->browser_bm_title[w->browser_bm_count], line, 31);
                kstrncpy(w->browser_bm_url[w->browser_bm_count],   bar+1, 127);
                w->browser_bm_count++;
            }
            if (nl) line = nl+1; else break;
        }
    }
    kstrcpy(g_status, "Ready");
}

/* ── v10 chrome state (w->app_state) ─────────────────────────────── */
enum { BA_NONE = 0, BA_TAB, BA_TAB_CLOSE, BA_NEW_TAB, BA_BACK, BA_FWD, BA_RELOAD, BA_URL,
       BA_BOOKMARK, BA_MENU, BA_M_FIND, BA_M_SOURCE, BA_M_HOME, BA_M_BM, BA_M_BM_DEL,
       BA_HOME_SEARCH, BA_ADD_SITE, BA_MEDIA_PAUSE, BA_MEDIA_STOP };
typedef struct { rect_t r; u8 act; i32 arg; } bhit_t;
typedef struct {
    bhit_t tb[12];   u32 ntb;      /* title-bar tabs */
    bhit_t hits[40]; u32 nhits;    /* toolbar, menu, home page */
    bool   menu_open;
} bstate_t;

static bstate_t *bst(window_t *w) {
    if (!w->app_state) {
        bstate_t *s = (bstate_t *)kmalloc(sizeof(bstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        w->app_state = s;
    }
    return (bstate_t *)w->app_state;
}
static void bhit(bstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s && s->nhits < 40) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 ulh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

/* Chrome colours (the page itself keeps the renderer's colours). */
#include "tokens.h"
typedef struct { u32 page, strip, field, line, ink, ink2, muted; bool dark; } bpal_t;
static bpal_t bpal(void) {
    bpal_t p;
    p.dark = g_theme->is_dark;
    /* CareOS Next roles. */
    p.page  = g_theme->window_body;
    p.strip = g_theme->pane;
    p.field = g_theme->field;
    p.line  = g_theme->line;
    p.ink = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->tx3;
    return p;
}

/* Host part of a URL ("" for about: pages). */
static void url_host(const char *url, char *out, u32 cap) {
    const char *h = url;
    out[0] = '\0';
    if (!kstrncmp(url, "https://", 8)) h = url + 8;
    else if (!kstrncmp(url, "http://", 7)) h = url + 7;
    else return;
    u32 i = 0;
    while (h[i] && h[i] != '/' && i + 1 < cap) { out[i] = h[i]; i++; }
    out[i] = '\0';
}

/* The canvas's site tile colours (Where to?), then two more from the palette. */
static const u32 FAV_COLS[6] = CD_SITE_TILES;
static u32 fav_col(const char *s) { u32 h = 0; for (; *s; s++) h = h * 31u + (u8)*s; return FAV_COLS[h % 6u]; }

/* A lettered square for a site (the care heart for New Tab). */
static void favicon(i32 x, i32 y, i32 sz, const char *url, const char *title) {
    char host[96]; url_host(url, host, sizeof host);
    if (!host[0]) { ui_care_logo(x, y, sz); return; }
    const char *src = host;
    if (!kstrncmp(src, "www.", 4)) src += 4;
    char l[2] = { src[0] ? src[0] : (title[0] ? title[0] : '?'), '\0' };
    if (l[0] >= 'a' && l[0] <= 'z') l[0] = (char)(l[0] - 32);
    gfx_rect_rounded(x, y, sz, sz, sz >= 30 ? TK_R_BUTTON : sz / 4, fav_col(src));
    u32 slot = sz >= 40 ? 1 : 0;
    i32 tw = gfx_str_role_width(l, FONT_ROLE_DISPLAY, slot, FONT_W_BOLD);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, slot);
    gfx_str_role(x + (sz - tw) / 2, y + (sz - th) / 2, l, CD_WHITE, FONT_ROLE_DISPLAY, slot, FONT_W_BOLD);
}

static bool is_bookmarked(window_t *w, i32 *idx) {
    for (u32 i = 0; i < w->browser_bm_count; i++)
        if (!kstrcmp(w->browser_bm_url[i], w->browser_url)) { if (idx) *idx = (i32)i; return true; }
    return false;
}
static void bookmark_remove(window_t *w, u32 bi) {
    if (bi >= w->browser_bm_count) return;
    for (u32 k = bi; k + 1 < w->browser_bm_count; k++) {
        kstrncpy(w->browser_bm_url[k],   w->browser_bm_url[k+1],   127);
        kstrncpy(w->browser_bm_title[k], w->browser_bm_title[k+1],  31);
    }
    w->browser_bm_count--;
    bookmarks_save(w);
}
static void bookmark_toggle(window_t *w) {
    i32 i;
    if (!kstrncmp(w->browser_url, "about:", 6) || !w->browser_url[0]) return;
    if (is_bookmarked(w, &i)) { bookmark_remove(w, (u32)i); notify_push("Browser", "Bookmark removed", COL_ACCENT); return; }
    if (w->browser_bm_count >= 8) { notify_push("Browser", "8 bookmarks max -- remove one from the menu first", g_theme->warning); return; }
    kstrncpy(w->browser_bm_title[w->browser_bm_count], w->browser_title[0] ? w->browser_title : w->browser_url, 31);
    w->browser_bm_title[w->browser_bm_count][31] = '\0';
    kstrncpy(w->browser_bm_url[w->browser_bm_count], w->browser_url, 127);
    w->browser_bm_url[w->browser_bm_count][127] = '\0';
    w->browser_bm_count++;
    bookmarks_save(w);
    notify_push("Browser", "Bookmarked -- it's on the New Tab page", g_theme->success);
}

/* The address bar as drawn while editing: where its text starts on screen
 * and the first character shown (long addresses scroll). */
static i32 s_url_tx;
static u32 s_url_first;

static tedit_t url_te(window_t *w) {
    return field_tedit(w->browser_url, BROW_URL_MAX, w->cursor_pos, w->sel_anchor, &w->undo);
}
static void url_te_store(window_t *w, const tedit_t *t) { field_tedit_store(t, &w->cursor_pos, &w->sel_anchor); }

static void begin_url_edit(window_t *w, bool clear) {
    bool was = w->browser_url_active;
    if (!was) { kstrncpy(s_url_before_edit, w->browser_url, BROW_URL_MAX - 1); s_url_before_edit[255] = '\0'; }
    w->browser_url_active = true;
    w->browser_find_active = false;
    if (clear || !kstrncmp(w->browser_url, "about:", 6)) w->browser_url[0] = '\0';
    if (!was) {                                    /* the whole address, selected */
        if (w->undo) tedit_undo_clear(w->undo);
        w->sel_anchor = 0; w->cursor_pos = (u32)kstrlen(w->browser_url);
    }
}

/* The address offset under screen x (address bar being edited). */
static u32 url_pos_at(window_t *w, i32 x) {
    u32 len = (u32)kstrlen(w->browser_url), first = s_url_first > len ? len : s_url_first;
    u32 best = first; i32 bd = 1 << 30;
    for (u32 i = first; i <= len; i++) {
        i32 cx = s_url_tx + gfx_str_role_width_n(w->browser_url + first, i - first, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 d = x > cx ? x - cx : cx - x;
        if (d < bd) { bd = d; best = i; }
        if (cx > x + 40) break;
    }
    return best;
}

/* ── Title-bar tabs ──────────────────────────────────────────────── */
bool app_browser_toolbar(window_t *w, rect_t bar) {
    bstate_t *s = bst(w);
    if (!s) return false;
    bpal_t p = bpal();
    s->ntb = 0;
    if (w->browser_tab_count <= 1) {
        u32 tc = w->focused ? p.ink : p.muted;
        gfx_str_role_fit(bar.x, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 1, FONT_W_BOLD), bar.w, "Browser", tc, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 tw = gfx_str_role_width("Browser", FONT_ROLE_UI, 1, FONT_W_BOLD);
        const char *sub = w->browser_loading ? "Loading..." :
                          (!kstrncmp(w->browser_url, "about:", 6) || !w->browser_url[0]) ? "New tab" :
                          w->browser_title[0] ? w->browser_title : w->browser_url;
        i32 plus_x = bar.x + bar.w - TK_IB;
        if (tw + 9 + 20 < plus_x - 8 - bar.x)
            gfx_str_role_fit(bar.x + tw + 9, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), plus_x - 8 - bar.x - tw - 9, sub,
                             p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        i32 mx, my; wm_pointer(&mx, &my);
        rect_t pr = rect_make(plus_x, bar.y + (bar.h - TK_IB) / 2, TK_IB, TK_IB);
        if (rect_contains(pr, mx, my)) gfx_rect_rounded(pr.x, pr.y, pr.w, pr.h, TK_R_CONTROL, g_theme->hover);
        ui_glyph(UI_GLYPH_PLUS, pr.x + 8, pr.y + 8, 14, p.ink2);
        s->tb[s->ntb].r = pr; s->tb[s->ntb].act = BA_NEW_TAB; s->tb[s->ntb].arg = 0; s->ntb++;
        return true;
    }
    u32 n = w->browser_tab_count < 1 ? 1 : w->browser_tab_count;
    i32 plus = w->browser_tab_count < 4 ? 40 : 0;
    i32 tw = (bar.w - plus) / (i32)n;
    if (tw > 220) tw = 220;
    if (tw < 90) tw = 90;
    i32 x = bar.x, ty = bar.y + 10, th = bar.h - 10;
    for (u32 i = 0; i < w->browser_tab_count && x + tw <= bar.x + bar.w - plus; i++) {
        bool on = i == w->browser_tab_sel;
        const char *url = on ? w->browser_url : w->browser_tab_url[i];
        const char *title = on ? w->browser_title : w->browser_tab_title[i];
        if (on && w->browser_url_active) url = s_url_before_edit[0] ? s_url_before_edit : "about:home";
        if (on) gfx_rect_rounded(x, ty, tw, th + 14, TK_R_CONTROL, p.page);
        favicon(x + 12, ty + (th - 16) / 2, 16, url, title);
        bool can_close = w->browser_tab_count > 1;
        i32 lw = tw - 12 - 16 - 8 - (can_close ? 30 : 10);
        const char *label = (on && w->browser_loading) ? "Loading..." : (title[0] ? title : "New Tab");
        gfx_str_role_fit(x + 36, ty + (th - ulh(1)) / 2, lw, label, on ? p.ink : p.ink2, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
        if (can_close) {
            ui_glyph(UI_GLYPH_CLOSE, x + tw - 26, ty + (th - 12) / 2, 12, p.muted);
            s->tb[s->ntb].r = rect_make(x + tw - 32, ty, 28, th); s->tb[s->ntb].act = BA_TAB_CLOSE; s->tb[s->ntb].arg = (i32)i; s->ntb++;
        }
        s->tb[s->ntb].r = rect_make(x, ty, tw, th); s->tb[s->ntb].act = BA_TAB; s->tb[s->ntb].arg = (i32)i; s->ntb++;
        x += tw + 4;
    }
    if (plus) {
        ui_glyph(UI_GLYPH_PLUS, x + 8, ty + (th - 16) / 2, 16, p.ink2);
        s->tb[s->ntb].r = rect_make(x, ty, 32, th); s->tb[s->ntb].act = BA_NEW_TAB; s->tb[s->ntb].arg = 0; s->ntb++;
    }
    return true;
}

bool app_browser_toolbar_click(window_t *w, i32 x, i32 y) {
    bstate_t *s = bst(w);
    if (!s) return false;
    for (u32 i = 0; i < s->ntb; i++) {
        const bhit_t *h = &s->tb[i];
        if (!rect_contains(h->r, x, y)) continue;
        s->menu_open = false;
        if (h->act == BA_TAB_CLOSE) browser_close_tab(w, (u32)h->arg);
        else if (h->act == BA_TAB) browser_switch_tab(w, (u32)h->arg);
        else if (h->act == BA_NEW_TAB) browser_open_tab(w);
        return true;
    }
    return false;
}

/* ── New Tab page (canvas "Where to?") ───────────────────────────
 * Title, a row of 112 x 84 site tiles (your bookmarks, then the places you
 * were last, then Add site), and one quiet line. */
static void draw_home(window_t *w, rect_t cr) {
    bstate_t *s = bst(w);
    bpal_t p = bpal();
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.page);
    i32 cy = cr.y + 56;
    const char *title = "Where to?";
    i32 tw = gfx_str_role_width(title, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    gfx_str_role(cr.x + (cr.w - tw) / 2, cy, title, p.ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    cy += gfx_role_line_h(FONT_ROLE_DISPLAY, 2) + 22;

    /* tiles: bookmarks, then recent sites not already there, up to 7, then Add site */
    const char *turl[8], *tname[8];
    char rname[8][40];
    u32 nt = 0;
    for (u32 i = 0; i < w->browser_bm_count && nt < 7; i++) { turl[nt] = w->browser_bm_url[i]; tname[nt] = w->browser_bm_title[i]; nt++; }
    for (u32 k = 0; k < w->browser_history_count && nt < 7; k++) {
        const char *u = w->browser_history[w->browser_history_count - 1 - k];
        char host[96]; url_host(u, host, sizeof host);
        if (!host[0]) continue;
        bool dup = false;
        for (u32 j = 0; j < nt && !dup; j++) { char h2[96]; url_host(turl[j], h2, sizeof h2); dup = !kstrcmp(h2, host); }
        if (dup) continue;
        const char *hn = !kstrncmp(host, "www.", 4) ? host + 4 : host;
        kstrncpy(rname[nt], hn, sizeof rname[nt] - 1); rname[nt][sizeof rname[nt] - 1] = '\0';
        turl[nt] = u; tname[nt] = rname[nt]; nt++;
    }
    u32 all = nt + 1;
    i32 tile_w = 112, tile_h = 84, gap = 10;
    i32 cols = (cr.w - 40 + gap) / (tile_w + gap); if (cols > 4) cols = 4; if (cols < 1) cols = 1;
    if ((u32)cols > all) cols = (i32)all;
    i32 gx = cr.x + (cr.w - (cols * tile_w + (cols - 1) * gap)) / 2;
    i32 mx, my; wm_pointer(&mx, &my);
    for (u32 i = 0; i < all; i++) {
        i32 tx = gx + (i32)(i % (u32)cols) * (tile_w + gap), ty = cy + (i32)(i / (u32)cols) * (tile_h + gap);
        bool hov = rect_contains(rect_make(tx, ty, tile_w, tile_h), mx, my);
        if (hov) ty -= 1;
        u32 bg = hov ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(tx, ty, tile_w, tile_h, TK_R_WINDOW, bg);
        gfx_rect_rounded_outline(tx, ty, tile_w, tile_h, TK_R_WINDOW, tk_hair(bg));
        /* 30 px letter square, 8 px, then the 12.5 semibold name */
        i32 bh = 30 + 8 + ulh(1), top = ty + (tile_h - bh) / 2;
        const char *name = i < nt ? tname[i] : "Add site";
        if (i < nt) favicon(tx + (tile_w - 30) / 2, top, 30, turl[i], tname[i]);
        else {
            gfx_rect_rounded(tx + (tile_w - 30) / 2, top, 30, 30, TK_R(9), g_theme->ac_soft);
            ui_glyph(UI_GLYPH_PLUS, tx + (tile_w - 16) / 2, top + 7, 16, g_theme->ac_tx);
        }
        i32 nw = gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (nw > tile_w - 16) nw = tile_w - 16;
        gfx_str_role_fit(tx + (tile_w - nw) / 2, top + 38, tile_w - 16, name, p.ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (i < nt) {
            if (g_nlinks < BROW_LINK_MAX) {
                g_links[g_nlinks].x = tx; g_links[g_nlinks].y = ty; g_links[g_nlinks].w = tile_w; g_links[g_nlinks].h = tile_h;
                kstrncpy(g_links[g_nlinks].url, turl[i], 191); g_links[g_nlinks].url[191] = '\0'; g_nlinks++;
            }
        } else bhit(s, rect_make(tx, ty, tile_w, tile_h), BA_ADD_SITE, 0);
    }
    cy += (i32)((all + (u32)cols - 1) / (u32)cols) * (tile_h + gap) - gap + 22;
    const char *note = "History stays on this computer.";
    i32 nw = gfx_str_role_width(note, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    gfx_str_role(cr.x + (cr.w - nw) / 2, cy, note, p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
}

/* ── Draw ────────────────────────────────────────────────────────── */
static const char *browser_loading_text(void) {
    static char lb[64];
    u32 el = browser_fetch_elapsed_ms();
    ksprintf(lb, "Loading... %d.%d s  -  Esc stops", (int)(el / 1000), (int)(el / 100 % 10));
    return lb;
}

static bool s_draw_cached;

/* Keep this window's link boxes (with the window position they were drawn
 * at). g_links is shared by every browser window, so clicks used to follow
 * whichever browser window drew last. */
static void browser_save_links(window_t *w) {
    if (!w->browser_links) w->browser_links = kmalloc(sizeof(blink_t) * BROW_LINK_MAX);
    if (!w->browser_links) { w->browser_nlinks = 0; return; }
    kmemcpy(w->browser_links, g_links, sizeof(blink_t) * g_nlinks);
    w->browser_nlinks = g_nlinks;
    w->browser_links_wx = w->rect.x; w->browser_links_wy = w->rect.y;
}

static void browser_draw_impl(window_t *w);

void app_browser_draw(window_t *w) {
    s_draw_cached = false;
    browser_draw_impl(w);
    if (!s_draw_cached) browser_save_links(w);
}

/* ── Video ───────────────────────────────────────────────────────────
 * One video plays at a time (apps/media_play.c). It belongs to a browser
 * window and a page; it is drawn over the page's <video> box (found again by
 * its order in the document each frame, so it follows scrolling, relayout and
 * the page's scripted rebuild) or over the whole content area in full-window
 * mode, with a control bar: play/pause, time, seek bar, sound, full window. */
extern i32 g_pointer_x, g_pointer_y;
static struct {
    bool on, full, ended;
    bool direct;                         /* a video file opened on its own: always fills the window */
    bool page_ui;                        /* the page draws its own controls (YouTube): the engine paints the picture in the page */
    u32  inst, token, move_ms, start_ms;
    int  idx;                            /* which <video> of the page */
    char url[BROW_URL_MAX];              /* the page it belongs to */
    char src[BROW_URL_MAX];              /* what plays */
    rect_t vr, bar, b_play, b_mute, b_full, seek, vol;
    i32 last_px, last_py;
} s_vid;

bool app_browser_live(const window_t *w) {
    if (!s_vid.on || s_vid.inst != w->instance_id) return false;
    media_status_t ms; media_status(&ms);
    return ms.token == s_vid.token && (ms.active || ms.loading);
}

static void video_start(window_t *w, const char *src, int idx, bool muted) {
    char t[96];
    media_title_from_url(src, t, sizeof t);
    if (w->browser_title[0] && kstrncmp(w->browser_url, src, kstrlen(src))) kstrncpy(t, w->browser_title, sizeof t - 1);
    s_vid.token = media_play_video(src, t, muted);
    s_vid.on = s_vid.token != 0;
    s_vid.inst = w->instance_id;
    s_vid.idx = idx;
    s_vid.full = false; s_vid.ended = false; s_vid.direct = false; s_vid.page_ui = false;
    s_vid.move_ms = s_vid.start_ms = timer_ms();
    s_vid.vr = rect_make(0, 0, 0, 0);
    kstrncpy(s_vid.url, w->browser_url, BROW_URL_MAX - 1);
    kstrncpy(s_vid.src, src, BROW_URL_MAX - 1);
    if (w->browser_page) web_page_set_media_el(w->browser_page, web_page_video_at(w->browser_page, idx));
}

/* A page for a video file opened directly: the video, filling the window, playing. */
static void video_page(window_t *w, const char *url) {
    char t[96];
    media_title_from_url(url, t, sizeof t);
    if (kstrlen(url) >= BROW_URL_MAX - 1) return;
    char safe[BROW_URL_MAX];                             /* the URL inside an attribute: no quotes or brackets */
    u32 n = 0;
    for (const char *c = url; *c && n + 1 < sizeof safe; c++) if (*c != '"' && *c != '<' && *c != '>') safe[n++] = *c;
    safe[n] = '\0';
    ksprintf(w->browser_content,
             "<html><head><title>%s</title></head><body style=\"margin:0;background:#0d0d0f\">"
             "<video src=\"%s\" style=\"display:block;width:100%%;height:100vh;background:#000\" controls></video>"
             "</body></html>",
             t, safe);
    kstrncpy(w->browser_title, t, 127);
    w->browser_content_ver++;
    kstrncpy(w->browser_url, url, BROW_URL_MAX - 1); w->browser_url[BROW_URL_MAX - 1] = '\0';
    browser_engine_load(w, url, w->browser_content, (u32)kstrlen(w->browser_content));
    kstrcpy(g_status, "Ready");
    if (w->browser_push_history) { history_push(w, url); w->browser_push_history = false; }
    w->browser_loading = false;
    video_start(w, url, 0, false);
    s_vid.direct = s_vid.full = true;
}

/* Does a URL's path end like a video file? */
static bool video_url(const char *url) {
    if (kstrncmp(url, "http://", 7) && kstrncmp(url, "https://", 8)) return false;
    const char *e = url;
    while (*e && *e != '?' && *e != '#') e++;
    static const char *const ext[] = { ".mp4", ".m4v", ".webm", ".ogv", ".mov", ".mkv" };
    for (u32 i = 0; i < sizeof ext / sizeof ext[0]; i++) {
        u32 l = (u32)kstrlen(ext[i]);
        if ((u32)(e - url) > l) {
            bool m = true;
            for (u32 k = 0; k < l && m; k++) { char c = e[-(i32)l + (i32)k]; if (c >= 'A' && c <= 'Z') c += 32; m = c == ext[i][k]; }
            if (m) return true;
        }
    }
    return false;
}

/* Autoplay (muted only, as other browsers do), videos started by a page's
 * script, and the end of a video that loops. */
static void video_tick(window_t *w) {
    web_page_t *pg = w->browser_page;
    if (!pg) return;
    u32 tok = browser_fetch_take_video_request();
    if (tok) {
        void *el = web_page_media_el(pg);
        s_vid.on = true; s_vid.token = tok; s_vid.inst = w->instance_id; s_vid.full = false; s_vid.ended = false;
        s_vid.idx = el ? web_page_video_index(pg, el) : -1;
        /* a page's script started it: its own controls, unless it asked for the native ones */
        s_vid.page_ui = !(el && web_page_el_has_attr(pg, el, "controls"));
        s_vid.direct = false;
        s_vid.move_ms = s_vid.start_ms = timer_ms();
        kstrncpy(s_vid.url, w->browser_url, BROW_URL_MAX - 1);
        s_vid.src[0] = '\0';
        return;
    }
    media_status_t ms; media_status(&ms);
    if (s_vid.on && s_vid.inst == w->instance_id && s_vid.token == ms.token && !ms.active && !ms.loading) {
        void *el = web_page_video_at(pg, s_vid.idx);
        if (!ms.error[0] && el && s_vid.src[0] && web_page_el_has_attr(pg, el, "loop") && timer_ms() - s_vid.start_ms > 1500) {
            bool full = s_vid.full;
            video_start(w, s_vid.src, s_vid.idx, ms.muted);
            s_vid.full = full;
        } else if (!s_vid.ended) s_vid.ended = true;
        return;
    }
    if (ms.active || ms.loading) return;                          /* something already plays */
    static web_page_t *tried;
    if (tried == pg) return;
    tried = pg;
    char src[BROW_URL_MAX]; void *el = NULL; bool muted = false;
    if (web_page_autoplay_video(pg, src, sizeof src, &el, &muted) && muted) {
        video_start(w, src, web_page_video_index(pg, el), true);
        serial_write("[media] autoplay (muted)\n");
    }
}

static void fmt_time(char *out, u32 ms) {
    u32 s = ms / 1000;
    if (s >= 3600) ksprintf(out, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    else ksprintf(out, "%u:%02u", s / 60, s % 60);
}

static void video_draw(window_t *w, rect_t cr, i32 cont_y, i32 cont_h) {
    if (!s_vid.on || s_vid.inst != w->instance_id) return;
    media_status_t ms; media_status(&ms);
    if (ms.token != s_vid.token) { s_vid.on = false; return; }        /* something else plays now */
    if (kstrcmp(w->browser_url, s_vid.url)) {                         /* its page is gone */
        if (ms.active || ms.loading) media_stop();
        s_vid.on = false; return;
    }
    bool playing = ms.active || ms.loading;
    if (s_vid.page_ui && !s_vid.full) { s_vid.vr = rect_make(0, 0, 0, 0); return; }   /* in the page, under its controls */
    rect_t content = rect_make(cr.x, cont_y, cr.w, cont_h);
    rect_t vr;
    if (s_vid.full) vr = content;
    else {
        void *el = w->browser_page ? web_page_video_at(w->browser_page, s_vid.idx) : NULL;
        int ex, ey, ew, eh;
        if (!el || !web_page_element_rect(w->browser_page, el, &ex, &ey, &ew, &eh)) { s_vid.vr = rect_make(0, 0, 0, 0); return; }
        vr = rect_make(cr.x + ex, cont_y + ey - w->browser_scroll, ew, eh);
    }
    s_vid.vr = vr;
    if (!playing && !s_vid.full && s_vid.ended) return;               /* the page's poster and play button again */
    gfx_set_clip(content.x, content.y, content.w, content.h);
    rect_t rv = vr, rc = content;                                     /* in real pixels: the picture is made for those */
    gfx_zoom_box(&rv.x, &rv.y, &rv.w, &rv.h); gfx_zoom_box(&rc.x, &rc.y, &rc.w, &rc.h);
    media_video_target(rv.w, rv.h);
    gfx_rect(vr.x, vr.y, vr.w, vr.h, 0xFF000000u);
    u32 fw = 0, fh = 0;
    const u32 *px = ms.video ? media_video_frame(&fw, &fh) : NULL;
    if (px && fw && fh) {
        i32 dx = rv.x + (rv.w - (i32)fw) / 2, dy = rv.y + (rv.h - (i32)fh) / 2;
        i32 x0 = rv.x > rc.x ? rv.x : rc.x, y0 = rv.y > rc.y ? rv.y : rc.y;
        i32 x1 = rv.x + rv.w < rc.x + rc.w ? rv.x + rv.w : rc.x + rc.w;
        i32 y1 = rv.y + rv.h < rc.y + rc.h ? rv.y + rv.h : rc.y + rc.h;
        u32 z = gfx_zoom_pause();
        if (x1 > x0 && y1 > y0) gfx_blit_argb(dx, dy, px, (i32)fw, (i32)fh, x0, y0, x1 - x0, y1 - y0);
        gfx_zoom_resume(z);
    } else {
        const char *msg = ms.loading ? "Loading video..." : ms.error[0] && !playing ? ms.error : ms.active && !ms.video ? ms.title : playing ? "Starting..." : "";
        if (msg[0]) {
            i32 tw = gfx_str_role_width(msg, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            if (tw > vr.w - 24) tw = vr.w - 24;
            gfx_str_role_fit(vr.x + (vr.w - tw) / 2, vr.y + vr.h / 2 - ulh(1) / 2, vr.w - 24, msg, 0xFF000000u | CD_VIDEO_NOTE, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
    }
    if (ms.buffering && px) {
        const char *bm = "Buffering...";
        i32 tw = gfx_str_role_width(bm, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_rect_rounded(vr.x + (vr.w - tw) / 2 - 12, vr.y + vr.h / 2 - 16, tw + 24, 32, TK_R(10), 0xC0000000u);
        gfx_str_role(vr.x + (vr.w - tw) / 2, vr.y + vr.h / 2 - ulh(1) / 2, bm, 0xFFFFFFFFu, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }

    /* the control bar: while paused, loading, or the pointer is over the video */
    i32 hx = g_pointer_x, hy = g_pointer_y;
    canvas_to_world(&hx, &hy);
    bool hover = rect_contains(vr, hx, hy);
    if (hover && (g_pointer_x != s_vid.last_px || g_pointer_y != s_vid.last_py)) s_vid.move_ms = timer_ms();
    s_vid.last_px = g_pointer_x; s_vid.last_py = g_pointer_y;
    bool show = ms.paused || ms.loading || !px || timer_ms() - s_vid.move_ms < 2500;
    s_vid.bar = rect_make(0, 0, 0, 0);
    if (show && vr.w >= 120 && vr.h >= 60 && vr.y + 60 < content.y + content.h) {
        i32 bh = 40, vis_bottom = vr.y + vr.h < content.y + content.h ? vr.y + vr.h : content.y + content.h;
        i32 by = vis_bottom - bh;                                    /* on the part of the video that shows */
        if (by < vr.y) by = vr.y;
        s_vid.bar = rect_make(vr.x, by, vr.w, bh);
        gfx_rect_alpha(vr.x, by - 10, vr.w, 10, 0xFF000000u, 50);
        gfx_rect_alpha(vr.x, by, vr.w, bh, 0xFF000000u, 150);
        i32 x = vr.x + 8, cy = by + bh / 2;
        s_vid.b_play = rect_make(x, by + 4, 32, 32);
        ui_glyph(ms.paused || !playing ? UI_GLYPH_PLAY : UI_GLYPH_PAUSE, x + 7, cy - 9, 18, 0xFFFFFFFFu);
        x += 38;
        char a[16], bt[16], line[40];
        fmt_time(a, ms.pos_ms);
        if (ms.len_ms) { fmt_time(bt, ms.len_ms); ksprintf(line, "%s / %s", a, bt); } else kstrcpy(line, a);
        i32 tw = gfx_str_role_width(line, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(x, cy - ulh(0) / 2, line, 0xFFFFFFFFu, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        x += tw + 14;
        i32 right = vr.x + vr.w - 8;
        s_vid.b_full = rect_make(0, 0, 0, 0);
        if (!s_vid.direct) {
            s_vid.b_full = rect_make(right - 32, by + 4, 32, 32);
            ui_glyph(UI_GLYPH_FULL, right - 32 + 8, cy - 8, 16, 0xFFFFFFFFu);
            right -= 38;
        }
        s_vid.b_mute = rect_make(right - 32, by + 4, 32, 32);
        ui_glyph(ms.muted || !ms.volume ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, right - 32 + 7, cy - 9, 18, 0xFFFFFFFFu);
        right -= 38;
        /* volume: a short slider beside the sound button */
        s_vid.vol = rect_make(0, 0, 0, 0);
        if (vr.w >= 360) {
            i32 vw = 72, vx = right - vw;
            s_vid.vol = rect_make(vx - 4, by + 6, vw + 8, bh - 12);
            gfx_rect_rounded(vx, cy - 2, vw, 4, 2, 0x60FFFFFFu);
            i32 fx = ms.muted ? 0 : (i32)(vw * ms.volume / 100);
            if (fx > 0) gfx_rect_rounded(vx, cy - 2, fx, 4, 2, 0xFFFFFFFFu);
            gfx_circle_fill(vx + fx, cy, 6, 0xFFFFFFFFu);
            right -= vw + 14;
        }
        right -= 6;
        s_vid.seek = rect_make(0, 0, 0, 0);
        if (right - x > 40) {
            s_vid.seek = rect_make(x, by + 8, right - x, bh - 16);
            i32 tx = x, tw2 = right - x, ty = cy - 2;
            gfx_rect_rounded(tx, ty, tw2, 4, 2, 0x60FFFFFFu);
            if (ms.len_ms) {
                i32 fx = (i32)((i64)tw2 * (ms.pos_ms > ms.len_ms ? ms.len_ms : ms.pos_ms) / ms.len_ms);
                gfx_rect_rounded(tx, ty, fx > 4 ? fx : 4, 4, 2, g_theme->ac);
                if (ms.seekable) gfx_circle_fill(tx + fx, ty + 2, 6, 0xFFFFFFFFu);
            }
        }
    }
    gfx_clear_clip();
}

/* Play the same video again from the start (its end, or after an error). */
static void video_restart(window_t *w) {
    bool direct = s_vid.direct, full = s_vid.full;
    video_start(w, s_vid.src, s_vid.idx, false);
    s_vid.direct = direct; s_vid.full = full;
}

/* A click on the playing video or its controls; true if it was one. */
static bool video_click(window_t *w, i32 x, i32 y) {
    if (!s_vid.on || s_vid.inst != w->instance_id || !s_vid.vr.w) return false;
    if (!rect_contains(s_vid.vr, x, y)) return false;
    media_status_t ms; media_status(&ms);
    if (ms.token != s_vid.token) return false;
    bool playing = ms.active || ms.loading;
    s_vid.move_ms = timer_ms();
    if (!playing && !s_vid.full) return false;                       /* ended: the page's own click starts it again */
    if (s_vid.bar.w && rect_contains(s_vid.bar, x, y)) {
        if (rect_contains(s_vid.b_play, x, y)) { if (playing) media_toggle_pause(); else if (s_vid.src[0]) video_restart(w); return true; }
        if (rect_contains(s_vid.b_full, x, y)) { if (!s_vid.direct) s_vid.full = !s_vid.full; return true; }
        if (rect_contains(s_vid.b_mute, x, y)) { media_set_muted(!ms.muted); return true; }
        if (s_vid.vol.w && rect_contains(s_vid.vol, x, y)) {
            i32 v = (x - (s_vid.vol.x + 4)) * 100 / (s_vid.vol.w - 8);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            media_set_volume((u8)v);
            if (ms.muted && v > 0) media_set_muted(false);
            return true;
        }
        if (s_vid.seek.w && rect_contains(s_vid.seek, x, y) && ms.len_ms && ms.seekable) {
            media_seek_ms((u32)((i64)(x - s_vid.seek.x) * ms.len_ms / s_vid.seek.w));
            return true;
        }
        return true;
    }
    if (playing) media_toggle_pause();
    else if (s_vid.src[0]) video_restart(w);
    return true;
}

/* A page that draws its own video controls: when a new picture is due, repaint
 * only the <video>'s box in the cached page (the engine paints the picture
 * there, and the page's controls over it). */
static void video_region_repaint(window_t *w, web_page_t *pg, rect_t cr, i32 cont_h, u32 gen) {
    if (!s_vid.on || !s_vid.page_ui || s_vid.full || s_vid.inst != w->instance_id) return;
    if (!w->bview_valid || w->bview_scroll != w->browser_scroll || w->bview_ver != gen) return;   /* a whole repaint comes anyway */
    if (!media_video_due()) return;
    void *el = web_page_media_el(pg);
    int ex, ey, ew, eh;
    if (!el || !web_page_element_rect(pg, el, &ex, &ey, &ew, &eh)) return;
    i32 x0 = ex, y0 = ey - w->browser_scroll, x1 = ex + ew, y1 = y0 + eh;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cr.w) x1 = cr.w;
    if (y1 > cont_h) y1 = cont_h;
    if (x1 <= x0 || y1 <= y0) { u32 fw, fh; media_video_frame(&fw, &fh); return; }   /* off screen: take the picture anyway */
    i32 rw = w->bview_rw, rh = w->bview_rh;
    x0 = (i32)((i64)x0 * rw / cr.w); y0 = (i32)((i64)y0 * rh / cont_h);         /* in the picture's own pixels */
    x1 = (i32)(((i64)x1 * rw + cr.w - 1) / cr.w); y1 = (i32)(((i64)y1 * rh + cont_h - 1) / cont_h);
    region_req_t rq = { pg, w->bview_px + (size_t)y0 * (size_t)rw + (size_t)x0, x1 - x0, y1 - y0, (int)rw, x0, y0, (int)w->browser_scroll };
    browser_js_call(region_cb, &rq);
}

/* The page's picture, as much of it as (cr.x, y, cr.w, h) shows. */
static void page_blit(window_t *w, rect_t cr, i32 y, i32 h) {
    i32 x = cr.x, py = y, rw = w->bview_w, rh = w->bview_h, cx = cr.x, cy = y, cw = cr.w;
    gfx_zoom_box(&x, &py, &rw, &rh); gfx_zoom_box(&cx, &cy, &cw, &h);
    u32 z = gfx_zoom_pause();
    if (kabs(rw - w->bview_rw) <= 1 && kabs(rh - w->bview_rh) <= 1) gfx_blit_argb(x, py, w->bview_px, w->bview_rw, w->bview_rh, cx, cy, cw, h);
    else {                                                   /* it is being made larger: painted anew once it is let go */
        u32 du = (u32)(((u64)(u32)w->bview_rw << 16) / (u32)(rw > 0 ? rw : 1));
        gfx_blit_surface_scaled(x, py, rw, rh, w->bview_px, w->bview_rw, w->bview_rh, (u32)w->bview_rw, ((i64)du - 65536) / 2, ((i64)du - 65536) / 2, du, 0, du > 65536u);
    }
    gfx_zoom_resume(z);
}
/* The page in (cr.x, y, cr.w, h): painted only when it, its scroll position or its size changed. */
static void page_show(window_t *w, web_page_t *pg, rect_t cr, i32 y, i32 h) {
    i32 x = cr.x, ry = y, rw = cr.w, rh = h;
    gfx_zoom_box(&x, &ry, &rw, &rh);
    bool same = w->bview_px && w->bview_w == cr.w && w->bview_h == h;
    if (!same || ((w->bview_rw != rw || w->bview_rh != rh) && !w->resizing)) {
        if (w->bview_px && (w->bview_rw != rw || w->bview_rh != rh)) { kfree(w->bview_px); w->bview_px = NULL; }
        if (!w->bview_px) w->bview_px = (u32 *)kmalloc((size_t)rw * (size_t)rh * 4u);
        w->bview_valid = false;
        if (!w->bview_px) return;
        w->bview_w = cr.w; w->bview_h = h; w->bview_rw = rw; w->bview_rh = rh;
    }
    u32 gen = web_page_generation(pg) ^ (u32)(uintptr_t)pg;
    web_page_zoom(pg, w->bview_rw == w->bview_w ? 1.0f : (float)w->bview_rw / (float)w->bview_w);
    video_region_repaint(w, pg, cr, h, gen);
    if (!w->bview_valid || w->bview_scroll != w->browser_scroll || w->bview_ver != gen) {
        paint_req_t pr = { pg, w->bview_px, (int)w->bview_rw, (int)w->bview_rh, (int)w->browser_scroll };
        browser_js_call(paint_cb, &pr);
        w->bview_scroll = w->browser_scroll; w->bview_ver = gen; w->bview_valid = true;
    }
    page_blit(w, cr, y, h);
}

/* Full screen: a page that asked for it (requestFullscreen), or CareOS's own
 * player's full-window button. The window covers the screen, without toolbar. */
static u32 s_fs_inst;
static bool browser_fs_wanted(window_t *w) {
    if (w->browser_page && web_page_fullscreen(w->browser_page)) return true;
    return s_vid.on && s_vid.full && !s_vid.direct && s_vid.inst == w->instance_id;
}
static void browser_fs_sync(window_t *w) {
    bool want = browser_fs_wanted(w);
    if (want && !(w->fullscreen && s_fs_inst == w->instance_id)) {
        if (!w->fullscreen) wm_set_fullscreen(w, true);
        s_fs_inst = w->instance_id; w->bview_valid = false;
    } else if (!want && s_fs_inst == w->instance_id) {
        if (w->fullscreen) wm_set_fullscreen(w, false);
        s_fs_inst = 0; w->bview_valid = false;
    }
}
static bool browser_fs_on(window_t *w) { return w->fullscreen && s_fs_inst == w->instance_id; }

static void browser_draw_fullscreen(window_t *w, rect_t cr) {
    gfx_rect(cr.x, cr.y, cr.w, cr.h, 0xFF000000u);
    web_page_t *pg = w->browser_page;
    if (pg && web_page_fullscreen(pg)) {
        js_input_t lay = { pg, (int)cr.w, (int)cr.h, 0, NULL, 0, 0 };
        browser_js_call(relayout_cb, &lay);
        if (cr.w > 0 && cr.h > 0) page_show(w, pg, cr, cr.y, cr.h);
    }
    video_draw(w, cr, cr.y, cr.h);
    gfx_clear_clip();
}

/* A toolbar icon button (canvas ".ib": 30 px, 8 radius, --tx2; ".on" takes
 * the accent tint). */
static void tb_button(bstate_t *s, const bpal_t *p, i32 x, i32 y, ui_glyph_t g, i32 gs, bool enabled, bool on,
                      i32 mx, i32 my, u8 act) {
    rect_t r = rect_make(x, y, TK_IB, TK_IB);
    bool hov = enabled && rect_contains(r, mx, my);
    if (on) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->ac_soft);
    else if (hov) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->hover);
    u32 c = !enabled ? p->muted : on ? g_theme->ac_tx : hov ? p->ink : p->ink2;
    ui_glyph(g, x + (TK_IB - gs) / 2, y + (TK_IB - gs) / 2, gs, c);
    if (enabled) bhit(s, r, act, 0);
}

static void browser_draw_impl(window_t *w) {
    rect_t cr = wm_client_rect(w);
    bstate_t *s = bst(w);
    bpal_t p = bpal();
    g_nlinks = 0;
    if (s) s->nhits = 0;

    browser_fs_sync(w);
    if (browser_fs_on(w)) { browser_draw_fullscreen(w, cr); return; }
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.page);

    /* ── Toolbar (canvas ".tbar", 44 px): back, forward (when there is
     *    somewhere to go), reload, the address field, bookmark star, menu ── */
    i32 bar_h = BROW_BAR_H;
    i32 mpx, mpy; wm_pointer(&mpx, &mpy);
    i32 by = cr.y + (bar_h - TK_IB) / 2;
    bool can_back = w->browser_history_pos > 0;
    bool can_fwd  = (w->browser_history_count > 0 && w->browser_history_pos + 1 < w->browser_history_count);
    bool https = !kstrncmp(w->browser_url, "https://", 8);
    bool http  = !kstrncmp(w->browser_url, "http://", 7);
    bool about = !kstrncmp(w->browser_url, "about:", 6);
    i32 bx = cr.x + 10;
    tb_button(s, &p, bx, by, UI_GLYPH_CHEVRON_L, 16, can_back, false, mpx, mpy, BA_BACK); bx += TK_IB + 6;
    if (can_fwd) { tb_button(s, &p, bx, by, UI_GLYPH_CHEVRON_R, 16, true, false, mpx, mpy, BA_FWD); bx += TK_IB + 6; }
    tb_button(s, &p, bx, by, UI_GLYPH_RESTART, 15, !about, false, mpx, mpy, BA_RELOAD); bx += TK_IB + 6;
    i32 menu_x = cr.x + cr.w - 10 - TK_IB;
    tb_button(s, &p, menu_x, by, UI_GLYPH_DOTS, 16, true, s && s->menu_open, mpx, mpy, BA_MENU);
    i32 star_x = menu_x - 6 - TK_IB;
    {
        bool marked = !about && is_bookmarked(w, NULL);
        tb_button(s, &p, star_x, by, UI_GLYPH_STAR, 15, !about && !w->browser_url_active, marked, mpx, mpy, BA_BOOKMARK);
    }

    i32 ux = bx, uw = star_x - 6 - bx, uh = 30, uy = cr.y + (bar_h - uh) / 2;
    ui_field_frame(rect_make(ux, uy, uw, uh), TK_R_CONTROL, w->browser_url_active);
    /* No padlock on the certificate warning, nor on a host opened in spite of one. */
    bool unsafe = false;
    if (https) {
        char hh[160]; u32 hn = 0;
        for (const char *c = w->browser_url + 8; *c && *c != '/' && *c != ':' && hn < sizeof hh - 1; c++) hh[hn++] = *c;
        hh[hn] = 0;
        unsafe = s_cert_inst == w->instance_id || tls_host_allowed(hh);
    }
    ui_glyph(w->browser_url_active || about ? UI_GLYPH_SEARCH : unsafe ? UI_GLYPH_WARN : https ? UI_GLYPH_LOCK : UI_GLYPH_WIFI,
             ux + 12, uy + (uh - 13) / 2, 13, w->browser_url_active || about ? p.ink : unsafe ? g_theme->error : https ? g_theme->success : p.ink2);
    i32 tx = ux + 12 + 13 + 8, tmax = ux + uw - 12 - tx;
    i32 ty = gfx_role_label_y(uy, uh, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    /* tracker shield: "N blocked", from the engine's blocklist */
    i32 nblk = (!about && !w->browser_url_active && w->browser_page) ? web_page_blocked(w->browser_page) : 0;
    char blk_txt[24] = "";
    i32 blk_w = 0;
    if (nblk > 0) {
        char num[12]; kitoa(nblk > 999 ? 999 : nblk, num, 10);
        kstrcpy(blk_txt, num); kstrcat(blk_txt, " blocked");
        blk_w = gfx_str_role_width(blk_txt, FONT_ROLE_UI, 0, FONT_W_BOLD) + 30;
        if (blk_w + 120 < tmax) tmax -= blk_w + 8; else blk_w = 0;
    }
    if (w->browser_url_active) {
        /* full URL while editing, scrolled to keep the end in view */
        const char *base = kstrncmp(w->browser_url, "about:", 6) ? w->browser_url : "";
        u32 len = (u32)kstrlen(base);
        u32 cp = w->cursor_pos > len ? len : w->cursor_pos, an = w->sel_anchor > len ? len : w->sel_anchor;
        u32 first = s_url_first > cp ? cp : s_url_first;           /* keep the caret in view */
        while (first < cp && gfx_str_role_width_n(base + first, cp - first, FONT_ROLE_UI, 1, FONT_W_REGULAR) > tmax - 6) first++;
        while (first > 0 && gfx_str_role_width_n(base + first - 1, len - first + 1, FONT_ROLE_UI, 1, FONT_W_REGULAR) <= tmax - 6) first--;
        s_url_first = first; s_url_tx = tx;
        const char *u = base + first;
        if (an != cp) {
            u32 a = an < cp ? an : cp, b = an < cp ? cp : an;
            if (a < first) a = first;
            if (b > a) text_sel_band(tx + gfx_str_role_width_n(u, a - first, FONT_ROLE_UI, 1, FONT_W_REGULAR),
                                     tx + gfx_str_role_width_n(u, b - first, FONT_ROLE_UI, 1, FONT_W_REGULAR), ty - 2, ulh(1) + 4);
        }
        gfx_set_clip(tx - 2, uy, tmax + 4, uh);
        gfx_str_role(tx, ty, u, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_clear_clip();
        if (((timer_ms() / 500) & 1) == 0) gfx_rect(tx + gfx_str_role_width_n(u, cp - first, FONT_ROLE_UI, 1, FONT_W_REGULAR), ty, 2, ulh(1), g_theme->ac);
        if (!u[0]) gfx_str_role(tx + 6, ty, "Search or type an address", p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    } else if (about) {
        gfx_str_role(tx, ty, "Search or type an address", p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    } else {
        /* host in ink, the rest dimmed */
        char host[128]; url_host(w->browser_url, host, sizeof host);
        const char *rest = w->browser_url + (https ? 8 : http ? 7 : 0) + kstrlen(host);
        i32 hw = gfx_str_role_width(host, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role_fit(tx, ty, tmax, host, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (hw < tmax - 20 && rest[0] && kstrcmp(rest, "/")) gfx_str_role_fit(tx + hw, ty, tmax - hw, rest, p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    bhit(s, rect_make(ux, uy, uw, uh), BA_URL, 0);
    if (blk_w) {
        u32 sc = g_theme->success;
        i32 px = ux + uw - 4 - blk_w, ph = 22, py = uy + (uh - ph) / 2;
        gfx_rect_rounded(px, py, blk_w, ph, TK_R(6), ui_mix(p.field, sc, 40));
        ui_glyph(UI_GLYPH_CHECK, px + 8, py + 4, 14, sc);
        gfx_str_role(px + 24, py + (ph - ulh(0)) / 2, blk_txt, sc, FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    gfx_hline(cr.x, cr.y + bar_h - 1, cr.w, p.line);

    /* ── Status line (only while something is happening) ─────────── */
    media_status_t ms; media_status(&ms);
    bool media_err = ms.error[0] && timer_ms() - ms.error_ms < 8000;
    bool show_media = !w->browser_loading && (ms.active || ms.loading || media_err);
    bool show_status = w->browser_loading || show_media || !kstrncmp(g_status, "Failed", 6) || !kstrncmp(g_status, "Stopped", 7);
    i32 stat_h = show_status ? (show_media ? BROW_STAT_H + 20 : BROW_STAT_H) : 0;   /* the player: clear of the window's resize edge */
    i32 stat_y = cr.y + cr.h - stat_h;
    if (stat_h && show_media) {
        /* the player: what plays, how far, pause and stop */
        gfx_rect(cr.x, stat_y, cr.w, stat_h, p.strip);
        gfx_hline(cr.x, stat_y, cr.w, p.line);
        char line[200];
        /* controls on the left, inset past the window's resize edges */
        i32 by = stat_y + 4, bx = cr.x + 20, bs = stat_h - 14;
        if (ms.active) {
            gfx_rect_rounded(bx, by, bs, bs, TK_R(6), p.field);
            ui_glyph(ms.paused ? UI_GLYPH_PLAY : UI_GLYPH_PAUSE, bx + (bs - 18) / 2, by + (bs - 18) / 2, 18, p.ink);
            bhit(s, rect_make(bx, by, bs, bs), BA_MEDIA_PAUSE, 0);
            bx += bs + 6;
            gfx_rect_rounded(bx, by, bs, bs, TK_R(6), p.field);
            gfx_rect(bx + bs / 2 - 5, by + bs / 2 - 5, 10, 10, p.ink);          /* stop */
            bhit(s, rect_make(bx, by, bs, bs), BA_MEDIA_STOP, 0);
            bx += bs + 14;
            if (ms.len_s) ksprintf(line, "%s   %u:%02u / %u:%02u%s", ms.title, ms.pos_s / 60, ms.pos_s % 60, ms.len_s / 60, ms.len_s % 60, ms.paused ? "   paused" : "");
            else ksprintf(line, "%s   %u:%02u%s", ms.title, ms.pos_s / 60, ms.pos_s % 60, ms.paused ? "   paused" : "");
        } else if (ms.loading) {
            gfx_rect_rounded(bx, by, bs, bs, TK_R(6), p.field);
            gfx_rect(bx + bs / 2 - 5, by + bs / 2 - 5, 10, 10, p.ink);
            bhit(s, rect_make(bx, by, bs, bs), BA_MEDIA_STOP, 0);
            bx += bs + 14;
            ksprintf(line, "Fetching %s...", ms.title);
        } else { ksprintf(line, "Can't play %s", ms.error); bx += 4; }
        gfx_str_role_fit(bx, stat_y + (stat_h - 10 - ulh(0)) / 2 + 2, cr.x + cr.w - bx - 24, line,
                         ms.error[0] && !ms.active && !ms.loading ? g_theme->error : p.ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    } else if (stat_h) {
        gfx_rect(cr.x, stat_y, cr.w, stat_h, p.strip);
        gfx_str_role_fit(cr.x + 14, stat_y + (stat_h - ulh(0)) / 2, cr.w - 28,
                         w->browser_loading ? browser_loading_text() : g_status, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    /* ── Find bar ────────────────────────────────────────────────── */
    i32 find_bar_h = w->browser_find_active ? 44 : 0;
    if (find_bar_h) {
        i32 fb_y = stat_y - find_bar_h;
        gfx_rect(cr.x, fb_y, cr.w, find_bar_h, p.strip);
        gfx_hline(cr.x, fb_y, cr.w, p.line);
        gfx_str_role(cr.x + 16, fb_y + (find_bar_h - ulh(1)) / 2, "Find", p.ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 fi_x = cr.x + 64, fi_w = cr.w - 64 - 150;
        ui_field_frame(rect_make(fi_x, fb_y + 6, fi_w, find_bar_h - 12), TK_R_BUTTON, true);
        gfx_str_role_fit(fi_x + 10, fb_y + (find_bar_h - ulh(1)) / 2, fi_w - 20, w->browser_find_buf, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        char cnt[40];
        if (!w->browser_find_count && w->browser_find_len) kstrcpy(cnt, "No matches");
        else ksprintf(cnt, "%u of %u", w->browser_find_count ? w->browser_find_cur + 1 : 0, w->browser_find_count);
        gfx_str_role(fi_x + fi_w + 12, fb_y + (find_bar_h - ulh(1)) / 2, cnt, p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }

    /* ── Content area ────────────────────────────────────────────── */
    i32 cont_y = cr.y + bar_h;
    i32 cont_h = cr.h - bar_h - stat_h - find_bar_h;
    gfx_set_clip(cr.x, cont_y, cr.w, cont_h);

    if (w->browser_loading && s_keep_inst == w->instance_id && s_keep_tab == w->browser_tab_sel &&
        w->bview_px && w->bview_w == cr.w && w->bview_h >= cont_h) {       /* the status line takes a few rows while loading */
        /* Like any browser: the page you are leaving stays put, and a bar
         * under the toolbar shows the next one is on its way. */
        page_blit(w, cr, cont_y, cont_h);
        i32 seg = cr.w / 5, span = cr.w + seg;
        i32 px = (i32)((browser_fetch_elapsed_ms() * (u32)span / 1400u) % (u32)span) - seg;
        gfx_rect(cr.x, cont_y, cr.w, 3, tk_soft(p.strip));
        i32 x0 = px < 0 ? 0 : px, x1 = px + seg > cr.w ? cr.w : px + seg;
        if (x1 > x0) gfx_rect(cr.x + x0, cont_y, x1 - x0, 3, g_theme->ac);
        gfx_clear_clip();
        goto menu;
    }
    if (w->browser_loading) {
        const char *lt = browser_loading_text();
        i32 lw = gfx_str_role_width(lt, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        char host[128]; url_host(w->browser_url, host, sizeof host);
        i32 hw = gfx_str_role_width(host, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role(cr.x + (cr.w - hw) / 2, cont_y + cont_h / 2 - 40, host, p.ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role(cr.x + (cr.w - lw) / 2, cont_y + cont_h / 2, lt, p.muted, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        ui_progress(rect_make(cr.x + cr.w / 2 - 120, cont_y + cont_h / 2 + 34, 240, 4),
                    (browser_fetch_elapsed_ms() / 40) % 100, g_theme->care);
        gfx_clear_clip();
        goto menu;
    }

    if (kstrncmp(w->browser_url, "about:", 6)==0 || (w->browser_content[0]=='\0' && !w->browser_page)) {
        draw_home(w, rect_make(cr.x, cont_y, cr.w, cont_h));
        gfx_clear_clip();
        goto menu;
    }

    if (w->browser_source_view) {
        /* Raw content as preformatted text */
        rctx_t ctx = {0};
        ctx.cx = cr.x + 8; ctx.cy = cont_y + 8 - w->browser_scroll;
        ctx.base_lm = cr.x + 8; ctx.lm = cr.x + 8;
        ctx.rm = cr.x + cr.w - 8; ctx.ct = cont_y; ctx.cb = cont_y + cont_h;
        ctx.fg = COL_DIM; ctx.pre = true;
        render_html(&ctx, w->browser_content);
        gfx_clear_clip();
        goto menu;
    }

    /* Native Weave renderer. The page is painted into a window-owned canvas
     * that is only repainted when the page, scroll position, viewport or the
     * page's generation (layout change / image arrival) changes; otherwise
     * the cached pixels are blitted. Images load in the fetch task. */
    if (w->browser_page) {
        web_page_t *pg = w->browser_page;
        js_input_t lay = { pg, (int)cr.w, (int)cont_h, 0, NULL, 0, 0 };
        browser_js_call(relayout_cb, &lay);              /* deep recursion: big stack */
        i32 total_h = web_page_height(pg);
        i32 max_sc = total_h > cont_h ? total_h - cont_h : 0;
        if (w->browser_scroll > max_sc) w->browser_scroll = max_sc;
        if (w->browser_scroll < 0) w->browser_scroll = 0;
        if (cr.w > 0 && cont_h > 0) page_show(w, pg, cr, cont_y, cont_h);
        video_draw(w, cr, cont_y, cont_h);
        if (max_sc > 0 && !(s_vid.on && s_vid.full && s_vid.inst == w->instance_id)) {
            i32 sb_x = cr.x + cr.w - 7;
            i32 sb_h = (cont_h * cont_h) / (total_h > 1 ? total_h : 1);
            if (sb_h < 24) sb_h = 24;
            i32 rng = cont_h - sb_h;
            i32 sb_y = cont_y + (i32)((i64)w->browser_scroll * rng / max_sc);
            gfx_rect(sb_x, cont_y, 7, cont_h, COL_SURFACE2);
            gfx_rect_rounded(sb_x + 1, sb_y, 5, sb_h, 3, COL_DIM);
        }
        gfx_clear_clip();
        goto menu;
    }

    /* Page-area cache: re-laying out up to 64 KB of HTML every frame was the
     * browser's main cost. Reuse the last render while nothing changed. */
    u32 theme_id = (u32)(uintptr_t)g_theme ^ g_theme->text ^ (g_theme->primary << 1);
    u32 font_id  = font_active_index() ^ (GFX_FONT_SCALE << 8);
    bool cacheable = !w->browser_find_active && gfx_zoom() == 65536u;   /* a copy of it is only as sharp as it is laid out */
    if (cacheable && w->bview_valid && w->bview_px && w->bview_w == cr.w &&
        w->bview_h == cont_h && w->bview_scroll == w->browser_scroll &&
        w->bview_ver == w->browser_content_ver && w->bview_theme == theme_id &&
        w->bview_font == font_id) {
        gfx_blit_argb(cr.x, cont_y, w->bview_px, cr.w, cont_h, cr.x, cont_y, cr.w, cont_h);
        s_draw_cached = true;                /* keep this window's saved links */
        gfx_clear_clip();
        goto menu;
    }

    rctx_t ctx = {0};
    ctx.cx      = cr.x + 16;
    ctx.cy      = cont_y + 12 - w->browser_scroll;
    ctx.base_lm = cr.x + 16;
    ctx.lm      = cr.x + 16;
    ctx.rm      = cr.x + cr.w - 24;
    ctx.ct      = cont_y;
    ctx.cb      = cont_y + cont_h;
    ctx.fg      = COL_TEXT;

    i32 end_cy = render_html(&ctx, w->browser_content);

    /* Scrollbar */
    i32 total_h = end_cy - (cont_y + 12 - w->browser_scroll);
    if (total_h > cont_h) {
        i32 max_sc = total_h - cont_h;
        if (w->browser_scroll > max_sc) w->browser_scroll = max_sc;
        i32 sb_x = cr.x + cr.w - 7;
        i32 sb_h = (cont_h * cont_h) / (total_h > 1 ? total_h : 1);
        if (sb_h < 24) sb_h = 24;
        i32 rng  = cont_h - sb_h;
        i32 sb_y = cont_y + (max_sc > 0
            ? (i32)((i64)w->browser_scroll * rng / max_sc) : 0);
        gfx_rect(sb_x, cont_y, 7, cont_h, COL_SURFACE2);
        gfx_rect_rounded(sb_x + 1, sb_y, 5, sb_h, 3, COL_DIM);
    }

    /* Capture the page area for reuse -- only when it is wholly inside what is
     * being drawn to, or the missing part would be wrong once the window moves. */
    w->bview_valid = false;
    if (cacheable && cr.x >= gfx_tx0() && cont_y >= gfx_ty0() && cr.w > 0 && cont_h > 0 &&
        cr.x + cr.w <= gfx_tx1() && cont_y + cont_h <= gfx_ty1()) {
        if (w->bview_px && (w->bview_rw != cr.w || w->bview_rh != cont_h)) {
            kfree(w->bview_px); w->bview_px = NULL;
        }
        if (!w->bview_px) w->bview_px = (u32 *)kmalloc((size_t)cr.w * (size_t)cont_h * 4u);
        if (w->bview_px) {
            gfx_snapshot_rect(cr.x, cont_y, cr.w, cont_h, w->bview_px);
            w->bview_w = w->bview_rw = cr.w; w->bview_h = w->bview_rh = cont_h; w->bview_scroll = w->browser_scroll;
            w->bview_ver = w->browser_content_ver; w->bview_theme = theme_id; w->bview_font = font_id;
            w->bview_valid = true;
        }
    }

    gfx_clear_clip();
menu:
    /* ── "..." menu: page tools and bookmarks ────────────────────── */
    if (s && s->menu_open) {
        i32 mw = 300, row = 40;
        u32 nb = w->browser_bm_count;
        i32 mh = 8 + 3 * row + 12 + ulh(0) + 8 + (nb ? (i32)nb * row : row) + 8;
        i32 mx = cr.x + cr.w - 12 - mw, my = cr.y + BROW_BAR_H - 4;
        gfx_shadow_soft(mx, my, mw, mh, 16);
        ui_pop(rect_make(mx, my, mw, mh));
        static const char *const items[3] = { "Find in page", "View source", "New Tab page" };
        static const char *const keys[3]  = { "Ctrl+F", "Ctrl+U", "" };
        static const u8 acts[3] = { BA_M_FIND, BA_M_SOURCE, BA_M_HOME };
        i32 iy = my + 8;
        for (u32 q = 0; q < 3; q++) {
            gfx_str_role(mx + 18, iy + (row - ulh(2)) / 2, items[q], p.ink, FONT_ROLE_UI, 2,
                         (q == 1 && w->browser_source_view) ? FONT_W_BOLD : FONT_W_REGULAR);
            i32 kw = gfx_str_role_width(keys[q], FONT_ROLE_UI, 0, FONT_W_REGULAR);
            gfx_str_role(mx + mw - 18 - kw, iy + (row - ulh(0)) / 2, keys[q], p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            bhit(s, rect_make(mx + 6, iy, mw - 12, row), acts[q], 0);
            iy += row;
        }
        gfx_hline(mx + 12, iy + 4, mw - 24, p.line);
        iy += 12;
        gfx_str_role(mx + 18, iy, "BOOKMARKS", p.muted, FONT_ROLE_UI, 0, FONT_W_BOLD);
        iy += ulh(0) + 8;
        if (!nb) {
            gfx_str_role_fit(mx + 18, iy + (row - ulh(1)) / 2, mw - 36, "None yet -- use the ribbon in the address bar",
                             p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
        for (u32 b = 0; b < nb; b++) {
            favicon(mx + 18, iy + (row - 18) / 2, 18, w->browser_bm_url[b], w->browser_bm_title[b]);
            gfx_str_role_fit(mx + 46, iy + (row - ulh(2)) / 2, mw - 46 - 44, w->browser_bm_title[b], p.ink, FONT_ROLE_UI, 2, FONT_W_REGULAR);
            ui_glyph(UI_GLYPH_CLOSE, mx + mw - 32, iy + (row - 14) / 2, 14, p.muted);
            bhit(s, rect_make(mx + 6, iy, mw - 50, row), BA_M_BM, (i32)b);
            bhit(s, rect_make(mx + mw - 40, iy, 34, row), BA_M_BM_DEL, (i32)b);
            iy += row;
        }
    }
}

/* ── Input ───────────────────────────────────────────────────────── */
void app_browser_key(window_t *w, char c) {
    extern bool keyboard_ctrl_held(void);
    if (c == 27 && w->browser_page && web_page_fullscreen(w->browser_page) && !w->browser_url_active) {
        browser_js_call(exit_fs_cb, w->browser_page); w->bview_valid = false; return;
    }

    if (s_vid.on && s_vid.inst == w->instance_id && !w->browser_url_active && !w->browser_find_active) {
        if (c == 27 && s_vid.full && !s_vid.direct) { s_vid.full = false; return; }
        if (c == 27 && w->browser_page && web_page_fullscreen(w->browser_page)) { browser_js_call(exit_fs_cb, w->browser_page); w->bview_valid = false; return; }
        if (c == ' ' && s_vid.full) { media_toggle_pause(); s_vid.move_ms = timer_ms(); return; }
        /* CareOS's own player (not a page's): F full screen, M sound, + / - volume */
        if (!s_vid.page_ui && !(w->browser_page && web_page_focused(w->browser_page))) {
            media_status_t ms; media_status(&ms);
            bool live = ms.token == s_vid.token && (ms.active || ms.loading);
            if (live && (c == 'f' || c == 'F') && !s_vid.direct) { s_vid.full = !s_vid.full; s_vid.move_ms = timer_ms(); return; }
            if (live && (c == 'm' || c == 'M')) { media_set_muted(!ms.muted); s_vid.move_ms = timer_ms(); return; }
            if (live && (c == '+' || c == '=' || c == '-')) {
                i32 v = (i32)ms.volume + (c == '-' ? -10 : 10);
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                media_set_volume((u8)v);
                if (ms.muted && v > 0) media_set_muted(false);
                s_vid.move_ms = timer_ms();
                return;
            }
        }
    }
    if (c == 27 && w->browser_loading && !w->browser_url_active && !w->browser_find_active) {
        browser_fetch_cancel(w->instance_id);
        w->browser_loading = false;
        kstrcpy(g_status, "Stopped");
        return;
    }

    /* Find bar mode */
    if (w->browser_find_active) {
        if (c == 27) { w->browser_find_active = false; return; }
        if (c == '\n') {
            if (w->browser_find_count > 0)
                w->browser_find_cur = (w->browser_find_cur + 1) % w->browser_find_count;
            return;
        }
        if (c == '\b' && w->browser_find_len > 0)
            w->browser_find_buf[--w->browser_find_len] = '\0';
        else if (c >= 32 && c < 127 && w->browser_find_len < 63) {
            w->browser_find_buf[w->browser_find_len++] = c;
            w->browser_find_buf[w->browser_find_len]   = '\0';
        }
        /* Recount */
        w->browser_find_count = 0; w->browser_find_cur = 0;
        u32 pl = (u32)kstrlen(w->browser_find_buf);
        u32 clen = (u32)kstrlen(w->browser_content);
        if (pl > 0) {
            for (u32 i = 0; i + pl <= clen; i++) {
                if (kstrncmp(w->browser_content + i, w->browser_find_buf, pl) == 0)
                    w->browser_find_count++;
            }
        }
        return;
    }

    /* Ctrl+Tab: next tab (kept pages make this instant). */
    if (c == '\t' && keyboard_ctrl_held() && !w->browser_url_active) {
        if (w->browser_tab_count > 1)
            browser_switch_tab(w, (w->browser_tab_sel + 1) % w->browser_tab_count);
        return;
    }

    /* Ctrl shortcuts. The control code itself (Ctrl+L = 12, ...) is the
     * evidence of Ctrl: keys are queued, and by the time this runs the user
     * may already have released Ctrl, which made keyboard_ctrl_held() drop
     * shortcuts. None of these codes can be typed any other way. */
    if (c == 4 || c == 6 || c == 12 || c == 18 || c == 20 || c == 21 || c == 23) {
        if (c == 6) { /* Ctrl+F */
            w->browser_find_active = true;
            w->browser_find_buf[0] = '\0'; w->browser_find_len = 0;
            w->browser_find_count  = 0; w->browser_find_cur = 0;
            return;
        }
        if (c == 4) { /* Ctrl+D -- bookmark this page (again: remove) */
            bookmark_toggle(w);
            return;
        }
        if (c == 20) { /* Ctrl+T — new tab */
            browser_open_tab(w);
            return;
        }
        if (c == 23) { /* Ctrl+W — close tab */
            browser_close_tab(w, w->browser_tab_sel);
            return;
        }
        if (c == 21) { /* Ctrl+U — source view */
            w->browser_source_view = !w->browser_source_view;
            return;
        }
        if (c == 12) { /* Ctrl+L — focus address bar with a fresh, empty URL */
            if (!w->browser_url_active) {
                kstrncpy(s_url_before_edit, w->browser_url, BROW_URL_MAX - 1);
                s_url_before_edit[BROW_URL_MAX - 1] = '\0';
            }
            w->browser_url_active = true;
            w->browser_find_active = false;
            w->browser_url[0] = '\0';
            return;
        }
        if (c == 18) { /* Ctrl+R — reload */
            if (w->browser_url_active) {   /* reload what is loaded, not the draft */
                kstrncpy(w->browser_url, s_url_before_edit, BROW_URL_MAX - 1);
                w->browser_url_active = false;
            }
            if (w->browser_url[0]) app_browser_navigate(w, w->browser_url);
            return;
        }
    }

    /* URL bar editing */
    if (w->browser_url_active) {
        if (c == '\n') { w->browser_url_active = false; smart_navigate(w, w->browser_url); return; }
        if (c == 27)   {   /* cancel: put back the page's URL if Ctrl+L cleared it */
            w->browser_url_active = false;
            if (!w->browser_url[0] && s_url_before_edit[0])
                kstrncpy(w->browser_url, s_url_before_edit, BROW_URL_MAX - 1);
            return;
        }
        if (c >= 32 && c < 127 && !kstrncmp(w->browser_url, "about:", 6)) {   /* typing replaces about:home */
            w->browser_url[0] = '\0'; w->cursor_pos = w->sel_anchor = 0;
        }
        tedit_t t = url_te(w);
        if (c == 0x03 || c == 0x18) clip_set_source(APP_BROWSER);
        tedit_key(&t, c, te_mods());
        clip_set_source(APP_NONE);
        url_te_store(w, &t);
        return;
    }

    /* A focused form control on the page takes the keystroke. */
    if (w->browser_page && web_page_focused(w->browser_page)) {
        u32 k = 0;
        if (c == '\b') k = WEB_KEY_BACKSPACE;
        else if (c == '\n') k = WEB_KEY_ENTER;
        else if (c == '\t') k = WEB_KEY_TAB;
        else if (c == 27) k = WEB_KEY_ESCAPE;
        else if ((u8)c >= 32 && (u8)c < 127) k = (u8)c;
        if (k) {
            char abs[1024];
            if (engine_key(w->browser_page, k, abs, sizeof abs) == WEB_ACT_NAVIGATE) {
                w->browser_push_history = true;
                w->browser_autohttps = false;
                app_browser_navigate(w, abs);
            }
            return;
        }
    }

    /* Nothing focused: the page's scripts hear the key first (a player's
     * space / k / f / arrows); what they leave alone scrolls. */
    if (w->browser_page && !w->browser_url_active && !w->browser_find_active) {
        u32 k = 0;
        if (c == '\b') k = WEB_KEY_BACKSPACE;
        else if (c == '\n') k = WEB_KEY_ENTER;
        else if (c == '\t') k = WEB_KEY_TAB;
        else if (c == 27) k = WEB_KEY_ESCAPE;
        else if ((u8)c >= 32 && (u8)c < 127) k = (u8)c;
        if (k) {
            char abs[1024];
            int r = engine_key_unfocused(w->browser_page, k, abs, sizeof abs);
            if (r == WEB_ACT_NAVIGATE) {
                w->browser_push_history = true;
                w->browser_autohttps = false;
                app_browser_navigate(w, abs);
                return;
            }
            if (r == WEB_ACT_REPAINT) return;                /* the page took it */
        }
    }

    /* Scroll */
    if (c == ' ' || c == '\n') w->browser_scroll += FH * 10;
    else if (c == '\b')        w->browser_scroll -= FH * 10;
    else if (c == 'j')         w->browser_scroll += FH * 3;
    else if (c == 'k')         w->browser_scroll -= FH * 3;
    else if ((u8)c == KEY_NAV_DOWN) w->browser_scroll += FH * 3;
    else if ((u8)c == KEY_NAV_UP)   w->browser_scroll -= FH * 3;
    else if ((u8)c == KEY_NAV_HOME) w->browser_scroll = 0;
    else if ((u8)c == KEY_NAV_PGDN) w->browser_scroll += FH * 20;
    else if ((u8)c == KEY_NAV_PGUP) w->browser_scroll -= FH * 20;
    else if ((u8)c == KEY_NAV_END)  w->browser_scroll = 0x3FFFFFFF;   /* clamped by the next render */
    if (w->browser_scroll < 0) w->browser_scroll = 0;
}

void app_browser_scroll(window_t *w, i32 delta) {
    w->browser_scroll -= delta * FH * 3;
    if (w->browser_scroll < 0) w->browser_scroll = 0;
}

typedef struct { web_page_t *pg; int x, y, r; } hover_req_t;
static void hover_cb(void *a) { hover_req_t *q = a; q->r = web_page_hover(q->pg, q->x, q->y); }

/* The pointer over the page: :hover styles and mouseover/mouseenter/mousemove for scripts, at most
   ~12 times a second (each change restyles the page). */
void app_browser_hover(window_t *w, i32 x, i32 y) {
    static u32 last_ms; static i32 lx = -1, ly = -1;
    if (!w->browser_page || (x == lx && y == ly)) return;
    u32 now = (u32)timer_ms();
    if (now - last_ms < 80) return;
    rect_t cr = wm_client_rect(w);
    i32 top = browser_fs_on(w) ? cr.y : cr.y + BROW_BAR_H;
    if (y < top || x < cr.x || x >= cr.x + (i32)cr.w || y >= cr.y + (i32)cr.h) return;
    last_ms = now; lx = x; ly = y;
    hover_req_t q = { w->browser_page, x - cr.x, y - top + w->browser_scroll, 0 };
    browser_js_call(hover_cb, &q);
    if (q.r) wm_touch(w);
}

typedef struct { web_page_t *pg; int x, y, dy, r; } wheel_req_t;
static void wheel_cb(void *a) { wheel_req_t *q = a; q->r = web_page_wheel(q->pg, q->x, q->y, q->dy); }

/* The wheel over the page: a scroll box under the pointer (a chat, a sidebar, a code block) or a
   script that handles wheel events takes it first; otherwise the page scrolls. */
void app_browser_wheel(window_t *w, i32 x, i32 y, i32 delta) {
    if (w->browser_page) {
        rect_t cr = wm_client_rect(w);
        i32 top = browser_fs_on(w) ? cr.y : cr.y + BROW_BAR_H;
        if (y >= top) {
            wheel_req_t q = { w->browser_page, x - cr.x, y - top + w->browser_scroll, -delta * FH * 3, 0 };
            browser_js_call(wheel_cb, &q);
            if (q.r) { wm_touch(w); return; }
        }
    }
    app_browser_scroll(w, delta);
}

/* Dragging across the address bar selects. */
void app_browser_drag(window_t *w, i32 x, i32 y) {
    (void)y;
    if (!w->browser_url_active || !w->text_drag) return;
    tedit_t t = url_te(w);
    tedit_drag(&t, url_pos_at(w, x), (const tdrag_t *)&w->tdrag);
    url_te_store(w, &t);
}

/* Right-click on the address bar: the text menu. */
bool app_browser_rclick(window_t *w, i32 x, i32 y) {
    bstate_t *s = bst(w);
    if (!s) return false;
    bool on_bar = false;
    for (u32 i = 0; i < s->nhits; i++)
        if (s->hits[i].act == BA_URL && rect_contains(s->hits[i].r, x, y)) { on_bar = true; break; }
    if (!on_bar) return false;
    begin_url_edit(w, false);
    tedit_t t = url_te(w);
    textmenu_open(w, x, y, TM_EDITABLE | (tedit_has_sel(&t) ? TM_HAS_SEL : 0) |
                           (tedit_can_undo(&t) ? TM_UNDO : 0) | (tedit_can_redo(&t) ? TM_REDO : 0));
    return true;
}

void app_browser_click(window_t *w, i32 x, i32 y) {
    bstate_t *s = bst(w);
    if (!s) return;
    if (browser_fs_on(w)) {
        rect_t fr = wm_client_rect(w);
        if (video_click(w, x, y)) return;
        if (w->browser_page) {
            char abs[1024];
            int r = engine_click(w->browser_page, x - fr.x, y - fr.y + w->browser_scroll, abs, sizeof abs);
            if (r == WEB_ACT_NAVIGATE) { w->browser_push_history = true; w->browser_autohttps = false; app_browser_navigate(w, abs); }
        }
        return;
    }
    bool was_menu = s->menu_open;
    for (u32 i = s->nhits; i-- > 0;) {
        const bhit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        bool menu_item = h->act >= BA_M_FIND && h->act <= BA_M_BM_DEL;
        if (was_menu && !menu_item && h->act != BA_MENU) { s->menu_open = false; return; }
        s->menu_open = false;
        if (h->act != BA_URL && h->act != BA_HOME_SEARCH && h->act != BA_ADD_SITE && w->browser_url_active) {
            w->browser_url_active = false;
            if (s_url_before_edit[0]) kstrncpy(w->browser_url, s_url_before_edit, BROW_URL_MAX - 1);
        }
        switch (h->act) {
        case BA_BACK:
            if (w->browser_history_pos > 0) {
                w->browser_history_pos--;
                app_browser_navigate(w, w->browser_history[w->browser_history_pos]);
            }
            break;
        case BA_FWD:
            if (w->browser_history_pos + 1 < w->browser_history_count) {
                w->browser_history_pos++;
                app_browser_navigate(w, w->browser_history[w->browser_history_pos]);
            }
            break;
        case BA_RELOAD:   w->browser_scroll = 0; app_browser_navigate(w, w->browser_url); break;
        case BA_URL:
            if (w->browser_url_active) {
                tedit_t t = url_te(w);
                tedit_click(&t, url_pos_at(w, x), gui_click_count(x, y), keyboard_shift_held(), (tdrag_t *)&w->tdrag);
                url_te_store(w, &t);
                w->text_drag = true;
            } else begin_url_edit(w, false);
            break;
        case BA_BOOKMARK: bookmark_toggle(w); break;
        case BA_MENU:     s->menu_open = !was_menu; break;
        case BA_M_FIND:
            w->browser_find_active = true;
            w->browser_find_buf[0] = '\0'; w->browser_find_len = 0;
            w->browser_find_count  = 0; w->browser_find_cur = 0;
            break;
        case BA_M_SOURCE: w->browser_source_view = !w->browser_source_view; break;
        case BA_M_HOME:   app_browser_navigate(w, "about:home"); break;
        case BA_M_BM:     if ((u32)h->arg < w->browser_bm_count) smart_navigate(w, w->browser_bm_url[h->arg]); break;
        case BA_M_BM_DEL: bookmark_remove(w, (u32)h->arg); break;
        case BA_MEDIA_PAUSE: media_toggle_pause(); break;
        case BA_MEDIA_STOP:  media_stop(); break;
        case BA_HOME_SEARCH:
            if (h->arg == 1 && w->browser_url_active && w->browser_url[0]) {
                w->browser_url_active = false;
                smart_navigate(w, w->browser_url);
            } else begin_url_edit(w, true);
            break;
        case BA_ADD_SITE:
            begin_url_edit(w, true);
            notify_push("Browser", "Open a site, then click the ribbon in the address bar to pin it here.", COL_ACCENT);
            break;
        default: break;
        }
        return;
    }
    if (was_menu) { s->menu_open = false; return; }

    /* content area */
    rect_t cr = wm_client_rect(w);
    i32 cont_y = cr.y + BROW_BAR_H;
    if (y < cont_y) return;
    if (w->browser_url_active) {
        w->browser_url_active = false;
        if (s_url_before_edit[0]) kstrncpy(w->browser_url, s_url_before_edit, BROW_URL_MAX - 1);
    }
    const blink_t *links = (const blink_t *)w->browser_links;
    i32 lx = x - (w->rect.x - w->browser_links_wx), ly = y - (w->rect.y - w->browser_links_wy);
    for (u32 i = 0; links && i < w->browser_nlinks; i++) {
        const blink_t *l = &links[i];
        if (lx>=l->x&&lx<l->x+l->w&&ly>=l->y&&ly<l->y+l->h) {
            /* Resolve relative / protocol-relative hrefs against this page. */
            char abs[512]; http_url_resolve(w->browser_url, l->url, abs, sizeof(abs));
            w->browser_push_history = true;
            w->browser_autohttps = false;
            app_browser_navigate(w, abs);
            return;
        }
    }
    if (video_click(w, x, y)) return;
    if (w->browser_page) {
        char murl[BROW_URL_MAX];
        void *mel = NULL;
        int mk = web_page_media_at(w->browser_page, x - cr.x, y - cont_y + w->browser_scroll, murl, sizeof murl, &mel);
        if (mk == 2 && mel && !web_page_el_has_attr(w->browser_page, mel, "controls") && web_page_has_scripts(w->browser_page)) mk = 0;   /* the page's own player */
        if (mk == 1 && murl[0]) {
            char t[96], msg[140];
            media_title_from_url(murl, t, sizeof t);
            media_play_url(murl, t);
            ksprintf(msg, "Playing %s", t);
            notify_push("Browser", msg, COL_ACCENT);
            return;
        }
        if (mk == 2) {
            if (murl[0] && !kstrncmp(murl, "http", 4)) { video_start(w, murl, web_page_video_index(w->browser_page, mel), false); return; }
            notify_push("Browser", "This video has no format CareOS can play (it plays MP4, WebM and Ogg files)", g_theme->warning);
            return;
        }
        /* links, buttons, form controls (focus / toggle / submit) */
        char abs[1024];
        int r = engine_click(w->browser_page, x - cr.x, y - cont_y + w->browser_scroll,
                               abs, sizeof(abs));
        if (r == WEB_ACT_NAVIGATE) {
            w->browser_push_history = true;
            w->browser_autohttps = false;
            app_browser_navigate(w, abs);
        }
    }
}

/* Save the file the fetch worker is holding into the user's Downloads folder and
 * say so on a small page (Back returns to where the link was). */
static void browser_download(window_t *w, const char *url) {
    u8 *data = NULL; u32 len = 0;
    char name[64], shown[200];
    bool ok = false;
    /* the name: the last part of the path, kept to safe characters */
    const char *e = url;
    while (*e && *e != '?' && *e != '#') e++;
    const char *s = e;
    while (s > url && s[-1] != '/') s--;
    u32 nl = 0;
    for (const char *c = s; c < e && nl < sizeof name - 8; c++)
        name[nl++] = ((*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || *c == '.' || *c == '-' || *c == '_') ? *c : '_';
    name[nl] = '\0';
    if (!nl || name[0] == '.') kstrcpy(name, "download");
    char dir[96]; careflow_downloads_path(dir);
    const char *kind = NULL;
    if (browser_fetch_take_download(&data, &len)) kind = adec_sniff(data, len);
    if (kind && (!kstrcmp(kind, "MP4 / AAC") || !kstrcmp(kind, "WebM") || !kstrcmp(kind, "Ogg"))) {
        /* a video (or a sound in a video's wrapping): a page that plays it, streamed */
        kfree(data);
        video_page(w, url);
        return;
    }
    if (kind && (!kstrcmp(kind, "Opus") || !kstrcmp(kind, "Ogg Vorbis") || !kstrcmp(kind, "AAC"))) kind = "MP3";   /* plays like one: through the player */
    if (kind && (!kstrcmp(kind, "WAV") || !kstrcmp(kind, "FLAC") || !kstrcmp(kind, "MP3"))) {
        /* something CareOS can play: play it instead of saving it */
        char t[96];
        media_title_from_url(url, t, sizeof t);
        if (len >= BF_DOC_LIMIT - 65536) { kfree(data); media_play_url(url, t); }   /* cut at the page limit: fetch it whole */
        else media_play_buffer(data, len, t);
        ksprintf(w->browser_content,
                 "<html><head><title>%s</title></head><body style=\"font-family:sans-serif;margin:48px;color:#333\">"
                 "<h1 style=\"font-weight:600\">Now playing</h1><p><b>%s</b> (%s)</p>"
                 "<p style=\"color:#777\">Pause and stop are at the bottom of this window. It keeps playing if you go to another page.</p></body></html>",
                 t, t, kind);
        kstrncpy(w->browser_title, t, 127);
        w->browser_content_ver++;
        browser_engine_load(w, url, w->browser_content, (u32)kstrlen(w->browser_content));
        kstrcpy(g_status, "Ready");
        if (w->browser_push_history) { history_push(w, url); w->browser_push_history = false; }
        w->browser_loading = false;
        return;
    }
    if (data) {
        fs_node_t *d = vfs_resolve_path(dir);
        if (d && d->type == FS_DIR) {
            char base[64]; kstrcpy(base, name);
            for (u32 k = 1; vfs_find(d, name) && k < 100; k++) ksprintf(name, "%u-%s", k, base);
            fs_node_t *f = vfs_mkfile(d, name);
            if (f) { vfs_write(f, (const char *)data, len); ok = f->size == len; }
        }
        kfree(data);
    }
    if (ok && kind) { ksprintf(shown, "CareOS can't play %s yet: saved %s to Downloads", kind, name); notify_push("Browser", shown, g_theme->warning); }
    else if (ok) { ksprintf(shown, "Saved %s to Downloads", name); notify_push("Browser", shown, g_theme->success); }
    else notify_push("Browser", "The download could not be saved", g_theme->error);
    ksprintf(w->browser_content,
             "<html><head><title>Download</title></head><body style=\"font-family:sans-serif;margin:48px;color:#333\">"
             "<h1 style=\"font-weight:600\">%s</h1><p><b>%s</b>, %u KB, is in %s.</p>"
             "<p style=\"color:#777\">Open it from Files. Back returns to the page you were on.</p></body></html>",
             !ok ? "Download failed" : kind ? "CareOS can't play this yet, so it was saved" : "Downloaded", name, (len + 1023) / 1024, dir);
    kstrcpy(w->browser_title, "Download");
    w->browser_content_ver++;
    browser_engine_load(w, url, w->browser_content, (u32)kstrlen(w->browser_content));
    kstrcpy(g_status, ok ? "Download complete" : "Failed: download");
    if (w->browser_push_history) { history_push(w, url); w->browser_push_history = false; }
    w->browser_loading = false;
}

/* Called every GUI loop iteration for a browser window that is loading:
 * applies the finished fetch, or notices the fetch was superseded. */
#ifdef CAREOS_QA_WEB
#include "qa_web.inc"
#endif
void app_browser_tick(window_t *w) {
#ifdef CAREOS_QA_WEB
    qa_web_tick(w);
#endif
    if (w->browser_page && !w->browser_loading) {
        /* Progressive load: the scripted build of this page is ready. */
        web_page_t *up = NULL;
        if (browser_fetch_take_update(w->instance_id, w->browser_tab_sel, &up)) {
            browser_fetch_release_page(w->browser_page);
#ifdef CAREOS_QA_WEB
            g_qa_updates++; serial_write("[qa-web] page replaced by its scripted build\n");
#endif
            w->browser_page = up;
            w->bview_valid = false;
        }
        browser_js_call(js_step_cb, w->browser_page);   /* timers; may restyle */
        video_tick(w);
        browser_fs_sync(w);
        {   /* images a script added since load (thumbnails): fetch them in the background */
            static u32 last_img_check;
            if (timer_ms() - last_img_check > 400) {
                last_img_check = timer_ms();
                if (web_page_images_pending(w->browser_page) > 0) browser_fetch_more_images(w->browser_page);
            }
        }
        int sy = web_page_take_scroll(w->browser_page);
        if (sy >= 0) w->browser_scroll = sy;
        const char *title = web_page_title(w->browser_page);
        if (title[0]) kstrncpy(w->browser_title, title, 127);
        char dest[1024];
        if (web_page_take_navigation(w->browser_page, dest, sizeof dest)) {
            w->browser_push_history = true;
            w->browser_autohttps = false;
            app_browser_navigate(w, dest);
        }
    }
    if (!w->browser_loading) return;
    char url[512]; int n = 0;
    web_page_t *pg = NULL;
    if (!browser_fetch_take(w->instance_id, w->browser_tab_sel, url, sizeof url, &n, &pg)) {
        if (!browser_fetch_busy(w->instance_id, w->browser_tab_sel)) {
            w->browser_loading = false;          /* another window/tab took the worker */
            kstrcpy(g_status, "Stopped");
        }
        return;
    }
    char host[128] = {0};
    const char *h = url;
    if (!kstrncmp(url, "https://", 8)) h = url + 8;
    else if (!kstrncmp(url, "http://", 7)) h = url + 7;
    for (u32 i = 0; i < 127 && h[i] && h[i] != '/'; i++) host[i] = h[i];
    if (n == -2) {                                   /* a file, not a page: into Downloads */
        browser_download(w, url);
        return;
    }
    if (n <= 0 && !kstrncmp(url, "https://", 8) && g_tls_cert_host[0] && !kstrcmp(g_tls_cert_host, host)) {
        /* The certificate did not check out: say so and stop. Never fall back
         * to plain HTTP here; that is exactly what an impostor would want. */
        extern char g_net_diag[];
        if (pg) browser_fetch_release_page(pg);
        const char *why = !kstrncmp(g_net_diag, "Certificate: ", 13) ? g_net_diag + 13 : "its certificate could not be checked";
        kstrncpy(s_cert_url, url, BROW_URL_MAX - 1); s_cert_url[BROW_URL_MAX - 1] = '\0';
        kstrcpy(s_cert_host, host);
        s_cert_inst = w->instance_id;
        ksprintf(w->browser_content,
                 "<html><head><title>Not private</title></head><body style='font-family:sans-serif;margin:48px;color:#333;max-width:640px'>"
                 "<h1 style='font-weight:600;color:#b3261e'>This connection is not private</h1>"
                 "<p>CareOS could not confirm that this is really <b>%s</b>: %s.</p>"
                 "<p>Someone on the network may be pretending to be this site, or the site is set up wrongly. "
                 "Do not type passwords or card numbers here.</p>"
                 "<p style='color:#777;margin-top:32px'>If you understand the risk: "
                 "<a href='about:proceed'>open %s anyway</a>. The choice lasts until you sign out.</p></body></html>",
                 host, why, host);
        kstrcpy(w->browser_title, "Not private");
        w->browser_content_ver++;
        browser_engine_load(w, url, w->browser_content, (u32)kstrlen(w->browser_content));
        ksprintf(g_status, "Not private: %s", host);
        w->browser_loading = false;
        w->browser_push_history = false;
        w->browser_autohttps = false;
        return;
    }
    if (n <= 0) {
        if (pg) browser_fetch_release_page(pg);
        if (w->browser_autohttps && !kstrncmp(url, "https://", 8)) {
            /* Typed a bare domain and HTTPS failed: try plain HTTP. */
            char alt[512]; ksprintf(alt, "http://%s", url + 8);
            w->browser_autohttps = false;
            s_redirecting = true; app_browser_navigate(w, alt); s_redirecting = false;
            return;
        }
        /* g_net_diag describes the last TLS attempt; for plain HTTP use the
         * TCP layer's error so a fallback shows why IT failed. */
        extern char g_net_diag[];
        const char *err = net_last_error();
        bool tls = !kstrncmp(url, "https://", 8);
        const char *why = (tls && g_net_diag[0]) ? g_net_diag
                        : (err && err[0]) ? err : "No response (timeout)";
        ksprintf(w->browser_content,
                 "<html><body style='font-family:sans-serif;margin:48px;color:#333'>"
                 "<h1 style='font-weight:600'>Can't reach this page</h1>"
                 "<p>Could not load <b>%s</b>.</p><p style='color:#777'>%s</p></body></html>",
                 host, why);
        kstrcpy(w->browser_title, "Error");
        w->browser_content_ver++;
        browser_engine_load(w, url, w->browser_content, (u32)kstrlen(w->browser_content));
        ksprintf(g_status, "Failed: %s", host);
        w->browser_loading = false;
        w->browser_push_history = false;
        return;
    }
    /* Success. The final URL may differ after redirects. */
    kstrncpy(w->browser_url, url, BROW_URL_MAX - 1);
    const char *body = browser_fetch_buffer();
    u32 blen = (u32)kstrlen(body);
    if (blen >= BROW_CONT_MAX) blen = BROW_CONT_MAX - 1;
    kmemcpy(w->browser_content, body, blen);       /* source view / legacy renderer */
    w->browser_content[blen] = '\0';
    w->browser_content_ver++;
    browser_engine_drop(w);
    w->browser_page = pg;                          /* NULL: legacy text renderer */
    w->browser_title[0] = '\0';
    if (pg && web_page_title(pg)[0]) kstrncpy(w->browser_title, web_page_title(pg), 127);
    else extract_title(w->browser_content, w->browser_title, 127);
    if (!w->browser_title[0]) kstrncpy(w->browser_title, host, 127);
    /* #fragment: jump to the anchor */
    const char *frag = kstrchr(url, '#');
    if (pg && frag && frag[1]) {
        int ay = web_page_anchor_y(pg, frag + 1);
        if (ay >= 0) w->browser_scroll = ay;
    }
    browser_save_tab(w);
    ksprintf(g_status, "%s  %d KB%s", host, n / 1024,
             kstrncmp(url, "https://", 8) == 0 ? " (HTTPS)" : "");
    if (w->browser_push_history) { history_push(w, url); w->browser_push_history = false; }
    w->browser_loading = false;
}

void app_browser_open_url(window_t *w, const char *url) { smart_navigate(w, url); }

void app_browser_close(window_t *w) { browser_engine_drop(w); }

/* -- Clipboard (central Ctrl+C / X / V dispatch, see gui/clipboard.h) ------------ */
bool app_browser_clip_copy(window_t *w, bool cut) {
    if (w->browser_url_active) {                 /* the address bar's own selection */
        tedit_t t = url_te(w);
        bool ok = cut ? tedit_cut(&t) : tedit_copy(&t);
        url_te_store(w, &t);
        if (ok) return true;
    }
    const char *u = w->browser_url_active ? w->browser_url : w->browser_url;
    if (!u[0]) return false;
    return clip_set_text(u, (u32)kstrlen(u), false);
}

bool app_browser_clip_paste(window_t *w) {
    u32 pl = 0; const char *pt = clip_text(&pl);
    if (!pt || !pl) return false;
    char line[256]; u32 n = 0;
    while (n < pl && n < 255 && pt[n] != '\n' && pt[n] != '\r') { line[n] = pt[n]; n++; }
    line[n] = '\0';
    if (!n) return false;
    if (w->browser_find_active) {
        for (u32 i = 0; i < n && w->browser_find_len < 63; i++)
            if (line[i] >= 32 && line[i] < 127) w->browser_find_buf[w->browser_find_len++] = line[i];
        w->browser_find_buf[w->browser_find_len] = '\0';
        return true;
    }
    if (w->browser_url_active) {
        tedit_t t = url_te(w);
        tedit_insert(&t, line, n);
        url_te_store(w, &t);
        return true;
    }
    smart_navigate(w, line);         /* pasting outside the bar goes to the address */
    return true;
}
