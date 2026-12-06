/* web/engine/forms.c -- form controls: focus, typing, toggles, submission.
 *
 * Live values are written back to the DOM (`value` / `checked` / `selected`
 * attributes) so submission -- and, later, scripts -- see what the user
 * typed. GET forms become a URL; POST forms hand their body to the embedder
 * (web_take_post_body). This comment once said: the CareOS network stack has no POST,
 * and the forms that matter here (search boxes) accept GET. */
#include "engine.h"
#include <stdio.h>

enum { RK_IMG = 0, RK_INPUT, RK_CHECK, RK_RADIO, RK_SELECT, RK_TEXTAREA };

static const char *attr(lxb_dom_element_t *el, const char *name, size_t *len) {
    size_t l = 0;
    const lxb_char_t *v = lxb_dom_element_get_attribute(el, (const lxb_char_t *)name, strlen(name), &l);
    if (len) *len = l;
    return (const char *)v;
}

static bool has_attr(lxb_dom_element_t *el, const char *name) {
    return lxb_dom_element_has_attribute(el, (const lxb_char_t *)name, strlen(name));
}

static void set_attr(lxb_dom_element_t *el, const char *name, const char *v, size_t n) {
    lxb_dom_element_set_attribute(el, (const lxb_char_t *)name, strlen(name), (const lxb_char_t *)v, n);
}

static void del_attr(lxb_dom_element_t *el, const char *name) {
    lxb_dom_element_remove_attribute(el, (const lxb_char_t *)name, strlen(name));
}

static bool type_is(lxb_dom_element_t *el, const char *t) {
    size_t l; const char *v = attr(el, "type", &l);
    if (!v || !l) return w_ieq(t, "text");
    return w_ieqn(v, l, t);
}

static bool is_text_input(lxb_dom_element_t *el) {
    uintptr_t tag = lxb_dom_element_tag_id(el);
    if (tag == LXB_TAG_TEXTAREA) return true;
    if (tag != LXB_TAG_INPUT) return false;
    static const char *t[] = { "text", "search", "email", "url", "tel", "password", "number", NULL };
    size_t l; const char *v = attr(el, "type", &l);
    if (!v || !l) return true;
    for (int i = 0; t[i]; i++) if (w_ieqn(v, l, t[i])) return true;
    return false;
}

/* The box that renders element el, or NULL. */
static box_t *box_for_el(box_t *b, lxb_dom_element_t *el, int depth) {
    if (!b || depth > 500) return NULL;
    if (b->el == el && b->kind != K_TEXT) return b;
    for (box_t *c = b->first; c; c = c->next) {
        box_t *r = box_for_el(c, el, depth + 1);
        if (r) return r;
    }
    return NULL;
}

static lxb_dom_element_t *closest(lxb_dom_element_t *el, uintptr_t tag) {
    for (lxb_dom_node_t *n = lxb_dom_interface_node(el); n; n = n->parent)
        if (n->type == LXB_DOM_NODE_TYPE_ELEMENT && lxb_dom_node_tag_id(n) == tag)
            return lxb_dom_interface_element(n);
    return NULL;
}

/* ---- control value <-> box display ---- */

static char *dup_arena(page_t *pg, const char *s, size_t n) {
    char *d = (char *)pg_alloc(pg, n + 1);
    if (d) { memcpy(d, s, n); d[n] = 0; }
    return d;
}

/* Current text of a text control (value attribute, else textarea content). */
static char *control_value(lxb_dom_element_t *el, size_t *len) {
    size_t l = 0;
    const char *v = attr(el, "value", &l);
    if (v || lxb_dom_element_tag_id(el) != LXB_TAG_TEXTAREA) {
        char *r = w_strndup(v ? v : "", v ? l : 0);
        if (len) *len = v ? l : 0;
        return r;
    }
    lxb_char_t *t = lxb_dom_node_text_content(lxb_dom_interface_node(el), &l);
    char *r = w_strndup(t ? (const char *)t : "", t ? l : 0);
    if (t) lxb_dom_document_destroy_text(lxb_dom_interface_node(el)->owner_document, t);
    if (len) *len = t ? l : 0;
    return r;
}

static void sync_box(page_t *pg, box_t *b) {
    lxb_dom_element_t *el = b->el;
    if (!el) return;
    if (b->rkind == RK_CHECK || b->rkind == RK_RADIO) {
        b->alt = has_attr(el, "checked") ? "x" : NULL;
        return;
    }
    size_t l = 0;
    char *v = control_value(el, &l);
    if (!v) return;
    if (l) {
        if (lxb_dom_element_tag_id(el) == LXB_TAG_INPUT && type_is(el, "password")) {
            char *s = (char *)pg_alloc(pg, l + 1);
            if (s) { memset(s, '*', l); s[l] = 0; }
            b->alt = s;
        } else b->alt = dup_arena(pg, v, l);
        b->colspan = 0;
    } else {
        size_t pl; const char *ph = attr(el, "placeholder", &pl);
        b->alt = ph && pl ? dup_arena(pg, ph, pl) : NULL;
        b->colspan = ph && pl ? 1 : 0;
    }
    free(v);
}

/* ---- submission ---- */

typedef struct { char *s; size_t n, cap; } qbuf_t;

static void q_put(qbuf_t *q, const char *s, size_t n) {
    if (q->n + n * 3 + 2 > q->cap) {
        size_t nc = (q->cap + n * 3 + 64) * 2;
        char *ns = (char *)realloc(q->s, nc);
        if (!ns) return;
        q->s = ns; q->cap = nc;
    }
    memcpy(q->s + q->n, s, n); q->n += n; q->s[q->n] = 0;
}

static void q_enc(qbuf_t *q, const char *s, size_t n) {
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        char t[3];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '*') { t[0] = (char)c; q_put(q, t, 1); }
        else if (c == ' ') q_put(q, "+", 1);
        else { t[0] = '%'; t[1] = hex[c >> 4]; t[2] = hex[c & 15]; q_put(q, t, 3); }
    }
}

static void q_pair(qbuf_t *q, const char *k, size_t kn, const char *v, size_t vn) {
    if (q->n) q_put(q, "&", 1);
    q_enc(q, k, kn);
    q_put(q, "=", 1);
    q_enc(q, v, vn);
}

static void collect_fields(lxb_dom_node_t *n, lxb_dom_element_t *submitter, qbuf_t *q, int depth) {
    if (depth > 300) return;
    for (lxb_dom_node_t *c = n->first_child; c; c = c->next) {
        if (c->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        lxb_dom_element_t *el = lxb_dom_interface_element(c);
        uintptr_t tag = lxb_dom_node_tag_id(c);
        size_t nl; const char *name = attr(el, "name", &nl);
        bool named = name && nl && !has_attr(el, "disabled");
        if (tag == LXB_TAG_INPUT && named) {
            size_t vl; const char *v = attr(el, "value", &vl);
            if (type_is(el, "checkbox") || type_is(el, "radio")) {
                if (has_attr(el, "checked")) q_pair(q, name, nl, v ? v : "on", v ? vl : 2);
            } else if (type_is(el, "submit") || type_is(el, "image") || type_is(el, "button") || type_is(el, "reset")) {
                if (el == submitter) q_pair(q, name, nl, v ? v : "", v ? vl : 0);
            } else if (!type_is(el, "file")) {
                q_pair(q, name, nl, v ? v : "", v ? vl : 0);
            }
        } else if (tag == LXB_TAG_TEXTAREA && named) {
            size_t vl; char *v = control_value(el, &vl);
            q_pair(q, name, nl, v ? v : "", v ? vl : 0);
            free(v);
        } else if (tag == LXB_TAG_SELECT && named) {
            lxb_dom_element_t *pick = NULL, *first = NULL;
            for (lxb_dom_node_t *o = c->first_child; o; o = o->next) {
                lxb_dom_node_t *opts[2] = { o, NULL };
                if (lxb_dom_node_tag_id(o) == LXB_TAG_OPTGROUP) opts[0] = o->first_child;
                for (lxb_dom_node_t *p = opts[0]; p; p = (o == opts[0]) ? NULL : p->next) {
                    if (lxb_dom_node_tag_id(p) != LXB_TAG_OPTION) continue;
                    lxb_dom_element_t *oe = lxb_dom_interface_element(p);
                    if (!first) first = oe;
                    if (has_attr(oe, "selected")) pick = oe;
                }
            }
            if (!pick) pick = first;
            if (pick) {
                size_t vl; const char *v = attr(pick, "value", &vl);
                if (v) q_pair(q, name, nl, v, vl);
                else {
                    size_t tl = 0;
                    lxb_char_t *t = lxb_dom_node_text_content(lxb_dom_interface_node(pick), &tl);
                    q_pair(q, name, nl, t ? (const char *)t : "", t ? tl : 0);
                    if (t) lxb_dom_document_destroy_text(lxb_dom_interface_node(pick)->owner_document, t);
                }
            }
        } else if (tag == LXB_TAG_BUTTON && named && el == submitter) {
            size_t vl; const char *v = attr(el, "value", &vl);
            q_pair(q, name, nl, v ? v : "", v ? vl : 0);
        }
        if (c->first_child && tag != LXB_TAG_SELECT && tag != LXB_TAG_TEXTAREA)
            collect_fields(c, submitter, q, depth + 1);
    }
}

/* The body of the POST form submitted last, until the embedder takes it. */
static char *g_post_body;
static char  g_post_ref[1024];

char *web_take_post_body(char *referer, size_t cap) {
    char *b = g_post_body;
    g_post_body = NULL;
    if (referer && cap) snprintf(referer, cap, "%s", b ? g_post_ref : "");
    return b;
}

static int submit_core(page_t *pg, lxb_dom_element_t *form, lxb_dom_element_t *submitter, char *url, size_t cap, bool fire);
static int submit(page_t *pg, lxb_dom_element_t *form, lxb_dom_element_t *submitter, char *url, size_t cap) {
    return submit_core(pg, form, submitter, url, cap, true);
}

/* A script's form.submit() / requestSubmit() (which fired "submit" itself): the URL to go to. */
int web_form_submit(page_t *pg, lxb_dom_element_t *form, lxb_dom_element_t *submitter, char *url, size_t cap) {
    return submit_core(pg, form, submitter, url, cap, false);
}

static int submit_core(page_t *pg, lxb_dom_element_t *form, lxb_dom_element_t *submitter, char *url, size_t cap, bool fire) {
    if (!form) return WEB_ACT_NONE;
    if (pg->js && fire) {
        bool prevented = js_dispatch(pg->js, lxb_dom_interface_node(form), "submit");
        if (pg->js_dirty) {
            pg->js_dirty = 0;
            web_page_restyle_and_relayout(pg);
        }
        if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
        if (prevented) return WEB_ACT_REPAINT;
    }
    size_t al; const char *action = attr(form, "action", &al);
    if (submitter) {
        size_t fl; const char *fa = attr(submitter, "formaction", &fl);
        if (fa && fl) { action = fa; al = fl; }
    }
    char ref[1024], base[1024];
    snprintf(ref, sizeof ref, "%.*s", (int)(action ? (al < 1023 ? al : 1023) : 0), action ? action : "");
    if (strncmp(ref, "javascript:", 11) == 0) return WEB_ACT_NONE;
    url_resolve(pg->url, ref, base, sizeof base);
    size_t ml; const char *method = attr(form, "method", &ml);
    if (submitter) {
        size_t fl; const char *fm = attr(submitter, "formmethod", &fl);
        if (fm && fl) { method = fm; ml = fl; }
    }
    if (method && ml == 6 && strncasecmp(method, "dialog", 6) == 0) {   /* closes its <dialog>, goes nowhere */
        lxb_dom_element_t *d = closest(form, LXB_TAG_DIALOG);
        if (d) { del_attr(d, "open"); del_attr(d, "weave-modal"); pg->need_layout = 1; pg->generation++; }
        return WEB_ACT_REPAINT;
    }
    if (method && ml == 4 && strncasecmp(method, "post", 4) == 0 && g_web.request) {
        /* POST: the fields travel in the body and the action keeps its own query. */
        char *h = strchr(base, '#');
        if (h) *h = 0;
        qbuf_t pq = {0};
        collect_fields(lxb_dom_interface_node(form), submitter, &pq, 0);
        if (!pq.s) { pq.s = (char *)malloc(1); if (pq.s) pq.s[0] = 0; }
        free(g_post_body);
        g_post_body = pq.s;
        snprintf(g_post_ref, sizeof g_post_ref, "%s", pg->url);
        snprintf(url, cap, "%s", base);
        return WEB_ACT_NAVIGATE;
    }
    char *cut = strpbrk(base, "?#");
    if (cut) *cut = 0;
    qbuf_t q = {0};
    collect_fields(lxb_dom_interface_node(form), submitter, &q, 0);
    snprintf(url, cap, "%s?%s", base, q.s ? q.s : "");
    free(q.s);
    return WEB_ACT_NAVIGATE;
}

/* ---- focus ---- */

/* The text focus moves to b (NULL: none); scripts are told (js_focus_changed). */
static void set_focus(page_t *pg, box_t *b) {
    if (pg->focus == b) return;
    lxb_dom_element_t *was = pg->focus ? pg->focus->el : NULL;
    pg->focus = b;
    pg->generation++;
    if (pg->js && (b ? b->el : NULL) != was) js_focus_changed(pg->js, b && b->el ? lxb_dom_interface_node(b->el) : NULL);
}

static int focus_box(page_t *pg, box_t *b) {
    if (pg->focus == b) return WEB_ACT_NONE;
    set_focus(pg, b);
    return WEB_ACT_REPAINT;
}

/* A script called el.focus() / blur(): the engine's text focus follows when el is
 * a field it can type into. */
bool web_page_focus_el(page_t *pg, lxb_dom_element_t *el) {
    if (!pg || !pg->root) return false;
    if (!el) { if (pg->focus) { pg->focus = NULL; pg->generation++; } return true; }
    box_t *b = box_for_el(pg->root, el, 0);
    if (!b || b->kind != K_REPLACED || !is_text_input(el)) return false;
    if (pg->focus != b) { pg->focus = b; pg->generation++; }
    return true;
}

bool web_page_focused(web_page_t *pg) { return pg && pg->focus; }

void web_page_blur(web_page_t *pg) {
    if (pg && pg->focus) set_focus(pg, NULL);
}

static void collect_text_boxes(box_t *b, box_t **out, int *n, int max, int depth) {
    if (depth > 500 || *n >= max) return;
    if (b->kind == K_REPLACED && b->el && is_text_input(b->el) && !has_attr(b->el, "disabled")) out[(*n)++] = b;
    for (box_t *c = b->first; c; c = c->next) collect_text_boxes(c, out, n, max, depth + 1);
}

/* ---- public entry points ---- */

static int control_changed(page_t *pg, lxb_dom_element_t *el, char *url, size_t cap) {
    if (pg->js) {
        js_dispatch(pg->js, lxb_dom_interface_node(el), "input");
        js_dispatch(pg->js, lxb_dom_interface_node(el), "change");
        if (pg->js_dirty) {
            pg->js_dirty = 0;
            web_page_restyle_and_relayout(pg);
        }
        if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
    }
    return WEB_ACT_REPAINT;
}

/* Does a media address end in one of CareOS's formats (.wav, .flac; the query aside)? */
static bool playable_ext(const char *s, size_t l) {
    size_t e = 0;
    while (e < l && s[e] != '?' && s[e] != '#') e++;
    return (e >= 4 && (w_ieqn(s + e - 4, 4, ".wav") || w_ieqn(s + e - 4, 4, ".mp3"))) || (e >= 5 && w_ieqn(s + e - 5, 5, ".flac"));
}

void *web_page_video_at(web_page_t *pg, int idx);

/* How much CareOS wants a <source> of a video: 0 not at all. Codecs it has:
 * H.264, HEVC and MPEG-4 Part 2 (MP4), VP8 / VP9 (WebM), Theora (Ogg); AAC,
 * Opus, Vorbis, AC-3 sound -- not AV1. HEVC costs the most to decode, so it is
 * taken only when nothing else is offered. Of
 * those, the one nearest target lines tall (smaller rather than larger:
 * decoding is in software). */
static int video_source_score(lxb_dom_element_t *se, const char *src, size_t sl, int target) {
    size_t tl = 0, hl = 0;
    const char *ty = attr(se, "type", &tl);
    if (ty && tl) {
        if (w_istr(ty, tl, "av01") || w_istr(ty, tl, "x-mpegurl") || w_istr(ty, tl, "dash")) return 0;
        if (!(w_istr(ty, tl, "mp4") || w_istr(ty, tl, "webm") || w_istr(ty, tl, "ogg") || w_istr(ty, tl, "quicktime"))) return 0;
    } else {
        size_t e = 0;
        while (e < sl && src[e] != '?' && src[e] != '#') e++;
        if (e >= 5 && w_ieqn(src + e - 5, 5, ".m3u8")) return 0;
        if (e >= 4 && w_ieqn(src + e - 4, 4, ".mpd")) return 0;
    }
    int h = 0;
    const char *hv = attr(se, "data-height", &hl);
    if (!hv) hv = attr(se, "height", &hl);
    if (!hv) hv = attr(se, "size", &hl);
    if (!hv) hv = attr(se, "res", &hl);
    if (hv) for (size_t i = 0; i < hl && hv[i] >= '0' && hv[i] <= '9'; i++) h = h * 10 + (hv[i] - '0');
    if (!h) {                                          /* "...480p.vp9.webm", "...360p.webm" */
        for (size_t i = 1; i + 1 < sl; i++)
            if ((src[i] == 'p' || src[i] == 'P') && src[i - 1] >= '0' && src[i - 1] <= '9') {
                size_t k = i; int v = 0, m = 1;
                while (k > 0 && src[k - 1] >= '0' && src[k - 1] <= '9' && m < 10000) { v += (src[k - 1] - '0') * m; m *= 10; k--; }
                if (v >= 120 && v <= 2160) h = v;
            }
    }
    int score = 1000;
    if (h) score = h <= target ? 2000 - (target - h) : 1500 - (h - target);
    if (score < 1) score = 1;
    if (ty && tl && w_istr(ty, tl, "mp4")) score += 5;      /* H.264 decodes fastest */
    if (ty && tl && (w_istr(ty, tl, "hvc1") || w_istr(ty, tl, "hev1"))) score = score / 4 > 0 ? score / 4 : 1;   /* last resort */
    return score;
}

/* The address CareOS should play for an <audio>/<video> element, or "". */
static void media_src(page_t *pg, lxb_dom_element_t *el, bool video, char *url, size_t cap) {
    url[0] = 0;
    size_t l = 0;
    const char *s = attr(el, "src", &l);
    if (!s || !l) {
        const char *first = NULL; size_t fl = 0; int best = 0;
        int target = 480, ex, ey, ew, eh;                 /* a small box gets a small picture */
        if (video && web_page_element_rect(pg, el, &ex, &ey, &ew, &eh) && eh < 300) target = 360;
        for (lxb_dom_node_t *c = lxb_dom_interface_node(el)->first_child; c; c = c->next) {
            if (c->type != LXB_DOM_NODE_TYPE_ELEMENT || lxb_dom_node_tag_id(c) != LXB_TAG_SOURCE) continue;
            lxb_dom_element_t *se = lxb_dom_interface_element(c);
            size_t sl = 0, tl = 0;
            const char *ss = attr(se, "src", &sl), *ty = attr(se, "type", &tl);
            if (!ss || !sl) continue;
            if (video) {
                int sc = video_source_score(se, ss, sl, target);
                if (sc > best) { best = sc; first = ss; fl = sl; }
                continue;
            }
            if (!first) { first = ss; fl = sl; }
            bool ok = (ty && tl) ? (w_istr(ty, tl, "flac") || w_istr(ty, tl, "wav") || w_istr(ty, tl, "mpeg") || w_istr(ty, tl, "mp3") ||
                                    w_istr(ty, tl, "ogg") || w_istr(ty, tl, "opus") || w_istr(ty, tl, "aac") || w_istr(ty, tl, "mp4") || w_istr(ty, tl, "webm"))
                                 : playable_ext(ss, sl);   /* the type says what it is */
            if (ok) { first = ss; fl = sl; break; }
        }
        s = first; l = fl;
    }
    if (s && l) {
        char ref[1024];
        snprintf(ref, sizeof ref, "%.*s", (int)(l < 1023 ? l : 1023), s);
        url_resolve(pg->url, ref, url, cap);
    }
}

/* An <audio> or <video> under the point: 1 audio, 2 video, 0 neither. */
int web_page_media_at(web_page_t *pg, int x, int y, char *url, size_t cap, void **el) {
    if (el) *el = NULL;
    if (!pg || !pg->root || !cap) return 0;
    url[0] = 0;
    for (box_t *b = page_hit_box(pg, (float)x, (float)y); b; b = b->parent) {
        if (!b->el) continue;
        uintptr_t tag = lxb_dom_element_tag_id(b->el);
        if (tag != LXB_TAG_AUDIO && tag != LXB_TAG_VIDEO) continue;
        media_src(pg, b->el, tag == LXB_TAG_VIDEO, url, cap);
        if (el) *el = b->el;
        return tag == LXB_TAG_AUDIO ? 1 : 2;
    }
    /* Sites often lay a link or a scripted player over the <video>: the point
     * inside a video's box counts too. */
    for (int i = 0; i < 64; i++) {
        lxb_dom_element_t *v = web_page_video_at(pg, i);
        if (!v) break;
        int vx, vy, vw, vh;
        if (!web_page_element_rect(pg, v, &vx, &vy, &vw, &vh)) continue;
        if (x < vx || y < vy || x >= vx + vw || y >= vy + vh) continue;
        media_src(pg, v, true, url, cap);
        if (el) *el = v;
        return 2;
    }
    return 0;
}

/* Videos by their order in the document: survives the page being rebuilt. */
static lxb_dom_element_t *nth_video(lxb_dom_node_t *n, void *want, int *k, int depth) {
    if (depth > 300) return NULL;
    for (lxb_dom_node_t *c = n->first_child; c; c = c->next) {
        if (c->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        lxb_dom_element_t *e = lxb_dom_interface_element(c);
        if (lxb_dom_node_tag_id(c) == LXB_TAG_VIDEO) {
            if (want ? (void *)e == want : *k == 0) return e;
            if (!want) (*k)--; else (*k)++;
        }
        lxb_dom_element_t *r = nth_video(c, want, k, depth + 1);
        if (r) return r;
    }
    return NULL;
}
int web_page_video_index(web_page_t *pg, void *el) {
    if (!pg || !pg->doc || !pg->doc->body || !el) return -1;
    int k = 0;
    return nth_video(lxb_dom_interface_node(pg->doc->body), el, &k, 0) ? k : -1;
}
void *web_page_video_at(web_page_t *pg, int idx) {
    if (!pg || !pg->doc || !pg->doc->body || idx < 0) return NULL;
    int k = idx;
    return nth_video(lxb_dom_interface_node(pg->doc->body), NULL, &k, 0);
}
bool web_page_el_has_attr(web_page_t *pg, void *el, const char *name) {
    (void)pg;
    return el && has_attr((lxb_dom_element_t *)el, name);
}

static lxb_dom_element_t *find_autoplay(lxb_dom_node_t *n, int depth) {
    if (depth > 300) return NULL;
    for (lxb_dom_node_t *c = n->first_child; c; c = c->next) {
        if (c->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        lxb_dom_element_t *e = lxb_dom_interface_element(c);
        if (lxb_dom_node_tag_id(c) == LXB_TAG_VIDEO && has_attr(e, "autoplay")) return e;
        lxb_dom_element_t *r = find_autoplay(c, depth + 1);
        if (r) return r;
    }
    return NULL;
}

bool web_page_autoplay_video(web_page_t *pg, char *url, size_t cap, void **el, bool *muted) {
    if (!pg || !pg->doc || !pg->doc->body || !cap) return false;
    lxb_dom_element_t *v = find_autoplay(lxb_dom_interface_node(pg->doc->body), 0);
    if (!v) return false;
    int x, y, w, h;
    if (!web_page_element_rect(pg, v, &x, &y, &w, &h) || w < 40 || h < 30) return false;   /* hidden or tiny: not worth decoding */
    media_src(pg, v, true, url, cap);
    if (!url[0] || strncmp(url, "http", 4)) return false;
    *el = v;
    *muted = has_attr(v, "muted");
    return true;
}

int web_page_click(web_page_t *pg, int x, int y, char *url, size_t cap) {
    if (!pg || !pg->root) return WEB_ACT_NONE;
    box_t *hit = page_hit_box(pg, (float)x, (float)y);
    int act = WEB_ACT_NONE;
    if (pg->focus && hit != pg->focus) { set_focus(pg, NULL); act = WEB_ACT_REPAINT; }
    box_t *b = hit;
    while (b && !b->el) b = b->parent;
    if (!b) return act;
    lxb_dom_element_t *target_el = b->el;
    if (pg->js && target_el) {
        /* What a mouse press sends, in order: players and menus listen for the
         * down/up halves (YouTube's play button), links and buttons for click. */
        lxb_dom_node_t *tn = lxb_dom_interface_node(target_el);
        js_dispatch_mouse(pg->js, tn, "pointerdown", x, y);
        js_dispatch_mouse(pg->js, tn, "mousedown", x, y);
        js_dispatch_mouse(pg->js, tn, "pointerup", x, y);
        js_dispatch_mouse(pg->js, tn, "mouseup", x, y);
        bool prevent = js_dispatch_mouse(pg->js, tn, "click", x, y);
        if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
        if (pg->js_dirty) {
            pg->js_dirty = 0;
            web_page_restyle_and_relayout(pg);
            act = WEB_ACT_REPAINT;
        }
        if (prevent) return act;
    }
    for (lxb_dom_node_t *n = lxb_dom_interface_node(target_el); n; n = n->parent) {
        if (n->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        lxb_dom_element_t *el = lxb_dom_interface_element(n);
        uintptr_t tag = lxb_dom_node_tag_id(n);
        if (tag == LXB_TAG_LABEL) {
            size_t fl; const char *f = attr(el, "for", &fl);
            lxb_dom_element_t *target = NULL;
            if (f && fl) {
                /* find by id */
                lxb_dom_collection_t *col = lxb_dom_collection_make(lxb_dom_interface_document(pg->doc), 4);
                if (col) {
                    lxb_dom_elements_by_attr(lxb_dom_interface_element(pg->doc->body), col,
                                             (const lxb_char_t *)"id", 2, (const lxb_char_t *)f, fl, true);
                    if (lxb_dom_collection_length(col)) target = lxb_dom_collection_element(col, 0);
                    lxb_dom_collection_destroy(col, true);
                }
            }
            if (target) { el = target; tag = lxb_dom_element_tag_id(el); }
            else continue;
        }
        if (has_attr(el, "disabled") && (tag == LXB_TAG_INPUT || tag == LXB_TAG_BUTTON ||
                                         tag == LXB_TAG_SELECT || tag == LXB_TAG_TEXTAREA)) return act;
        if (tag == LXB_TAG_INPUT) {
            if (type_is(el, "checkbox")) {
                if (has_attr(el, "checked")) del_attr(el, "checked"); else set_attr(el, "checked", "", 0);
                box_t *cb = box_for_el(pg->root, el, 0);
                if (cb) sync_box(pg, cb);
                pg->generation++;
                return control_changed(pg, el, url, cap);
            }
            if (type_is(el, "radio")) {
                size_t nl; const char *name = attr(el, "name", &nl);
                lxb_dom_element_t *form = closest(el, LXB_TAG_FORM);
                if (name && nl) {
                    lxb_dom_collection_t *col = lxb_dom_collection_make(lxb_dom_interface_document(pg->doc), 8);
                    if (col) {
                        lxb_dom_element_t *scope = form ? form : lxb_dom_interface_element(pg->doc->body);
                        lxb_dom_elements_by_attr(scope, col, (const lxb_char_t *)"name", 4,
                                                 (const lxb_char_t *)name, nl, true);
                        for (size_t i = 0; i < lxb_dom_collection_length(col); i++) {
                            lxb_dom_element_t *o = lxb_dom_collection_element(col, i);
                            if (o != el && type_is(o, "radio") && has_attr(o, "checked")) {
                                del_attr(o, "checked");
                                box_t *ob = box_for_el(pg->root, o, 0);
                                if (ob) sync_box(pg, ob);
                            }
                        }
                        lxb_dom_collection_destroy(col, true);
                    }
                }
                set_attr(el, "checked", "", 0);
                box_t *rb = box_for_el(pg->root, el, 0);
                if (rb) sync_box(pg, rb);
                pg->generation++;
                return control_changed(pg, el, url, cap);
            }
            if (type_is(el, "submit") || type_is(el, "image")) {
                int result = submit(pg, closest(el, LXB_TAG_FORM), el, url, cap);
                return result == WEB_ACT_NONE ? act : result;
            }
            if (type_is(el, "button") || type_is(el, "reset") || type_is(el, "hidden")) return act;
            box_t *tb = box_for_el(pg->root, el, 0);
            if (tb) return focus_box(pg, tb);
            return act;
        }
        if (tag == LXB_TAG_TEXTAREA) {
            box_t *tb = box_for_el(pg->root, el, 0);
            if (tb) return focus_box(pg, tb);
            return act;
        }
        if (tag == LXB_TAG_SELECT) {
            /* no dropdown yet: each click selects the next option */
            lxb_dom_element_t *opts[256]; int no = 0, cur = -1;
            for (lxb_dom_node_t *o = n->first_child; o && no < 256; o = o->next) {
                if (lxb_dom_node_tag_id(o) == LXB_TAG_OPTGROUP) {
                    for (lxb_dom_node_t *p = o->first_child; p && no < 256; p = p->next)
                        if (lxb_dom_node_tag_id(p) == LXB_TAG_OPTION) opts[no++] = lxb_dom_interface_element(p);
                } else if (lxb_dom_node_tag_id(o) == LXB_TAG_OPTION) opts[no++] = lxb_dom_interface_element(o);
            }
            for (int i = 0; i < no; i++) if (has_attr(opts[i], "selected")) cur = i;
            int shown = cur < 0 ? 0 : cur;          /* no `selected`: the first option shows */
            if (no > 1) {
                if (cur >= 0) del_attr(opts[cur], "selected");
                int nx = (shown + 1) % no;
                set_attr(opts[nx], "selected", "", 0);
                box_t *sb = box_for_el(pg->root, el, 0);
                if (sb) {
                    size_t tl = 0;
                    lxb_char_t *t = lxb_dom_node_text_content(lxb_dom_interface_node(opts[nx]), &tl);
                    if (t) { sb->alt = dup_arena(pg, (const char *)t, tl < 120 ? tl : 120);
                             lxb_dom_document_destroy_text(lxb_dom_interface_node(opts[nx])->owner_document, t); }
                }
                pg->generation++;
                return control_changed(pg, el, url, cap);
            }
            return act;
        }
        if (tag == LXB_TAG_BUTTON) {
            size_t tl; const char *t = attr(el, "type", &tl);
            if (t && (w_ieqn(t, tl, "button") || w_ieqn(t, tl, "reset"))) return act;
            int result = submit(pg, closest(el, LXB_TAG_FORM), el, url, cap);
            return result == WEB_ACT_NONE ? act : result;
        }
        if (tag == LXB_TAG_A) {
            size_t l = 0;
            const lxb_char_t *v = lxb_dom_element_get_attribute(el, (const lxb_char_t *)"href", 4, &l);
            if (!v || !l) return act;
            char ref[2048];
            snprintf(ref, sizeof ref, "%.*s", (int)(l < 2047 ? l : 2047), (const char *)v);
            if (strncmp(ref, "javascript:", 11) == 0) return act;
            url_resolve(pg->url, ref, url, cap);
            return WEB_ACT_NAVIGATE;
        }
    }
    return act;
}

static size_t utf8_back(const char *s, size_t n) {
    if (!n) return 0;
    n--;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

/* A key with nothing focused goes to the page's body, as in other browsers
 * (players' shortcuts: space, k, f, arrows). WEB_ACT_REPAINT when a script
 * took it (called preventDefault); WEB_ACT_NONE otherwise, so the browser can
 * still use it (scrolling). */
int web_page_key_unfocused(web_page_t *pg, uint32_t key, char *url, size_t cap) {
    if (!pg || !pg->js || !pg->doc) return WEB_ACT_NONE;
    /* a field a script focused (autofocus, a click on its wrapper) takes the typing */
    { lxb_dom_element_t *ae = js_active_element(pg->js);
      if (ae && is_text_input(ae) && web_page_focus_el(pg, ae)) return web_page_key(pg, key, url, cap); }
    lxb_dom_node_t *target = pg->doc->body ? lxb_dom_interface_node(pg->doc->body) : lxb_dom_interface_node(pg->doc);
    bool taken = js_dispatch_key(pg->js, target, "keydown", key);
    js_dispatch_key(pg->js, target, "keyup", key);
    if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
    bool changed = pg->js_dirty;
    if (pg->js_dirty) { pg->js_dirty = 0; web_page_restyle_and_relayout(pg); }
    (void)changed;                         /* relaid out already; the browser repaints on the new generation */
    return taken ? WEB_ACT_REPAINT : WEB_ACT_NONE;
}

int web_page_key(web_page_t *pg, uint32_t key, char *url, size_t cap) {
    if (pg && !pg->focus && pg->js) {
        lxb_dom_element_t *ae = js_active_element(pg->js);
        if (ae && is_text_input(ae)) web_page_focus_el(pg, ae);
    }
    if (!pg || !pg->focus || !pg->focus->el) return WEB_ACT_NONE;
    box_t *f = pg->focus;
    lxb_dom_element_t *el = f->el;
    bool area = lxb_dom_element_tag_id(el) == LXB_TAG_TEXTAREA;
    if (pg->js) {
        /* Scripts see the key first and may take it (an app adding a row on Enter). */
        bool taken = js_dispatch_key(pg->js, lxb_dom_interface_node(el), "keydown", key);
        if (pg->js_dirty) { pg->js_dirty = 0; web_page_restyle_and_relayout(pg); }      /* frees the boxes: f is refetched below */
        if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
        if (taken || !pg->focus || pg->focus->el != el) return WEB_ACT_REPAINT;
        f = pg->focus;
    }
    if (key == WEB_KEY_ESCAPE) { web_page_blur(pg); return WEB_ACT_REPAINT; }
    if (key == WEB_KEY_TAB) {
        box_t *list[256]; int n = 0;
        collect_text_boxes(pg->root, list, &n, 256, 0);
        int at = 0;
        for (int i = 0; i < n; i++) if (list[i] == f) at = i;
        if (n) set_focus(pg, list[(at + 1) % n]);
        return WEB_ACT_REPAINT;
    }
    if (key == WEB_KEY_ENTER && !area)
        return submit(pg, closest(el, LXB_TAG_FORM), NULL, url, cap);
    if (has_attr(el, "readonly") || has_attr(el, "disabled")) return WEB_ACT_NONE;
    size_t len = 0;
    char *v = control_value(el, &len);
    if (!v) return WEB_ACT_NONE;
    char *nv = (char *)malloc(len + 8);
    if (!nv) { free(v); return WEB_ACT_NONE; }
    memcpy(nv, v, len);
    size_t nlen = len;
    if (key == WEB_KEY_BACKSPACE) nlen = utf8_back(nv, len);
    else if (key == WEB_KEY_ENTER) nv[nlen++] = '\n';
    else if (key >= 32 && key < 0x110000 && nlen < 4000) {
        if (key < 0x80) nv[nlen++] = (char)key;
        else if (key < 0x800) { nv[nlen++] = (char)(0xC0 | (key >> 6)); nv[nlen++] = (char)(0x80 | (key & 0x3F)); }
        else if (key < 0x10000) { nv[nlen++] = (char)(0xE0 | (key >> 12)); nv[nlen++] = (char)(0x80 | ((key >> 6) & 0x3F)); nv[nlen++] = (char)(0x80 | (key & 0x3F)); }
        else { nv[nlen++] = (char)(0xF0 | (key >> 18)); nv[nlen++] = (char)(0x80 | ((key >> 12) & 0x3F)); nv[nlen++] = (char)(0x80 | ((key >> 6) & 0x3F)); nv[nlen++] = (char)(0x80 | (key & 0x3F)); }
    } else { free(v); free(nv); return WEB_ACT_NONE; }
    size_t maxl; const char *ml = attr(el, "maxlength", &maxl);
    if (ml && maxl) { long m = strtol(ml, NULL, 10); if (m > 0 && (long)nlen > m) nlen = (size_t)m; }
    set_attr(el, "value", nv, nlen);
    free(v); free(nv);
    sync_box(pg, f);
    pg->generation++;
    if (pg->js && el) {
        js_dispatch(pg->js, lxb_dom_interface_node(el), "input");
        if (key == WEB_KEY_ENTER) js_dispatch(pg->js, lxb_dom_interface_node(el), "change");
        js_dispatch_key(pg->js, lxb_dom_interface_node(el), "keyup", key);
        if (pg->js_dirty) {
            pg->js_dirty = 0;
            web_page_restyle_and_relayout(pg);
        }
        if (js_take_navigation(pg->js, url, cap)) return WEB_ACT_NAVIGATE;
    }
    return WEB_ACT_REPAINT;
}
