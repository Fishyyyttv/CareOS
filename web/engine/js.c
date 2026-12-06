/* web/engine/js.c -- JavaScript (QuickJS-ng) and the DOM bindings.
 *
 * One runtime per page. Every DOM node handed to JS gets one wrapper object
 * (class "Node"), cached in node->user and kept alive until the page dies,
 * so identity (a === b) and expando properties (listeners, onclick, ...)
 * are stable. C provides the primitives on Node.prototype and a small
 * `__weave` host object; the richer API surface (events, classList, style,
 * dataset, location, storage, observers) lives in the JS prelude.
 *
 * Any DOM mutation sets js->dirty; the page restyles and relayouts after
 * the script / handler / timer that caused it returns. */
#include "engine.h"
#include "js_prelude.h"
#include "../third_party/quickjs/quickjs.h"
#include <lexbor/html/serialize.h>
#include <lexbor/selectors/selectors.h>
#include <stdio.h>

#ifndef JS_MEM_LIMIT
#define JS_MEM_LIMIT     (384u << 20)  /* YouTube holds ~105-170 MB on a watch page; ChatGPT ~250 MB at its login page */
#endif
#define JS_STACK_LIMIT   (1u << 20)
#define JS_LOAD_BUDGET   (45000 * JS_SLOW)       /* ms of running for all scripts at load (downloads not counted); big apps (YouTube) need it */
#define JS_EVENT_BUDGET  (15000 * JS_SLOW)       /* ms per handler / timer batch: only a runaway script is stopped (stopping a busy app breaks it) */
#define JS_SCRIPT_BUDGET (30000 * JS_SLOW)       /* ms for one script a script added (an 8 MB app bundle), or one batch while settling */
#define JS_SETTLE_BUDGET (8000 * JS_SLOW)        /* ms of running after load while the page finishes building itself */
#define JS_SETTLE_WALL   (25000 * JS_SLOW)       /* ms, downloads included */
#define JS_SETTLE_GAP    150         /* a timer further off than this is not waited for */
#define JS_SETTLE_FRAMES 40          /* animation frames that count as building */
#ifdef WEB_SLOW_CPU                  /* a QA build for an emulator many times slower than a PC */
#define JS_SLOW WEB_SLOW_CPU
#else
#define JS_SLOW 1
#endif
#define JS_MAX_SCRIPTS   3000         /* Next.js streams its server data as hundreds of inline scripts */
#define JS_MAX_MODULES   2000
#define JS_MAX_WORKERS   16           /* Web Workers: each a realm of its own in the page's runtime */
#define JS_PREFETCH      2048         /* modules fetched ahead or already loaded (by address) */
typedef struct { char *url; int h; int warned; } jpf_t;   /* h > 0: being fetched; -1: taken or loaded */
#define JS_MAX_DYN_SCRIPTS 1000
#define JS_MAX_TIMERS    4096         /* a big app keeps hundreds alive; a full table silently dropped timers (ChatGPT stalled) */
#define JS_MAX_NETS      48
#define JS_NET_MAX       (16u << 20)  /* largest response handed to a script */
#define JS_TAG_PROTOS    256          /* lexbor tag ids with their own prototype */

typedef struct {
    int id; uint64_t due; int interval; bool used, frame;
    JSValue fn;
} jtimer_t;

typedef struct jsctx jsctx_t;

struct jsctx {
    lxb_dom_node_t *focus_pending;   /* the field the engine focused, told to scripts before the next event */
    bool       focus_dirty;
    JSRuntime *rt;
    JSContext *ctx;
    page_t    *pg;
    JSClassID  node_class;
    JSValue    node_proto;
    JSValue    text_proto;   /* text and comment nodes: node_proto + data (elements have no "data") */
    JSValue    tag_proto[JS_TAG_PROTOS];   /* per element type (HTMLInputElement.prototype, ...), from the prelude */
    JSContext *workers[JS_MAX_WORKERS];
    jpf_t pf[JS_PREFETCH]; int npf;          /* module prefetch (pf_start / pf_take) */    /* Web Worker realms (same runtime, same thread) */
    JSValue    blob_reader;                /* prelude function: blob: URL -> its text (or null) */
    int        seen_scroll_y;              /* the page scroll scripts were last told about */
    int        nworkers;
    lxb_css_parser_t *sel_parser;
    lxb_selectors_t  *selectors;
    JSValue   *wrappers; size_t nwrap, capwrap;
    jtimer_t   timers[JS_MAX_TIMERS];
    int        next_timer;
    uint64_t   deadline;
    lxb_dom_node_t *current_script;
    char       nav[2048];
    int        scroll_req;   /* -1 none */
    uint64_t   fetch_ms;     /* time spent downloading for scripts */
    int        frames, inline_mods, modules_loaded, dyn_scripts;
    JSValue    importmap;    /* the "imports" of <script type=importmap>, or undefined */
    int        mse[4], nmse; /* Media Source sessions this page made */
    int        nets[JS_MAX_NETS], nnet;   /* requests in flight (platform handles) */
};

static uint64_t now_ms(void) { return g_web.now_ms ? g_web.now_ms(g_web.ctx) : 0; }

static int interrupt_cb(JSRuntime *rt, void *opaque) {
    (void)rt;
    jsctx_t *j = (jsctx_t *)opaque;
    return j->deadline && now_ms() > j->deadline;
}

static jsctx_t *J(JSContext *ctx) { return (jsctx_t *)JS_GetContextOpaque(ctx); }

/* ------------------------------------------------------------------ */
/*  Node wrappers                                                      */
/* ------------------------------------------------------------------ */

static JSValue wrap(JSContext *ctx, lxb_dom_node_t *n) {
    if (!n) return JS_NULL;
    jsctx_t *j = J(ctx);
    if (n->user) return JS_DupValue(ctx, *(JSValue *)n->user);
    bool text = n->type == LXB_DOM_NODE_TYPE_TEXT || n->type == LXB_DOM_NODE_TYPE_COMMENT || n->type == LXB_DOM_NODE_TYPE_CDATA_SECTION;
    JSValue proto = text && !JS_IsUndefined(j->text_proto) ? j->text_proto : j->node_proto;
    if (n->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        uintptr_t t = lxb_dom_node_tag_id(n);
        if (t < JS_TAG_PROTOS && JS_IsObject(j->tag_proto[t])) proto = j->tag_proto[t];
    }
    JSValue o = JS_NewObjectProtoClass(ctx, proto, j->node_class);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n);
    if (j->nwrap == j->capwrap) {
        size_t nc = j->capwrap ? j->capwrap * 2 : 256;
        JSValue *nw = (JSValue *)realloc(j->wrappers, nc * sizeof(JSValue));
        if (!nw) { JS_FreeValue(ctx, o); return JS_ThrowOutOfMemory(ctx); }
        /* re-point node->user after realloc */
        for (size_t i = 0; i < j->nwrap; i++) {
            lxb_dom_node_t *m = (lxb_dom_node_t *)JS_GetOpaque(nw[i], j->node_class);
            if (m) m->user = &nw[i];
        }
        j->wrappers = nw; j->capwrap = nc;
    }
    j->wrappers[j->nwrap] = JS_DupValue(ctx, o);
    n->user = &j->wrappers[j->nwrap];
    j->nwrap++;
    return o;
}

static lxb_dom_node_t *unwrap(JSContext *ctx, JSValueConst v) {
    return (lxb_dom_node_t *)JS_GetOpaque(v, J(ctx)->node_class);
}

#define THIS_NODE() lxb_dom_node_t *n = unwrap(ctx, this_val); if (!n) return JS_ThrowTypeError(ctx, "not a Node")
#define THIS_EL() THIS_NODE(); if (n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_UNDEFINED; \
                  lxb_dom_element_t *el = lxb_dom_interface_element(n)

static void dirty(JSContext *ctx) { J(ctx)->pg->js_dirty = 1; }

static JSValue str_val(JSContext *ctx, const char *s, size_t n) { return JS_NewStringLen(ctx, s ? s : "", s ? n : 0); }

/* Argument as a C string (caller frees with JS_FreeCString). */
static const char *arg_str(JSContext *ctx, int argc, JSValueConst *argv, int i, size_t *len) {
    if (i >= argc) { if (len) *len = 0; return NULL; }
    return JS_ToCStringLen(ctx, len, argv[i]);
}

/* ---- tree navigation ---- */

static JSValue g_nodeType(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return JS_NewInt32(ctx, (int)n->type); }

static JSValue g_nodeName(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    if (n->type == LXB_DOM_NODE_TYPE_TEXT) return JS_NewString(ctx, "#text");
    if (n->type == LXB_DOM_NODE_TYPE_DOCUMENT) return JS_NewString(ctx, "#document");
    if (n->type == LXB_DOM_NODE_TYPE_COMMENT) return JS_NewString(ctx, "#comment");
    if (n->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT) return JS_NewString(ctx, "#document-fragment");
    if (n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_NewString(ctx, "");
    size_t l = 0;
    const lxb_char_t *q = lxb_dom_element_qualified_name(lxb_dom_interface_element(n), &l);
    if (n->ns != LXB_NS_HTML) return str_val(ctx, (const char *)q, l);   /* SVG / MathML keep their case */
    char buf[128]; size_t k = 0;
    for (; k < l && k < sizeof buf - 1; k++) { char c = (char)q[k]; buf[k] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
    return JS_NewStringLen(ctx, buf, k);
}

static JSValue g_localName(JSContext *ctx, JSValueConst this_val) {
    THIS_EL();
    size_t l = 0; const lxb_char_t *q;
    if (lxb_dom_interface_node(el)->ns != LXB_NS_HTML && el->qualified_name != 0) {   /* "linearGradient", not "lineargradient" */
        q = lxb_dom_element_qualified_name(el, &l);
        for (size_t i = 0; i < l; i++) if (q[i] == ':') { q += i + 1; l -= i + 1; break; }
    } else q = lxb_dom_element_local_name(el, &l);
    return str_val(ctx, (const char *)q, l);
}

static JSValue g_namespaceURI(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    if (n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_NULL;
    switch (n->ns) {
    case LXB_NS_HTML: return JS_NewString(ctx, "http://www.w3.org/1999/xhtml");
    case LXB_NS_SVG:  return JS_NewString(ctx, "http://www.w3.org/2000/svg");
    case LXB_NS_MATH: return JS_NewString(ctx, "http://www.w3.org/1998/Math/MathML");
    case LXB_NS__UNDEF: return JS_NULL;
    default: {
        size_t l = 0; const lxb_char_t *u = lxb_ns_by_id(lxb_dom_interface_node(n)->owner_document->ns, n->ns, &l);
        return u && l ? str_val(ctx, (const char *)u, l) : JS_NULL; }
    }
}

static JSValue g_parentNode(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, n->parent); }
static JSValue g_parentElement(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    return (n->parent && n->parent->type == LXB_DOM_NODE_TYPE_ELEMENT) ? wrap(ctx, n->parent) : JS_NULL;
}
static JSValue g_firstChild(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, n->first_child); }
static JSValue g_lastChild(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, n->last_child); }
static JSValue g_nextSibling(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, n->next); }
static JSValue g_prevSibling(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, n->prev); }

static lxb_dom_node_t *elem_from(lxb_dom_node_t *n, bool forward) {
    while (n && n->type != LXB_DOM_NODE_TYPE_ELEMENT) n = forward ? n->next : n->prev;
    return n;
}
static JSValue g_firstElementChild(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, elem_from(n->first_child, true)); }
static JSValue g_lastElementChild(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, elem_from(n->last_child, false)); }
static JSValue g_nextElementSibling(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, elem_from(n->next, true)); }
static JSValue g_prevElementSibling(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, elem_from(n->prev, false)); }
static JSValue g_ownerDocument(JSContext *ctx, JSValueConst this_val) { THIS_NODE(); return wrap(ctx, lxb_dom_interface_node(n->owner_document)); }

static JSValue g_isConnected(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    while (n->parent) n = n->parent;
    return JS_NewBool(ctx, n->type == LXB_DOM_NODE_TYPE_DOCUMENT);
}

static JSValue m_childNodes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_NODE();
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (lxb_dom_node_t *c = n->first_child; c; c = c->next) JS_SetPropertyUint32(ctx, a, i++, wrap(ctx, c));
    return a;
}

static JSValue m_children(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_NODE();
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (lxb_dom_node_t *c = n->first_child; c; c = c->next)
        if (c->type == LXB_DOM_NODE_TYPE_ELEMENT) JS_SetPropertyUint32(ctx, a, i++, wrap(ctx, c));
    return a;
}

/* ---- text / html ---- */

static JSValue g_textContent(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    if (n->type == LXB_DOM_NODE_TYPE_DOCUMENT) return JS_NULL;
    size_t l = 0;
    lxb_char_t *t = lxb_dom_node_text_content(n, &l);
    JSValue r = str_val(ctx, (const char *)t, l);
    if (t) lxb_dom_document_destroy_text(n->owner_document, t);
    return r;
}

static JSValue s_textContent(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    THIS_NODE();
    size_t l = 0;
    const char *s = JS_IsNull(v) || JS_IsUndefined(v) ? NULL : JS_ToCStringLen(ctx, &l, v);
    /* Keep detached nodes alive for wrappers and the previous layout. Their
     * storage belongs to the document arena and is reclaimed with the page. */
    if (n->type == LXB_DOM_NODE_TYPE_ELEMENT || n->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT)
        while (n->first_child) lxb_dom_node_remove(n->first_child);
    lxb_dom_node_text_content_set(n, (const lxb_char_t *)(s ? s : ""), s ? l : 0);
    if (s) JS_FreeCString(ctx, s);
    dirty(ctx);
    return JS_UNDEFINED;
}

typedef struct { char *s; size_t n, cap; } jbuf_t;
static lxb_status_t ser_cb(const lxb_char_t *data, size_t len, void *ctx) {
    jbuf_t *b = (jbuf_t *)ctx;
    if (b->n + len + 1 > b->cap) {
        size_t nc = (b->cap + len + 256) * 2;
        char *ns = (char *)realloc(b->s, nc);
        if (!ns) return LXB_STATUS_ERROR_MEMORY_ALLOCATION;
        b->s = ns; b->cap = nc;
    }
    memcpy(b->s + b->n, data, len); b->n += len;
    return LXB_STATUS_OK;
}

static JSValue g_innerHTML(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    jbuf_t b = {0};
    lxb_html_serialize_deep_cb(n, ser_cb, &b);
    JSValue r = str_val(ctx, b.s, b.n);
    free(b.s);
    return r;
}

static JSValue g_outerHTML(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    jbuf_t b = {0};
    lxb_html_serialize_tree_cb(n, ser_cb, &b);
    JSValue r = str_val(ctx, b.s, b.n);
    free(b.s);
    return r;
}

static JSValue s_innerHTML(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    THIS_EL();
    size_t l = 0;
    const char *s = JS_ToCStringLen(ctx, &l, v);
    if (!s) return JS_EXCEPTION;
    while (n->first_child) lxb_dom_node_remove(n->first_child);
    lxb_html_element_inner_html_set(lxb_html_interface_element(el), (const lxb_char_t *)s, l);
    JS_FreeCString(ctx, s);
    dirty(ctx);
    return JS_UNDEFINED;
}

static JSValue g_data(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    if (n->type != LXB_DOM_NODE_TYPE_TEXT && n->type != LXB_DOM_NODE_TYPE_COMMENT) return JS_NULL;
    lxb_dom_character_data_t *cd = lxb_dom_interface_character_data(n);
    return str_val(ctx, (const char *)cd->data.data, cd->data.length);
}

static JSValue g_text_length(JSContext *ctx, JSValueConst this_val) {
    JSValue d = g_data(ctx, this_val);
    size_t l = 0; const char *s = JS_IsString(d) ? JS_ToCStringLen(ctx, &l, d) : NULL;
    int32_t n = 0;
    if (s) { for (size_t i = 0; i < l; i++) if (((unsigned char)s[i] & 0xC0) != 0x80) n += ((unsigned char)s[i] >= 0xF0) ? 2 : 1; JS_FreeCString(ctx, s); }
    JS_FreeValue(ctx, d);
    return JS_NewInt32(ctx, n);
}

/* W.imgInfo(el): [state, naturalWidth, naturalHeight] of an <img>'s picture:
 * state 0 pending, 1 loaded, 2 failed, -1 not requested yet (no box built). */
static JSValue h_imgInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? unwrap(ctx, argv[0]) : NULL;
    if (!n || n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_NULL;
    size_t l = 0;
    const char *s = (const char *)lxb_dom_element_get_attribute(lxb_dom_interface_element(n), (const lxb_char_t *)"src", 3, &l);
    if (!s || !l) return JS_NULL;
    char ref[2048], url[2048];
    snprintf(ref, sizeof ref, "%.*s", (int)(l < sizeof ref - 1 ? l : sizeof ref - 1), s);
    url_resolve(j->pg->url, ref, url, sizeof url);
    int st = -1, w = 0, h = 0;
    for (web_img_t *im = j->pg->imgs; im; im = im->next)
        if (!strcmp(im->url, url)) { st = im->state; w = im->w; h = im->h; break; }
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, st));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, w));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, h));
    return a;
}

/* W.setSheet(el, cssText | null, baseUrl): the sheet of a <style> or <link> a
 * script added after load (null: taken out). True when the page took it. */
static JSValue h_setSheet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? unwrap(ctx, argv[0]) : NULL;
    if (!n || n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_FALSE;
    size_t l = 0;
    const char *css = argc > 1 && JS_IsString(argv[1]) ? JS_ToCStringLen(ctx, &l, argv[1]) : NULL;
    const char *base = argc > 2 && JS_IsString(argv[2]) ? JS_ToCString(ctx, argv[2]) : NULL;
    bool ok = css_set_element_sheet(j->pg, lxb_dom_interface_element(n), css, l, base);
    if (ok) j->pg->js_dirty = 1;
    if (css) JS_FreeCString(ctx, css);
    if (base) JS_FreeCString(ctx, base);
    return JS_NewBool(ctx, ok);
}

/* localStorage / sessionStorage contents, kept here per origin (as JSON) so they
 * outlive the page: each load builds new page objects, and pages like ChatGPT's
 * write a note to sessionStorage before reloading ("reloaded once already") that
 * must be there after. kind 1 = local, 2 = session. Shared by the fetch worker's
 * scripted build and the page on screen, so under the engine lock. */
#define STORE_MAX      96
#define STORE_MAX_JSON (2u << 20)
typedef struct { int kind; char origin[160]; char *json; size_t len; } store_ent_t;
static store_ent_t s_store[STORE_MAX];
static unsigned s_store_next;
static uint64_t store_lock(void) { return g_web.lock ? g_web.lock(g_web.ctx) : 0; }
static void store_unlock(uint64_t t) { if (g_web.unlock) g_web.unlock(g_web.ctx, t); }

static JSValue h_storeGet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int kind = 0;
    if (argc < 2 || JS_ToInt32(ctx, &kind, argv[0])) return JS_NULL;
    const char *o = JS_ToCString(ctx, argv[1]);
    if (!o) return JS_NULL;
    JSValue r = JS_NULL;
    char *copy = NULL; size_t len = 0;
    uint64_t t = store_lock();
    for (int i = 0; i < STORE_MAX; i++)
        if (s_store[i].json && s_store[i].kind == kind && !strcmp(s_store[i].origin, o)) {
            copy = (char *)malloc(s_store[i].len + 1);
            if (copy) { memcpy(copy, s_store[i].json, s_store[i].len + 1); len = s_store[i].len; }
            break;
        }
    store_unlock(t);
    if (copy) { r = JS_NewStringLen(ctx, copy, len); free(copy); }
    JS_FreeCString(ctx, o);
    return r;
}

static JSValue h_storePut(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int kind = 0;
    if (argc < 3 || JS_ToInt32(ctx, &kind, argv[0])) return JS_FALSE;
    const char *o = JS_ToCString(ctx, argv[1]);
    size_t len = 0;
    const char *j = JS_ToCStringLen(ctx, &len, argv[2]);
    bool ok = false;
    if (o && j && strlen(o) < sizeof s_store[0].origin && len <= STORE_MAX_JSON) {
        char *copy = (char *)malloc(len + 1);
        if (copy) {
            memcpy(copy, j, len + 1);
            char *old = NULL;
            uint64_t t = store_lock();
            int slot = -1;
            for (int i = 0; i < STORE_MAX && slot < 0; i++)
                if (s_store[i].json && s_store[i].kind == kind && !strcmp(s_store[i].origin, o)) slot = i;
            for (int i = 0; i < STORE_MAX && slot < 0; i++) if (!s_store[i].json) slot = i;
            if (slot < 0) slot = (int)(s_store_next++ % STORE_MAX);      /* full: the oldest slot goes */
            old = s_store[slot].json;
            s_store[slot].kind = kind;
            strcpy(s_store[slot].origin, o);
            s_store[slot].json = copy; s_store[slot].len = len;
            store_unlock(t);
            free(old);
            ok = true;
        }
    }
    if (o) JS_FreeCString(ctx, o);
    if (j) JS_FreeCString(ctx, j);
    return JS_NewBool(ctx, ok);
}

/* W.focusEl(el | null): a script focused (or blurred) an element; typing goes
 * to it when it is a text field. Scripts are told by the caller, not again. */
static JSValue h_focusEl(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0]) ? unwrap(ctx, argv[0]) : NULL;
    bool ok = web_page_focus_el(j->pg, n && n->type == LXB_DOM_NODE_TYPE_ELEMENT ? lxb_dom_interface_element(n) : NULL);
    j->focus_dirty = false;                 /* the script already knows */
    return JS_NewBool(ctx, ok);
}

/* W.hitTest(clientX, clientY): the element drawn at that viewport point, or null
 * (document.elementFromPoint). */
static JSValue h_hitTest(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    double x = 0, y = 0;
    if (argc < 2 || JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1])) return JS_NULL;
    if (!j->pg || !j->pg->root || x < 0 || y < 0) return JS_NULL;
    box_t *b = page_hit_box(j->pg, (float)x, (float)y + (float)j->pg->scroll_y);
    while (b && !b->el) b = b->parent;
    return b ? wrap(ctx, lxb_dom_interface_node(b->el)) : JS_NULL;
}

/* W.stylesReady(): the document's own sheets are in (sheets a script adds go in one by one after). */
static JSValue h_stylesReady(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewBool(ctx, J(ctx)->pg && J(ctx)->pg->css_parser != NULL);
}

/* W.htmlAll(): an object with [[IsHTMLDDA]] for document.all: falsy, typeof "undefined". */
static JSValue h_htmlAll(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JSValue o = JS_NewObject(ctx);
    if (!JS_IsException(o)) JS_SetIsHTMLDDA(ctx, o);
    return o;
}

static JSValue s_data(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    THIS_NODE();
    if (n->type != LXB_DOM_NODE_TYPE_TEXT && n->type != LXB_DOM_NODE_TYPE_COMMENT) return JS_UNDEFINED;
    size_t l = 0; const char *s = JS_ToCStringLen(ctx, &l, v);
    if (!s) return JS_EXCEPTION;
    lxb_dom_node_text_content_set(n, (const lxb_char_t *)s, l);
    JS_FreeCString(ctx, s);
    dirty(ctx);
    return JS_UNDEFINED;
}

/* ---- attributes ---- */

static JSValue m_getAttribute(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL();
    size_t nl; const char *name = arg_str(ctx, argc, argv, 0, &nl);
    if (!name) return JS_NULL;
    size_t vl = 0;
    const lxb_char_t *v = lxb_dom_element_get_attribute(el, (const lxb_char_t *)name, nl, &vl);
    JS_FreeCString(ctx, name);
    return v ? str_val(ctx, (const char *)v, vl) : JS_NULL;
}

static JSValue m_setAttribute(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL();
    size_t nl, vl;
    const char *name = arg_str(ctx, argc, argv, 0, &nl), *val = arg_str(ctx, argc, argv, 1, &vl);
    if (name) lxb_dom_element_set_attribute(el, (const lxb_char_t *)name, nl, (const lxb_char_t *)(val ? val : ""), val ? vl : 0);
    if (name) JS_FreeCString(ctx, name);
    if (val) JS_FreeCString(ctx, val);
    dirty(ctx);
    return JS_UNDEFINED;
}

static JSValue m_removeAttribute(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL();
    size_t nl; const char *name = arg_str(ctx, argc, argv, 0, &nl);
    if (name) { lxb_dom_element_remove_attribute(el, (const lxb_char_t *)name, nl); JS_FreeCString(ctx, name); }
    dirty(ctx);
    return JS_UNDEFINED;
}

static JSValue m_hasAttribute(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL();
    size_t nl; const char *name = arg_str(ctx, argc, argv, 0, &nl);
    bool r = name && lxb_dom_element_has_attribute(el, (const lxb_char_t *)name, nl);
    if (name) JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, r);
}

static JSValue m_getAttributeNames(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_EL();
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (lxb_dom_attr_t *at = lxb_dom_element_first_attribute(el); at; at = lxb_dom_element_next_attribute(at)) {
        size_t l = 0; const lxb_char_t *q = lxb_dom_attr_qualified_name(at, &l);
        JS_SetPropertyUint32(ctx, a, i++, str_val(ctx, (const char *)q, l));
    }
    return a;
}

/* ---- tree mutation ---- */

static lxb_dom_node_t *arg_node(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    return i < argc ? unwrap(ctx, argv[i]) : NULL;
}

/* Fragments insert their children. */
static void insert_before(lxb_dom_node_t *parent, lxb_dom_node_t *node, lxb_dom_node_t *ref) {
    if (node == ref) return;
    if (node->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT) {
        lxb_dom_node_t *c = node->first_child;
        while (c) { lxb_dom_node_t *nx = c->next; lxb_dom_node_remove(c); insert_before(parent, c, ref); c = nx; }
        return;
    }
    if (node->parent) lxb_dom_node_remove(node);
    if (ref && ref->parent == parent) lxb_dom_node_insert_before(ref, node);
    else lxb_dom_node_insert_child(parent, node);
}

static bool valid_insert(lxb_dom_node_t *parent, lxb_dom_node_t *node) {
    if (!node || (parent->type != LXB_DOM_NODE_TYPE_ELEMENT &&
        parent->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT &&
        parent->type != LXB_DOM_NODE_TYPE_DOCUMENT)) return false;
    if (node->type == LXB_DOM_NODE_TYPE_DOCUMENT) return false;
    for (lxb_dom_node_t *p = parent; p; p = p->parent) if (p == node) return false;
    return true;
}

static JSValue m_appendChild(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    lxb_dom_node_t *c = arg_node(ctx, argc, argv, 0);
    if (!valid_insert(n, c)) return JS_ThrowTypeError(ctx, "appendChild: invalid hierarchy");
    insert_before(n, c, NULL);
    dirty(ctx);
    return JS_DupValue(ctx, argv[0]);
}

static JSValue m_insertBefore(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    lxb_dom_node_t *c = arg_node(ctx, argc, argv, 0), *ref = arg_node(ctx, argc, argv, 1);
    if (!valid_insert(n, c) || (ref && ref->parent != n)) return JS_ThrowTypeError(ctx, "insertBefore: invalid hierarchy");
    insert_before(n, c, ref);
    dirty(ctx);
    return JS_DupValue(ctx, argv[0]);
}

static JSValue m_removeChild(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    lxb_dom_node_t *c = arg_node(ctx, argc, argv, 0);
    if (c && c->parent == n) { lxb_dom_node_remove(c); dirty(ctx); }
    return argc ? JS_DupValue(ctx, argv[0]) : JS_UNDEFINED;
}

static JSValue m_replaceChild(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    lxb_dom_node_t *nw = arg_node(ctx, argc, argv, 0), *old = arg_node(ctx, argc, argv, 1);
    if (!valid_insert(n, nw) || !old || old->parent != n) return JS_ThrowTypeError(ctx, "replaceChild: bad arguments");
    if (nw == old) return JS_DupValue(ctx, argv[1]);
    insert_before(n, nw, old);
    lxb_dom_node_remove(old);
    dirty(ctx);
    return JS_DupValue(ctx, argv[1]);
}

static JSValue m_remove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_NODE();
    if (n->parent) { lxb_dom_node_remove(n); dirty(ctx); }
    return JS_UNDEFINED;
}

static JSValue m_cloneNode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    bool deep = argc > 0 && JS_ToBool(ctx, argv[0]);
    lxb_dom_node_t *c = lxb_dom_node_clone(n, deep);
    /* Lexbor copies user; clones need fresh wrapper identities. */
    for (lxb_dom_node_t *p = c; p;) {
        p->user = NULL;
        if (p->first_child) { p = p->first_child; continue; }
        while (p != c && !p->next) p = p->parent;
        if (p == c) break;
        p = p->next;
    }
    return wrap(ctx, c);
}

/* Detached elements can outlive the CSS arena used by a previous layout. */
void js_clear_detached_styles(jsctx_t *j) {
    for (size_t i = 0; i < j->nwrap; i++) {
        lxb_dom_node_t *root = (lxb_dom_node_t *)JS_GetOpaque(j->wrappers[i], j->node_class);
        if (!root) continue;
        while (root->parent) root = root->parent;
        if (root->type == LXB_DOM_NODE_TYPE_DOCUMENT) continue;
        for (lxb_dom_node_t *p = root; p;) {
            if (p->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                lxb_dom_element_t *el = lxb_dom_interface_element(p);
                el->style = NULL; el->list = NULL;
            }
            if (p->first_child) { p = p->first_child; continue; }
            while (p != root && !p->next) p = p->parent;
            if (p == root) break;
            p = p->next;
        }
    }
}

static JSValue m_contains(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    lxb_dom_node_t *o = arg_node(ctx, argc, argv, 0);
    for (; o; o = o->parent) if (o == n) return JS_TRUE;
    return JS_FALSE;
}

static JSValue m_hasChildNodes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_NODE();
    return JS_NewBool(ctx, n->first_child != NULL);
}

static JSValue m_insertAdjacentHTML(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL(); (void)el;
    size_t pl, hl;
    const char *pos = arg_str(ctx, argc, argv, 0, &pl), *html = arg_str(ctx, argc, argv, 1, &hl);
    if (pos && html) {
        /* parse into a scratch element, then move the children */
        lxb_dom_element_t *tmp = lxb_dom_document_create_element(n->owner_document, (const lxb_char_t *)"div", 3, NULL);
        if (tmp) {
            lxb_html_element_inner_html_set(lxb_html_interface_element(tmp), (const lxb_char_t *)html, hl);
            lxb_dom_node_t *parent, *ref;
            if (w_ieq(pos, "beforebegin")) { parent = n->parent; ref = n; }
            else if (w_ieq(pos, "afterbegin")) { parent = n; ref = n->first_child; }
            else if (w_ieq(pos, "afterend")) { parent = n->parent; ref = n->next; }
            else { parent = n; ref = NULL; }
            if (parent) {
                lxb_dom_node_t *c = lxb_dom_interface_node(tmp)->first_child;
                while (c) { lxb_dom_node_t *nx = c->next; lxb_dom_node_remove(c); insert_before(parent, c, ref); c = nx; }
            }
            dirty(ctx);
        }
    }
    if (pos) JS_FreeCString(ctx, pos);
    if (html) JS_FreeCString(ctx, html);
    return JS_UNDEFINED;
}

/* ---- selectors ---- */

/* lxb_css_selectors_parse() leaves the list's memory pool installed in the
 * parser; detach it before freeing so the next parse creates a fresh one. */
static void free_selectors(jsctx_t *j, lxb_css_selector_list_t *list) {
    if (!list) return;
    if (j->sel_parser->memory == list->memory) j->sel_parser->memory = NULL;
    lxb_css_selector_list_destroy_memory(list);
}

typedef struct { JSContext *ctx; JSValue arr; uint32_t n; bool first_only; lxb_dom_node_t *root; } selq_t;

static lxb_status_t sel_cb(lxb_dom_node_t *node, lxb_css_selector_specificity_t spec, void *c) {
    (void)spec;
    selq_t *q = (selq_t *)c;
    if (node == q->root) return LXB_STATUS_OK;
    JS_SetPropertyUint32(q->ctx, q->arr, q->n++, wrap(q->ctx, node));
    return q->first_only ? LXB_STATUS_STOP : LXB_STATUS_OK;
}

static JSValue query(JSContext *ctx, lxb_dom_node_t *root, JSValueConst sel, bool first) {
    jsctx_t *j = J(ctx);
    size_t l; const char *s = JS_ToCStringLen(ctx, &l, sel);
    if (!s) return JS_EXCEPTION;
    lxb_css_selector_list_t *list = lxb_css_selectors_parse(j->sel_parser, (const lxb_char_t *)s, l);
    JS_FreeCString(ctx, s);
    if (!list) return first ? JS_NULL : JS_NewArray(ctx);
    selq_t q = { ctx, JS_NewArray(ctx), 0, first, root };
    lxb_selectors_find(j->selectors, root, list, sel_cb, &q);
    free_selectors(j, list);
    if (!first) return q.arr;
    JSValue r = q.n ? JS_GetPropertyUint32(ctx, q.arr, 0) : JS_NULL;
    JS_FreeValue(ctx, q.arr);
    return r;
}

static JSValue m_querySelector(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE(); if (!argc) return JS_NULL;
    return query(ctx, n, argv[0], true);
}
static JSValue m_querySelectorAll(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE(); if (!argc) return JS_NewArray(ctx);
    return query(ctx, n, argv[0], false);
}

typedef struct { bool hit; } matchq_t;
static lxb_status_t match_cb(lxb_dom_node_t *node, lxb_css_selector_specificity_t spec, void *c) {
    (void)node; (void)spec; ((matchq_t *)c)->hit = true; return LXB_STATUS_STOP;
}

static bool node_matches(JSContext *ctx, lxb_dom_node_t *n, const char *s, size_t l) {
    jsctx_t *j = J(ctx);
    lxb_css_selector_list_t *list = lxb_css_selectors_parse(j->sel_parser, (const lxb_char_t *)s, l);
    if (!list) return false;
    matchq_t m = { false };
    lxb_selectors_match_node(j->selectors, n, list, match_cb, &m);
    free_selectors(j, list);
    return m.hit;
}

static JSValue m_matches(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_EL(); (void)el;
    size_t l; const char *s = arg_str(ctx, argc, argv, 0, &l);
    if (!s) return JS_FALSE;
    bool r = node_matches(ctx, n, s, l);
    JS_FreeCString(ctx, s);
    return JS_NewBool(ctx, r);
}

static JSValue m_closest(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    size_t l; const char *s = arg_str(ctx, argc, argv, 0, &l);
    if (!s) return JS_NULL;
    JSValue r = JS_NULL;
    for (lxb_dom_node_t *p = n; p; p = p->parent)
        if (p->type == LXB_DOM_NODE_TYPE_ELEMENT && node_matches(ctx, p, s, l)) { r = wrap(ctx, p); break; }
    JS_FreeCString(ctx, s);
    return r;
}

/* ---- document ---- */

static lxb_dom_document_t *doc_of(lxb_dom_node_t *n) {
    return n->type == LXB_DOM_NODE_TYPE_DOCUMENT ? lxb_dom_interface_document(n) : n->owner_document;
}

static JSValue m_createElement(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    size_t l; const char *name = arg_str(ctx, argc, argv, 0, &l);
    if (!name) return JS_ThrowTypeError(ctx, "createElement: name required");
    char low[128]; size_t k = 0;
    for (; k < l && k < sizeof low - 1; k++) { char c = name[k]; low[k] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
    JS_FreeCString(ctx, name);
    lxb_dom_element_t *el = lxb_dom_document_create_element(doc_of(n), (const lxb_char_t *)low, k, NULL);
    return el ? wrap(ctx, lxb_dom_interface_node(el)) : JS_NULL;
}

/* document.createElementNS(ns, "prefix:name"): SVG and MathML elements are their own kind (React draws icons so). */
static JSValue m_createElementNS(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    size_t nl = 0, ql = 0;
    const char *ns = (argc > 0 && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) ? arg_str(ctx, argc, argv, 0, &nl) : NULL;
    const char *qn = arg_str(ctx, argc, argv, 1, &ql);
    if (!qn) { if (ns) JS_FreeCString(ctx, ns); return JS_ThrowTypeError(ctx, "createElementNS: name required"); }
    lxb_dom_document_t *d = doc_of(n);
    bool html = ns && !strcmp(ns, "http://www.w3.org/1999/xhtml");
    const char *local = qn; size_t ll = ql, pl = 0;
    for (size_t i = 0; i < ql; i++) if (qn[i] == ':') { pl = i; local = qn + i + 1; ll = ql - i - 1; break; }
    lxb_dom_element_t *el;
    if (html || !ns || !nl) {
        char low[128]; size_t k = 0;
        for (; k < ll && k < sizeof low - 1; k++) { char c = local[k]; low[k] = html && c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
        el = html ? lxb_dom_document_create_element(d, (const lxb_char_t *)low, k, NULL)
                  : lxb_dom_element_create(d, (const lxb_char_t *)low, k, NULL, 0, NULL, 0, NULL, 0, false);
    } else {
        el = lxb_dom_element_create(d, (const lxb_char_t *)local, ll, (const lxb_char_t *)ns, nl,
                                    pl ? (const lxb_char_t *)qn : NULL, pl, NULL, 0, false);
    }
    JS_FreeCString(ctx, qn); if (ns) JS_FreeCString(ctx, ns);
    return el ? wrap(ctx, lxb_dom_interface_node(el)) : JS_NULL;
}

static JSValue m_createTextNode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    size_t l = 0; const char *s = arg_str(ctx, argc, argv, 0, &l);
    lxb_dom_text_t *t = lxb_dom_document_create_text_node(doc_of(n), (const lxb_char_t *)(s ? s : ""), s ? l : 0);
    if (s) JS_FreeCString(ctx, s);
    return t ? wrap(ctx, lxb_dom_interface_node(t)) : JS_NULL;
}

static JSValue m_createDocumentFragment(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_NODE();
    lxb_dom_document_fragment_t *f = lxb_dom_document_create_document_fragment(doc_of(n));
    return f ? wrap(ctx, lxb_dom_interface_node(f)) : JS_NULL;
}

static JSValue m_getElementById(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    size_t l; const char *id = arg_str(ctx, argc, argv, 0, &l);
    if (!id) return JS_NULL;
    lxb_dom_collection_t *col = lxb_dom_collection_make(doc_of(n), 4);
    JSValue r = JS_NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(lxb_dom_document_element(doc_of(n)));
    if (col && root) {
        lxb_dom_elements_by_attr(lxb_dom_interface_element(root), col, (const lxb_char_t *)"id", 2,
                                 (const lxb_char_t *)id, l, false);
        if (lxb_dom_collection_length(col)) r = wrap(ctx, lxb_dom_interface_node(lxb_dom_collection_element(col, 0)));
    }
    if (col) lxb_dom_collection_destroy(col, true);
    JS_FreeCString(ctx, id);
    return r;
}

static JSValue g_documentElement(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    return wrap(ctx, lxb_dom_interface_node(lxb_dom_document_element(doc_of(n))));
}
static JSValue g_body(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    lxb_html_document_t *d = lxb_html_interface_document(doc_of(n));
    return wrap(ctx, d->body ? lxb_dom_interface_node(d->body) : NULL);
}
static JSValue g_head(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    lxb_html_document_t *d = lxb_html_interface_document(doc_of(n));
    return wrap(ctx, d->head ? lxb_dom_interface_node(d->head) : NULL);
}

static JSValue g_title(JSContext *ctx, JSValueConst this_val) {
    THIS_NODE();
    if (n->type != LXB_DOM_NODE_TYPE_DOCUMENT) {
        size_t vl = 0;
        const lxb_char_t *v = n->type == LXB_DOM_NODE_TYPE_ELEMENT ?
            lxb_dom_element_get_attribute(lxb_dom_interface_element(n), (const lxb_char_t *)"title", 5, &vl) : NULL;
        return str_val(ctx, (const char *)v, vl);
    }
    return JS_NewString(ctx, J(ctx)->pg->title);
}

static JSValue s_title(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    THIS_NODE();
    size_t l; const char *s = JS_ToCStringLen(ctx, &l, v);
    if (!s) return JS_EXCEPTION;
    if (n->type == LXB_DOM_NODE_TYPE_DOCUMENT) snprintf(J(ctx)->pg->title, sizeof J(ctx)->pg->title, "%s", s);
    else if (n->type == LXB_DOM_NODE_TYPE_ELEMENT)
        lxb_dom_element_set_attribute(lxb_dom_interface_element(n), (const lxb_char_t *)"title", 5, (const lxb_char_t *)s, l);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* document.write: parse and insert after the running script */
static JSValue m_write(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    THIS_NODE();
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *ref = j->current_script;
    lxb_html_document_t *d = lxb_html_interface_document(doc_of(n));
    lxb_dom_node_t *parent = ref ? ref->parent : (d->body ? lxb_dom_interface_node(d->body) : NULL);
    if (!parent) return JS_UNDEFINED;
    for (int i = 0; i < argc; i++) {
        size_t l; const char *s = JS_ToCStringLen(ctx, &l, argv[i]);
        if (!s) continue;
        lxb_dom_element_t *tmp = lxb_dom_document_create_element(doc_of(n), (const lxb_char_t *)"div", 3, NULL);
        if (tmp) {
            lxb_html_element_inner_html_set(lxb_html_interface_element(tmp), (const lxb_char_t *)s, l);
            lxb_dom_node_t *after = ref ? ref->next : NULL;
            lxb_dom_node_t *c = lxb_dom_interface_node(tmp)->first_child;
            while (c) { lxb_dom_node_t *nx = c->next; lxb_dom_node_remove(c); insert_before(parent, c, after); c = nx; }
        }
        JS_FreeCString(ctx, s);
    }
    dirty(ctx);
    return JS_UNDEFINED;
}

/* ---- geometry ---- */

static box_t *box_of(box_t *b, lxb_dom_element_t *el, float x, float y, float *ox, float *oy, int depth) {
    if (!b || depth > 400) return NULL;
    if (b->el == el && b->kind != K_TEXT) { *ox = x; *oy = y; return b; }
    bool sc = b->kind == K_ELEM && b->st->overflow != OV_VISIBLE && b->parent;
    float bx = sc ? x - b->sx : x, by = sc ? y - b->sy : y;
    for (box_t *c = b->first; c; c = c->next) {
        box_t *r = box_of(c, el, bx + c->x + c->rel_x, by + c->y + c->rel_y, ox, oy, depth + 1);
        if (r) return r;
    }
    return NULL;
}

static JSValue m_rect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_EL();
    page_t *pg = J(ctx)->pg;
    float x = 0, y = 0;
    box_t *b = pg->root ? box_of(pg->root, el, pg->root->x, pg->root->y, &x, &y, 0) : NULL;
    JSValue o = JS_NewObject(ctx);
    float w = b ? b->w : 0, h = b ? b->h : 0;
    y -= (float)pg->scroll_y;
    JS_SetPropertyStr(ctx, o, "x", JS_NewFloat64(ctx, x));
    JS_SetPropertyStr(ctx, o, "y", JS_NewFloat64(ctx, y));
    JS_SetPropertyStr(ctx, o, "left", JS_NewFloat64(ctx, x));
    JS_SetPropertyStr(ctx, o, "top", JS_NewFloat64(ctx, y));
    JS_SetPropertyStr(ctx, o, "width", JS_NewFloat64(ctx, w));
    JS_SetPropertyStr(ctx, o, "height", JS_NewFloat64(ctx, h));
    JS_SetPropertyStr(ctx, o, "right", JS_NewFloat64(ctx, x + w));
    JS_SetPropertyStr(ctx, o, "bottom", JS_NewFloat64(ctx, y + h));
    return o;
}

/* ---- computed style subset ---- */
static JSValue m_computed(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv; THIS_EL();
    page_t *pg = J(ctx)->pg;
    float x, y;
    box_t *b = pg->root ? box_of(pg->root, el, 0, 0, &x, &y, 0) : NULL;
    JSValue o = JS_NewObject(ctx);
    static const char *disp[] = { "none", "block", "inline", "inline-block", "list-item", "flex", "inline-flex",
        "grid", "inline-grid", "table", "inline-table", "table-row", "table-cell", "table-row-group",
        "table-caption", "table-column", "contents", "flow-root" };
    if (b) {
        const style_t *st = b->st;
        char buf[64];
        JS_SetPropertyStr(ctx, o, "display", JS_NewString(ctx, st->display < 18 ? disp[st->display] : "block"));
        JS_SetPropertyStr(ctx, o, "visibility", JS_NewString(ctx, st->visibility ? "hidden" : "visible"));
        JS_SetPropertyStr(ctx, o, "position", JS_NewString(ctx, (const char *[]){"static","relative","absolute","fixed","sticky"}[st->position]));
        snprintf(buf, sizeof buf, "%gpx", st->font_size); JS_SetPropertyStr(ctx, o, "fontSize", JS_NewString(ctx, buf));
        snprintf(buf, sizeof buf, "rgb(%u, %u, %u)", (st->color >> 16) & 255, (st->color >> 8) & 255, st->color & 255);
        JS_SetPropertyStr(ctx, o, "color", JS_NewString(ctx, buf));
        snprintf(buf, sizeof buf, "%gpx", b->w); JS_SetPropertyStr(ctx, o, "width", JS_NewString(ctx, buf));
        snprintf(buf, sizeof buf, "%gpx", b->h); JS_SetPropertyStr(ctx, o, "height", JS_NewString(ctx, buf));
        snprintf(buf, sizeof buf, "%g", st->opacity); JS_SetPropertyStr(ctx, o, "opacity", JS_NewString(ctx, buf));
#define CS_STR(k, v) JS_SetPropertyStr(ctx, o, k, JS_NewString(ctx, v))
#define CS_PX(k, v) do { snprintf(buf, sizeof buf, "%gpx", (double)(v)); CS_STR(k, buf); } while (0)
#define CS_RGBA(k, c) do { u32 c_ = (c); if ((c_ >> 24) == 255) snprintf(buf, sizeof buf, "rgb(%u, %u, %u)", (c_ >> 16) & 255, (c_ >> 8) & 255, c_ & 255); \
        else snprintf(buf, sizeof buf, "rgba(%u, %u, %u, %g)", (c_ >> 16) & 255, (c_ >> 8) & 255, c_ & 255, (double)((c_ >> 24) & 255) / 255.0); CS_STR(k, buf); } while (0)
        CS_RGBA("backgroundColor", st->bg_color);
        static const char *side[4] = { "Top", "Right", "Bottom", "Left" };
        static const char *bsn[] = { "none", "solid", "dashed", "dotted", "double", "solid" };
        for (int i = 0; i < 4; i++) {
            char k[40];
            snprintf(k, sizeof k, "margin%s", side[i]); CS_PX(k, b->m[i]);
            snprintf(k, sizeof k, "padding%s", side[i]); CS_PX(k, b->p[i]);
            snprintf(k, sizeof k, "border%sWidth", side[i]); CS_PX(k, b->b[i]);
            snprintf(k, sizeof k, "border%sStyle", side[i]); CS_STR(k, st->border_style[i] < 6 ? bsn[st->border_style[i]] : "solid");
            snprintf(k, sizeof k, "border%sColor", side[i]); CS_RGBA(k, st->border_color[i]);
        }
        snprintf(buf, sizeof buf, "%gpx %gpx %gpx %gpx", b->m[0], b->m[1], b->m[2], b->m[3]); CS_STR("margin", buf);
        snprintf(buf, sizeof buf, "%gpx %gpx %gpx %gpx", b->p[0], b->p[1], b->p[2], b->p[3]); CS_STR("padding", buf);
        static const char *rk[4] = { "borderTopLeftRadius", "borderTopRightRadius", "borderBottomRightRadius", "borderBottomLeftRadius" };
        for (int i = 0; i < 4; i++) CS_PX(rk[i], st->radius[i]);
        CS_PX("borderRadius", st->radius[0]);
        const char *ov = st->overflow == OV_HIDDEN ? "hidden" : st->overflow == OV_SCROLL ? "auto" : "visible";
        CS_STR("overflow", ov); CS_STR("overflowX", ov); CS_STR("overflowY", ov);
        if (st->z_auto) CS_STR("zIndex", "auto"); else { snprintf(buf, sizeof buf, "%d", (int)st->z_index); CS_STR("zIndex", buf); }
        snprintf(buf, sizeof buf, "%u", (unsigned)st->font_weight); CS_STR("fontWeight", buf);
        CS_STR("fontStyle", st->italic ? "italic" : "normal");
        CS_STR("fontFamily", st->font_family == FF_MONO ? "monospace" : st->font_family == FF_SERIF ? "serif" : "sans-serif");
        if (st->line_height > 0) CS_PX("lineHeight", st->line_height); else CS_STR("lineHeight", "normal");
        { static const char *v_textAlign[] = { "start", "right", "center", "justify" }; CS_STR("textAlign", v_textAlign[st->text_align & 3]); }
        { static const char *v_whiteSpace[] = { "normal", "nowrap", "pre", "pre-wrap", "pre-line" }; CS_STR("whiteSpace", v_whiteSpace[st->white_space < 5 ? st->white_space : 0]); }
        { static const char *v_textTransform[] = { "none", "uppercase", "lowercase", "capitalize" }; CS_STR("textTransform", v_textTransform[st->text_transform & 3]); }
        CS_STR("boxSizing", st->box_sizing == BOX_BORDER ? "border-box" : "content-box");
        { static const char *v_flexDirection[] = { "row", "row-reverse", "column", "column-reverse" }; CS_STR("flexDirection", v_flexDirection[st->flex_dir & 3]); }
        CS_STR("flexWrap", st->flex_wrap ? "wrap" : "nowrap");
        static const char *jc[] = { "flex-start", "flex-end", "center", "space-between", "space-around", "space-evenly", "stretch", "baseline" };
        CS_STR("justifyContent", st->justify < 8 ? jc[st->justify] : "normal");
        CS_STR("alignItems", st->align_items < 8 ? jc[st->align_items] : "normal");
        snprintf(buf, sizeof buf, "%g", st->grow); CS_STR("flexGrow", buf);
        snprintf(buf, sizeof buf, "%g", st->shrink); CS_STR("flexShrink", buf);
        CS_PX("rowGap", st->row_gap); CS_PX("columnGap", st->col_gap);
        CS_STR("float", st->float_ == FL_LEFT ? "left" : st->float_ == FL_RIGHT ? "right" : "none");
        CS_STR("pointerEvents", st->no_pointer ? "none" : "auto");
        CS_STR("cursor", st->cursor_pointer ? "pointer" : "auto");
        CS_PX("letterSpacing", st->letter_spacing);
        CS_STR("textDecorationLine", st->deco & DECO_UNDER ? "underline" : st->deco & DECO_THROUGH ? "line-through" : "none");
        if (st->has_tf) {
            float tx = st->tx + st->tx_pct * b->w / 100.0f, ty = st->ty + st->ty_pct * b->h / 100.0f;
            snprintf(buf, sizeof buf, "matrix(%g, 0, 0, %g, %g, %g)", st->tscale, st->tscale, tx, ty); CS_STR("transform", buf);
        } else CS_STR("transform", "none");
        static const char *ik[4] = { "top", "right", "bottom", "left" };
        for (int i = 0; i < 4; i++) {
            if (st->position == POS_STATIC || st->inset[i].u == L_AUTO) CS_STR(ik[i], "auto");
            else CS_PX(ik[i], len_px(st->inset[i], i == 0 || i == 2 ? (b->parent ? b->parent->h : 0) : (b->parent ? b->parent->w : 0), 0));
        }
#undef CS_STR
#undef CS_PX
#undef CS_RGBA
    } else if (pg->root) {                 /* laid out, and no box: not displayed */
        JS_SetPropertyStr(ctx, o, "display", JS_NewString(ctx, "none"));
    }                                      /* not laid out yet: the script gets initial values */
    return o;
}

/* ------------------------------------------------------------------ */
/*  __weave host object                                                */
/* ------------------------------------------------------------------ */

static JSValue h_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    char line[512]; size_t o = 0;
    for (int i = 0; i < argc && o < sizeof line - 2; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (!s) continue;
        o += (size_t)snprintf(line + o, sizeof line - o, "%s%s", i ? " " : "", s);
        JS_FreeCString(ctx, s);
    }
    if (o >= sizeof line) o = sizeof line - 1;
    line[o] = 0;
    web_log("js: %s", line);
    return JS_UNDEFINED;
}

static JSValue h_setTimer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_NewInt32(ctx, 0);
    int32_t ms = 0, rep = 0;
    if (argc > 1) JS_ToInt32(ctx, &ms, argv[1]);
    if (argc > 2) JS_ToInt32(ctx, &rep, argv[2]);
    if (ms < 0) ms = 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        jtimer_t *t = &j->timers[i];
        if (t->used) continue;
        t->used = true; t->id = ++j->next_timer;
        t->due = now_ms() + (uint64_t)ms;
        t->interval = rep == 1 ? (ms < 10 ? 10 : ms) : 0;
        t->frame = rep == 2;
        t->fn = JS_DupValue(ctx, argv[0]);
        return JS_NewInt32(ctx, t->id);
    }
    { static int warned; if (!warned++) web_log("js: timer table full (%d)", JS_MAX_TIMERS); }
    return JS_NewInt32(ctx, 0);
}

static JSValue h_clearTimer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    int32_t id = 0;
    if (argc) JS_ToInt32(ctx, &id, argv[0]);
    for (int i = 0; i < JS_MAX_TIMERS; i++)
        if (j->timers[i].used && j->timers[i].id == id) {
            JS_FreeValue(ctx, j->timers[i].fn);
            j->timers[i].used = false;
        }
    return JS_UNDEFINED;
}

static JSValue h_navigate(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    if (s) { url_resolve(j->pg->url, s, j->nav, sizeof j->nav); JS_FreeCString(ctx, s); }
    return JS_UNDEFINED;
}

/* W.submitForm(form, submitter|null): a script submits a form (no second "submit" event). */
int web_form_submit(page_t *pg, lxb_dom_element_t *form, lxb_dom_element_t *submitter, char *url, size_t cap);
static JSValue h_submitForm(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *f = argc > 0 ? (lxb_dom_node_t *)JS_GetOpaque(argv[0], j->node_class) : NULL;
    lxb_dom_node_t *s = argc > 1 ? (lxb_dom_node_t *)JS_GetOpaque(argv[1], j->node_class) : NULL;
    if (!f || f->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_UNDEFINED;
    char url[2048] = "";
    int r = web_form_submit(j->pg, lxb_dom_interface_element(f), s && s->type == LXB_DOM_NODE_TYPE_ELEMENT ? lxb_dom_interface_element(s) : NULL, url, sizeof url);
    if (r == WEB_ACT_NAVIGATE && url[0]) snprintf(j->nav, sizeof j->nav, "%s", url);
    dirty(ctx);
    return JS_UNDEFINED;
}

static JSValue h_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewFloat64(ctx, (double)now_ms());
}

static JSValue h_media(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    bool r = s && css_media_matches(J(ctx)->pg, s);
    if (s) JS_FreeCString(ctx, s);
    return JS_NewBool(ctx, r);
}

static JSValue h_scrollTo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int32_t y = 0;
    if (argc > 1) JS_ToInt32(ctx, &y, argv[1]);
    J(ctx)->scroll_req = y < 0 ? 0 : y;
    return JS_UNDEFINED;
}

/* W.cookieGet() / W.cookieSet(text): document.cookie, kept by the platform's jar. */
static JSValue h_cookieGet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    char buf[4096];
    buf[0] = 0;
    if (g_web.cookie_get) g_web.cookie_get(g_web.ctx, J(ctx)->pg->url, buf, sizeof buf);
    return JS_NewString(ctx, buf);
}
static JSValue h_cookieSet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    if (s && g_web.cookie_set) g_web.cookie_set(g_web.ctx, J(ctx)->pg->url, s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* W.fetchText(url, method, body, type): a blocking request relative to the page
 * (GET when only the URL is given). Before, this was:
 * W.fetchText(url): blocking GET relative to the page; the body as text, or null
 * (blocked tracker, network error, empty, too large). Backs fetch() and XHR. */
static JSValue h_fetchText(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!s || !g_web.fetch) { if (s) JS_FreeCString(ctx, s); return JS_NULL; }
    char url[1024];
    url_resolve(j->pg->url, s, url, sizeof url);
    JS_FreeCString(ctx, s);
    if (strncmp(url, "http", 4) != 0 && strncmp(url, "data:", 5) != 0) return JS_NULL;
    if (web_url_blocked(j->pg, url)) return JS_NULL;
    size_t len = 0;
    unsigned char *body = NULL;
    const char *method = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (method && strcasecmp(method, "GET") != 0 && strcasecmp(method, "HEAD") != 0) {
        /* POST, PUT, ...: through the platform's request hook, with the body and its type */
        size_t bl = 0;
        const char *rb = argc > 2 ? JS_ToCStringLen(ctx, &bl, argv[2]) : NULL;
        const char *ct = argc > 3 ? JS_ToCString(ctx, argv[3]) : NULL;
        if (g_web.request && strncmp(url, "http", 4) == 0)
            body = g_web.request(g_web.ctx, method, url, ct && ct[0] ? ct : "text/plain;charset=UTF-8",
                                 (const unsigned char *)rb, rb ? bl : 0, j->pg->url, &len, NULL, 0);
        if (rb) JS_FreeCString(ctx, rb);
        if (ct) JS_FreeCString(ctx, ct);
    } else body = g_web.fetch(g_web.ctx, url, &len, NULL, 0);
    if (method) JS_FreeCString(ctx, method);
    if (!body) return JS_NULL;
    JSValue r = (len > 0 && len <= (2u << 20)) ? JS_NewStringLen(ctx, (const char *)body, len) : JS_NULL;
    free(body);
    return r;
}

static bool eval_any(jsctx_t *j, const char *src, size_t len, const char *name, bool module, bool jobs);

/* Every network read a script causes goes through here: the time it takes is
 * the network's, not the script's, so it is given back to the running budget. */
static unsigned char *js_fetch(jsctx_t *j, const char *url, size_t *len) {
    if (!g_web.fetch) return NULL;
    uint64_t t0 = now_ms();
    unsigned char *body = g_web.fetch(g_web.ctx, url, len, NULL, 0);
    uint64_t dt = now_ms() - t0;
    j->fetch_ms += dt;
    if (j->deadline) j->deadline += dt;
    if (dt >= 1000 || (body && *len >= 512 * 1024)) {   /* where page loads spend their time */
        const char *tail = url; size_t ul = strlen(url);
        if (ul > 70) tail = url + ul - 70;
        web_log("js: fetched %u KB in %u ms (%u KB/s) ...%s", (unsigned)(body ? *len / 1024 : 0), (unsigned)dt,
                (unsigned)(dt ? (body ? *len : 0) / dt : 0), tail);
    }
    return body;
}

/* W.random(n): n random bytes as an ArrayBuffer (crypto.getRandomValues). */
static JSValue h_random(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int32_t n = 0;
    if (argc) JS_ToInt32(ctx, &n, argv[0]);
    if (n < 0) n = 0;
    if (n > 65536) n = 65536;
    uint8_t *buf = (uint8_t *)malloc((size_t)n + 1);
    if (!buf) return JS_ThrowOutOfMemory(ctx);
    if (g_web.random) g_web.random(g_web.ctx, buf, (size_t)n);
    else {                               /* a platform without a source (the host renderer): varied, not secret */
        static uint64_t s;
        if (!s) s = now_ms() * 2654435761u + 88172645463325252ull;
        for (int i = 0; i < n; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; buf[i] = (uint8_t)(s >> 24); }
    }
    JSValue r = JS_NewArrayBufferCopy(ctx, buf, (size_t)n);
    free(buf);
    return r;
}

/* W.mediaPlay(url) / W.mediaStop(): the platform's player. */
static JSValue h_mediaPlay(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!s) return JS_FALSE;
    char url[1024];
    url_resolve(j->pg->url, s, url, sizeof url);
    JS_FreeCString(ctx, s);
    int kind = 1;
    if (argc > 2) JS_ToInt32(ctx, &kind, argv[2]);
    if (kind < 1 || kind > 3) kind = 1;
    lxb_dom_node_t *n = argc > 1 ? unwrap(ctx, argv[1]) : NULL;
    bool ok = g_web.media && !strncmp(url, "http", 4) && !web_url_blocked(j->pg, url) && g_web.media(g_web.ctx, url, kind);
    if (ok && n && n->type == LXB_DOM_NODE_TYPE_ELEMENT) j->pg->media_el = lxb_dom_interface_element(n);
    return JS_NewBool(ctx, ok);
}
/* W.mediaState(el): [position, duration, paused] when el is what plays, else null. */
static JSValue h_mediaState(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? unwrap(ctx, argv[0]) : NULL;
    double pos = 0, dur = 0; int paused = 1;
    if (!n || !g_web.media_state || (void *)lxb_dom_interface_element(n) != (void *)j->pg->media_el ||
        !g_web.media_state(g_web.ctx, &pos, &dur, &paused)) return JS_NULL;
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewFloat64(ctx, pos));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewFloat64(ctx, dur > 0 ? dur : NAN));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewBool(ctx, paused));
    return a;
}
static JSValue h_mediaStop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (g_web.media) g_web.media(g_web.ctx, NULL, 0);
    return JS_UNDEFINED;
}

/* W.currentScript(): the <script> element being run, or null. */
static JSValue h_currentScript(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return wrap(ctx, J(ctx)->current_script);
}

/* W.runScript(src, isModule, element, text): run a script a script added to the
 * page. With text, that text; otherwise the file at src is fetched. Returns
 * whether it loaded and ran without throwing. */
static JSValue h_runScript(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    bool module = argc > 1 && JS_ToBool(ctx, argv[1]);
    lxb_dom_node_t *el = argc > 2 ? unwrap(ctx, argv[2]) : NULL;
    lxb_dom_node_t *prev = j->current_script;
    uint64_t old = j->deadline, t0 = now_ms(), f0 = j->fetch_ms;
    bool ok = false;
    j->current_script = module ? NULL : el;
    if (argc > 3 && JS_IsString(argv[3])) {
        size_t len = 0;
        const char *text = JS_ToCStringLen(ctx, &len, argv[3]);
        if (text) {
            char name[1100];
            if (module) snprintf(name, sizeof name, "%s#module-%d", j->pg->url, ++j->inline_mods);
            else snprintf(name, sizeof name, "<inline>");
            j->deadline = now_ms() + JS_SCRIPT_BUDGET;
            css_note_script_names(j->pg, text, len);
            ok = eval_any(j, text, len, name, module, false);
            JS_FreeCString(ctx, text);
        }
    } else if (argc > 0) {
        const char *s = JS_ToCString(ctx, argv[0]);
        char url[1024];
        url[0] = 0;
        if (s) { url_resolve(j->pg->url, s, url, sizeof url); JS_FreeCString(ctx, s); }
        if (url[0] && j->dyn_scripts < JS_MAX_DYN_SCRIPTS && !web_url_blocked(j->pg, url)) {
            size_t len = 0;
            j->deadline = 0;
            unsigned char *body = js_fetch(j, url, &len);
            if (body) {
                j->dyn_scripts++;
                j->deadline = now_ms() + JS_SCRIPT_BUDGET;
                css_note_script_names(j->pg, (const char *)body, len);
                ok = eval_any(j, (const char *)body, len, url, module, false);
                free(body);
            }
        }
    }
    j->current_script = prev;
    /* the caller's budget does not pay for this script or its download */
    j->deadline = old ? old + (now_ms() - t0) : 0;
    (void)f0;
    return JS_NewBool(ctx, ok);
}

/* document.createComment(text) */
static JSValue m_createComment(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    size_t len = 0;
    const char *s = arg_str(ctx, argc, argv, 0, &len);
    lxb_dom_comment_t *c = lxb_dom_document_create_comment(lxb_dom_interface_document(j->pg->doc), (const lxb_char_t *)(s ? s : ""), s ? len : 0);
    if (s) JS_FreeCString(ctx, s);
    return c ? wrap(ctx, lxb_dom_interface_node(c)) : JS_NULL;
}

/* <template>._tcontent(): the fragment its markup was parsed into, or null. */
static JSValue m_templateContent(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    THIS_NODE();
    if (n->type != LXB_DOM_NODE_TYPE_ELEMENT || lxb_dom_node_tag_id(n) != LXB_TAG_TEMPLATE) return JS_NULL;
    lxb_html_template_element_t *t = lxb_html_interface_template(n);
    return t && t->content ? wrap(ctx, lxb_dom_interface_node(t->content)) : JS_NULL;
}

/* ---- bytes from a script: a Uint8Array or an ArrayBuffer ---- */
static const uint8_t *js_bytes(JSContext *ctx, JSValueConst v, size_t *len) {
    size_t n = 0;
    uint8_t *p = JS_GetUint8Array(ctx, &n, v);
    if (!p) { JS_FreeValue(ctx, JS_GetException(ctx)); p = JS_GetArrayBuffer(ctx, &n, v); }
    if (!p) { JS_FreeValue(ctx, JS_GetException(ctx)); *len = 0; return NULL; }
    *len = n;
    return p;
}

/* W.utf8Decode(bytes) / W.utf8Encode(string): TextDecoder / TextEncoder, natively. */
static JSValue h_utf8Decode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    size_t n = 0;
    const uint8_t *p = argc ? js_bytes(ctx, argv[0], &n) : NULL;
    if (!p || !n) return JS_NewString(ctx, "");
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }
    return JS_NewStringLen(ctx, (const char *)p, n);
}
static JSValue h_utf8Encode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    size_t n = 0;
    const char *s = argc ? JS_ToCStringLen(ctx, &n, argv[0]) : NULL;
    if (!s) return JS_NewUint8ArrayCopy(ctx, (const uint8_t *)"", 0);
    JSValue r = JS_NewUint8ArrayCopy(ctx, (const uint8_t *)s, n);
    JS_FreeCString(ctx, s);
    return r;
}

static int mse_arg(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    int32_t v = -1;
    if (argc > i) JS_ToInt32(ctx, &v, argv[i]);
    jsctx_t *j = J(ctx);
    for (int k = 0; k < j->nmse; k++) if (j->mse[k] == v) return v;   /* only this page's own sessions */
    return -1;
}

/* W.mseCreate(): a Media Source session, or -1. */
static JSValue h_mseCreate(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    jsctx_t *j = J(ctx);
    if (j->nmse >= 4) return JS_NewInt32(ctx, -1);
    int s = web_mse_create();
    if (s >= 0) j->mse[j->nmse++] = s;
    return JS_NewInt32(ctx, s);
}
static JSValue h_mseFree(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    int s = mse_arg(ctx, argc, argv, 0);
    if (s < 0) return JS_UNDEFINED;
    if (g_web.media_ctl && j->pg->media_mse == s) { g_web.media_ctl(g_web.ctx, WEB_MEDIA_STOP, 0); j->pg->media_mse = -1; }
    web_mse_free(s);
    for (int k = 0; k < j->nmse; k++) if (j->mse[k] == s) { j->mse[k] = j->mse[--j->nmse]; break; }
    return JS_UNDEFINED;
}
/* W.mseAdd(s, mime): a buffer index, or -1. */
static JSValue h_mseAdd(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    const char *m = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    int r = s >= 0 && m ? web_mse_add(s, m) : -1;
    if (m) JS_FreeCString(ctx, m);
    return JS_NewInt32(ctx, r);
}
/* W.mseAppend(s, b, bytes, playPos): 0, -1 (bad media), -2 (full). */
static JSValue h_mseAppend(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t b = -1; double pos = 0;
    if (argc > 1) JS_ToInt32(ctx, &b, argv[1]);
    if (argc > 3) JS_ToFloat64(ctx, &pos, argv[3]);
    size_t n = 0;
    const uint8_t *p = argc > 2 ? js_bytes(ctx, argv[2], &n) : NULL;
    if (s < 0 || !p) return JS_NewInt32(ctx, -1);
    return JS_NewInt32(ctx, web_mse_append(s, b, p, n, pos));
}
static JSValue h_mseRemove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t b = -1; double a = 0, e = 0;
    if (argc > 3) { JS_ToInt32(ctx, &b, argv[1]); JS_ToFloat64(ctx, &a, argv[2]); JS_ToFloat64(ctx, &e, argv[3]); }
    if (s >= 0) web_mse_remove(s, b, a, e);
    return JS_UNDEFINED;
}
static JSValue h_mseAbort(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t b = -1;
    if (argc > 1) JS_ToInt32(ctx, &b, argv[1]);
    if (s >= 0) web_mse_abort(s, b);
    return JS_UNDEFINED;
}
/* W.mseBuffered(s, b): [start0, end0, start1, end1, ...] */
static JSValue h_mseBuffered(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t b = -1;
    if (argc > 1) JS_ToInt32(ctx, &b, argv[1]);
    double r[64];
    int n = s >= 0 ? web_mse_buffered(s, b, r, 32) : 0;
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < 2 * n; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewFloat64(ctx, r[i]));
    return a;
}
/* W.mseInfo(s, b): [hasInit, width, height, video, audio] */
static JSValue h_mseInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t b = -1;
    if (argc > 1) JS_ToInt32(ctx, &b, argv[1]);
    int w = 0, h = 0; bool v = false, au = false;
    bool has = s >= 0 && web_mse_info(s, b, &w, &h, &v, &au);
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewBool(ctx, has));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, w));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, h));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewBool(ctx, v));
    JS_SetPropertyUint32(ctx, a, 4, JS_NewBool(ctx, au));
    return a;
}
static JSValue h_mseDuration(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    double d = 0;
    if (argc > 1) JS_ToFloat64(ctx, &d, argv[1]);
    if (s >= 0) web_mse_set_duration(s, d);
    return JS_UNDEFINED;
}
static JSValue h_mseEnded(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int s = mse_arg(ctx, argc, argv, 0);
    if (s >= 0) web_mse_set_ended(s, argc > 1 && JS_ToBool(ctx, argv[1]));
    return JS_UNDEFINED;
}
/* W.msePlay(s, el, kind): start the platform's player on a session. */
static JSValue h_msePlay(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    int s = mse_arg(ctx, argc, argv, 0);
    int32_t kind = 2; double start = 0;
    if (argc > 2) JS_ToInt32(ctx, &kind, argv[2]);
    if (argc > 3) JS_ToFloat64(ctx, &start, argv[3]);
    if (kind != 2 && kind != 3) kind = 2;
    lxb_dom_node_t *n = argc > 1 ? unwrap(ctx, argv[1]) : NULL;
    bool ok = s >= 0 && g_web.mse_play && g_web.mse_play(g_web.ctx, s, kind, start);
    if (ok) {
        j->pg->media_mse = s;
        if (n && n->type == LXB_DOM_NODE_TYPE_ELEMENT) j->pg->media_el = lxb_dom_interface_element(n);
    }
    return JS_NewBool(ctx, ok);
}
/* W.mediaCtl(op, value): pause, seek, volume, mute, stop the platform's player. */
static JSValue h_mediaCtl(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int32_t op = 0; double v = 0;
    if (argc > 0) JS_ToInt32(ctx, &op, argv[0]);
    if (argc > 1) JS_ToFloat64(ctx, &v, argv[1]);
    if (g_web.media_ctl && op >= WEB_MEDIA_PAUSE && op <= WEB_MEDIA_STOP) g_web.media_ctl(g_web.ctx, op, v);
    return JS_UNDEFINED;
}
/* W.mediaInfo(el): {pos, dur, paused, buffering, ended, vw, vh, volume, muted,
 * dropped, shown} when el is what the player plays, else null. */
static JSValue h_mediaInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? unwrap(ctx, argv[0]) : NULL;
    web_media_info_t mi; memset(&mi, 0, sizeof mi);
    if (!n || !g_web.media_info || (void *)lxb_dom_interface_element(n) != (void *)j->pg->media_el ||
        !g_web.media_info(g_web.ctx, &mi)) return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "pos", JS_NewFloat64(ctx, mi.pos));
    JS_SetPropertyStr(ctx, o, "dur", JS_NewFloat64(ctx, mi.dur));
    JS_SetPropertyStr(ctx, o, "paused", JS_NewBool(ctx, mi.paused));
    JS_SetPropertyStr(ctx, o, "buffering", JS_NewBool(ctx, mi.buffering));
    JS_SetPropertyStr(ctx, o, "ended", JS_NewBool(ctx, mi.ended));
    JS_SetPropertyStr(ctx, o, "active", JS_NewBool(ctx, mi.active));
    JS_SetPropertyStr(ctx, o, "vw", JS_NewInt32(ctx, mi.vw));
    JS_SetPropertyStr(ctx, o, "vh", JS_NewInt32(ctx, mi.vh));
    JS_SetPropertyStr(ctx, o, "volume", JS_NewFloat64(ctx, mi.volume));
    JS_SetPropertyStr(ctx, o, "muted", JS_NewBool(ctx, mi.muted));
    JS_SetPropertyStr(ctx, o, "dropped", JS_NewUint32(ctx, mi.dropped));
    JS_SetPropertyStr(ctx, o, "shown", JS_NewUint32(ctx, mi.shown));
    return o;
}

/* W.netStart(method, url, headers, body): an asynchronous request; its handle
 * (> 0), or 0 when the platform cannot (the caller falls back to fetchText).
 * When it finishes, __weave.netDone(handle, status, url, type, headers, bytes)
 * runs from the timer step. */
static JSValue h_netStart(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    if (!g_web.net_start || j->nnet >= JS_MAX_NETS || argc < 2) return JS_NewInt32(ctx, 0);
    const char *method = JS_ToCString(ctx, argv[0]);
    const char *u = JS_ToCString(ctx, argv[1]);
    const char *hd = argc > 2 && JS_IsString(argv[2]) ? JS_ToCString(ctx, argv[2]) : NULL;
    char url[2048];
    url[0] = 0;
    if (u) url_resolve(j->pg->url, u, url, sizeof url);
    int h = 0;
    if (method && url[0] && (!strncmp(url, "http", 4)) && !web_url_blocked(j->pg, url)) {
        size_t bl = 0;
        const uint8_t *body = NULL;
        const char *sbody = NULL;
        if (argc > 3 && JS_IsString(argv[3])) { sbody = JS_ToCStringLen(ctx, &bl, argv[3]); body = (const uint8_t *)sbody; }
        else if (argc > 3 && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) body = js_bytes(ctx, argv[3], &bl);
        web_req_t rq = { method, url, hd, body, bl, j->pg->url };
        h = g_web.net_start(g_web.ctx, &rq);
        if (sbody) JS_FreeCString(ctx, sbody);
        if (h > 0) j->nets[j->nnet++] = h;
    } else if (method && url[0]) h = -1;                 /* refused (a tracker): the caller reports a network error */
    if (method) JS_FreeCString(ctx, method);
    if (u) JS_FreeCString(ctx, u);
    if (hd) JS_FreeCString(ctx, hd);
    return JS_NewInt32(ctx, h);
}
static JSValue h_netCancel(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    int32_t h = 0;
    if (argc) JS_ToInt32(ctx, &h, argv[0]);
    for (int k = 0; k < j->nnet; k++) if (j->nets[k] == h) {
        if (g_web.net_cancel) g_web.net_cancel(g_web.ctx, h);
        j->nets[k] = j->nets[--j->nnet];
        break;
    }
    return JS_UNDEFINED;
}

static void report_exception(JSContext *ctx, const char *where);

/* Hand finished requests to the script. Returns how many finished. */
static int poll_nets(jsctx_t *j) {
    if (!j->nnet || !g_web.net_poll) return 0;
    int done = 0;
    JSContext *ctx = j->ctx;
    JSValue global = JS_GetGlobalObject(ctx), host = JS_GetPropertyStr(ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(ctx, host, "netDone");
    for (int k = 0; k < j->nnet; k++) {
        web_resp_t rs; memset(&rs, 0, sizeof rs);
        int r = g_web.net_poll(g_web.ctx, j->nets[k], &rs);
        if (r == 0) continue;
        int h = j->nets[k];
        j->nets[k] = j->nets[--j->nnet]; k--;
        done++;
        if (r < 0) { rs.status = 0; }
        if (JS_IsFunction(ctx, fn)) {
            JSValue args[6];
            args[0] = JS_NewInt32(ctx, h);
            args[1] = JS_NewInt32(ctx, rs.status);
            args[2] = JS_NewString(ctx, rs.final_url);
            args[3] = JS_NewString(ctx, rs.content_type);
            args[4] = JS_NewString(ctx, rs.headers ? rs.headers : "");
            args[5] = rs.body && rs.len <= JS_NET_MAX ? JS_NewArrayBufferCopy(ctx, rs.body, rs.len) : JS_NewArrayBufferCopy(ctx, (const uint8_t *)"", 0);
            JSValue res = JS_Call(ctx, fn, host, 6, args);
            if (JS_IsException(res)) report_exception(ctx, "network");
            JS_FreeValue(ctx, res);
            for (int a = 0; a < 6; a++) JS_FreeValue(ctx, args[a]);
        }
        free(rs.body); free(rs.headers);
    }
    JS_FreeValue(ctx, fn); JS_FreeValue(ctx, host); JS_FreeValue(ctx, global);
    return done;
}

/* W.fullscreen(on): the page enters / leaves full screen (the browser follows). */
static JSValue h_fullscreen(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    J(ctx)->pg->fullscreen = argc && JS_ToBool(ctx, argv[0]);
    dirty(ctx);
    return JS_UNDEFINED;
}

/* W.setTagProto(sampleElement, proto): elements of the sample's type get proto from now on
   (and the sample itself, which was wrapped before). */
static JSValue h_setTagProto(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    if (argc < 2 || !JS_IsObject(argv[1])) return JS_UNDEFINED;
    lxb_dom_node_t *n = (lxb_dom_node_t *)JS_GetOpaque(argv[0], j->node_class);
    if (!n || n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_UNDEFINED;
    uintptr_t t = lxb_dom_node_tag_id(n);
    if (t >= JS_TAG_PROTOS) return JS_UNDEFINED;
    JS_FreeValue(ctx, j->tag_proto[t]);
    j->tag_proto[t] = JS_DupValue(ctx, argv[1]);
    JS_SetPrototype(ctx, argv[0], argv[1]);
    return JS_UNDEFINED;
}

/* ---- Web Workers ---------------------------------------------------------
 * A worker is a realm of its own (a JSContext in the page's runtime): its own globals and module
 * map, run on the page's thread between the page's tasks. The prelude builds its global object
 * (self, postMessage, borrowed fetch / timers / encoders) and copies messages across. */
static void mod_set_meta(JSContext *ctx, JSValueConst func, const char *url);
static JSContext *worker_of(jsctx_t *j, JSValueConst global) {
    for (int i = 0; i < j->nworkers; i++) {
        if (!j->workers[i]) continue;
        JSValue g = JS_GetGlobalObject(j->workers[i]);
        bool same = JS_VALUE_GET_PTR(g) == JS_VALUE_GET_PTR(global);
        JS_FreeValue(j->workers[i], g);
        if (same) return j->workers[i];
    }
    return NULL;
}

/* W.setBlobReader(fn): how module loading reads a blob: URL. */
static JSValue h_setBlobReader(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    JS_FreeValue(ctx, j->blob_reader);
    j->blob_reader = argc ? JS_DupValue(ctx, argv[0]) : JS_UNDEFINED;
    return JS_UNDEFINED;
}

/* W.workerCreate() -> the new realm's global object (or null when there are too many). */
static JSValue h_workerCreate(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    jsctx_t *j = J(ctx);
    int slot = -1;
    for (int i = 0; i < j->nworkers; i++) if (!j->workers[i]) { slot = i; break; }
    if (slot < 0) { if (j->nworkers >= JS_MAX_WORKERS) return JS_NULL; slot = j->nworkers++; }
    JSContext *w = JS_NewContext(j->rt);
    if (!w) return JS_NULL;
    JS_SetContextOpaque(w, j);
    j->workers[slot] = w;
    return JS_GetGlobalObject(w);
}

/* W.workerEval(global, src, name, isModule): run code in that worker's realm; false if it threw. */
static JSValue h_workerEval(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    JSContext *w = argc > 0 ? worker_of(j, argv[0]) : NULL;
    if (!w || argc < 3) return JS_FALSE;
    size_t len = 0; const char *src = JS_ToCStringLen(ctx, &len, argv[1]);
    const char *name = JS_ToCString(ctx, argv[2]);
    bool module = argc > 3 && JS_ToBool(ctx, argv[3]);
    bool ok = false;
    if (src && name) {
        uint64_t old = j->deadline;
        j->deadline = now_ms() + JS_SCRIPT_BUDGET;
        if (!module) {
            JSValue r = JS_Eval(w, src, len, name, JS_EVAL_TYPE_GLOBAL);
            ok = !JS_IsException(r);
            if (!ok) report_exception(w, name);
            JS_FreeValue(w, r);
        } else {
            JSValue f = JS_Eval(w, src, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            ok = !JS_IsException(f);
            if (!ok) report_exception(w, name);
            else {
                mod_set_meta(w, f, name);
                JSValue r = JS_EvalFunction(w, f);
                if (JS_IsException(r)) { ok = false; report_exception(w, name); }
                JS_FreeValue(w, r);
            }
        }
        j->deadline = old;
    }
    if (src) JS_FreeCString(ctx, src);
    if (name) JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, ok);
}

/* W.workerFree(global): the worker was terminated; its realm is freed with the page (objects may still point into it). */
static JSValue h_workerFree(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_UNDEFINED;
}

/* W.scrollInfo(el) -> [scrollLeft, scrollTop, scrollWidth, scrollHeight, clientWidth, clientHeight] */
static JSValue h_scrollInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? (lxb_dom_node_t *)JS_GetOpaque(argv[0], j->node_class) : NULL;
    float v[6] = { 0, 0, 0, 0, 0, 0 };
    if (n && n->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        if (j->pg->need_layout || j->pg->js_dirty) { j->pg->js_dirty = 0; web_page_restyle_and_relayout(j->pg); }
        box_t *b = page_box_of(j->pg, lxb_dom_interface_element(n));
        if (b) {
            float cw = b->w - b->b[1] - b->b[3], ch = b->h - b->b[0] - b->b[2];
            v[4] = cw; v[5] = ch;
            if (b->st->overflow != OV_VISIBLE) { v[0] = b->sx; v[1] = b->sy; v[2] = b->sw; v[3] = b->sh; }
            else { v[2] = cw; v[3] = ch; }
        }
    }
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < 6; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewFloat64(ctx, (double)(int)(v[i] + 0.5f)));
    return a;
}

/* W.setScroll(el, x, y): scroll a scroll container; true if it moved. */
static JSValue h_setScroll(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    jsctx_t *j = J(ctx);
    lxb_dom_node_t *n = argc ? (lxb_dom_node_t *)JS_GetOpaque(argv[0], j->node_class) : NULL;
    double x = 0, y = 0;
    if (argc > 1) JS_ToFloat64(ctx, &x, argv[1]);
    if (argc > 2) JS_ToFloat64(ctx, &y, argv[2]);
    if (!n || n->type != LXB_DOM_NODE_TYPE_ELEMENT) return JS_FALSE;
    if (j->pg->need_layout || j->pg->js_dirty) { j->pg->js_dirty = 0; web_page_restyle_and_relayout(j->pg); }
    return JS_NewBool(ctx, page_scroll_set(j->pg, lxb_dom_interface_element(n), (float)x, (float)y));
}

/* W.docHeight(): the laid-out height of the document. */
static JSValue h_docHeight(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, (int)(J(ctx)->pg->doc_h + 0.5f));
}

/* W.pageScrollY(): where the browser has scrolled the page. */
static JSValue h_pageScrollY(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, J(ctx)->pg->scroll_y);
}

static const JSCFunctionListEntry host_funcs[] = {
    JS_CFUNC_DEF("scrollInfo", 1, h_scrollInfo),
    JS_CFUNC_DEF("setScroll", 3, h_setScroll),
    JS_CFUNC_DEF("pageScrollY", 0, h_pageScrollY),
    JS_CFUNC_DEF("docHeight", 0, h_docHeight),
    JS_CFUNC_DEF("workerCreate", 0, h_workerCreate),
    JS_CFUNC_DEF("setBlobReader", 1, h_setBlobReader),
    JS_CFUNC_DEF("workerEval", 4, h_workerEval),
    JS_CFUNC_DEF("workerFree", 1, h_workerFree),
    JS_CFUNC_DEF("setTagProto", 2, h_setTagProto),
    JS_CFUNC_DEF("submitForm", 2, h_submitForm),
    JS_CFUNC_DEF("fullscreen", 1, h_fullscreen),
    JS_CFUNC_DEF("htmlAll", 0, h_htmlAll),
    JS_CFUNC_DEF("setSheet", 3, h_setSheet),
    JS_CFUNC_DEF("stylesReady", 0, h_stylesReady),
    JS_CFUNC_DEF("hitTest", 2, h_hitTest),
    JS_CFUNC_DEF("focusEl", 1, h_focusEl),
    JS_CFUNC_DEF("storeGet", 2, h_storeGet),
    JS_CFUNC_DEF("storePut", 3, h_storePut),
    JS_CFUNC_DEF("imgInfo", 1, h_imgInfo),
    JS_CFUNC_DEF("mseCreate", 0, h_mseCreate),
    JS_CFUNC_DEF("mseFree", 1, h_mseFree),
    JS_CFUNC_DEF("mseAdd", 2, h_mseAdd),
    JS_CFUNC_DEF("mseAppend", 4, h_mseAppend),
    JS_CFUNC_DEF("mseRemove", 4, h_mseRemove),
    JS_CFUNC_DEF("mseAbort", 2, h_mseAbort),
    JS_CFUNC_DEF("mseBuffered", 2, h_mseBuffered),
    JS_CFUNC_DEF("mseInfo", 2, h_mseInfo),
    JS_CFUNC_DEF("mseDuration", 2, h_mseDuration),
    JS_CFUNC_DEF("mseEnded", 2, h_mseEnded),
    JS_CFUNC_DEF("msePlay", 4, h_msePlay),
    JS_CFUNC_DEF("utf8Decode", 1, h_utf8Decode),
    JS_CFUNC_DEF("utf8Encode", 1, h_utf8Encode),
    JS_CFUNC_DEF("mediaCtl", 2, h_mediaCtl),
    JS_CFUNC_DEF("mediaInfo", 1, h_mediaInfo),
    JS_CFUNC_DEF("netStart", 4, h_netStart),
    JS_CFUNC_DEF("netCancel", 1, h_netCancel),
    JS_CFUNC_DEF("random", 1, h_random),
    JS_CFUNC_DEF("mediaPlay", 1, h_mediaPlay),
    JS_CFUNC_DEF("mediaStop", 0, h_mediaStop),
    JS_CFUNC_DEF("mediaState", 1, h_mediaState),
    JS_CFUNC_DEF("currentScript", 0, h_currentScript),
    JS_CFUNC_DEF("runScript", 4, h_runScript),
    JS_CFUNC_DEF("fetchText", 4, h_fetchText),
    JS_CFUNC_DEF("cookieGet", 0, h_cookieGet),
    JS_CFUNC_DEF("cookieSet", 1, h_cookieSet),
    JS_CFUNC_DEF("log", 1, h_log),
    JS_CFUNC_DEF("setTimer", 3, h_setTimer),
    JS_CFUNC_DEF("clearTimer", 1, h_clearTimer),
    JS_CFUNC_DEF("navigate", 1, h_navigate),
    JS_CFUNC_DEF("now", 0, h_now),
    JS_CFUNC_DEF("mediaMatches", 1, h_media),
    JS_CFUNC_DEF("scrollTo", 2, h_scrollTo),
};

static const JSCFunctionListEntry text_funcs[] = {
    JS_CGETSET_DEF("data", g_data, s_data),
    JS_CGETSET_DEF("length", g_text_length, NULL),
};

static const JSCFunctionListEntry node_funcs[] = {
    JS_CGETSET_DEF("nodeType", g_nodeType, NULL),
    JS_CGETSET_DEF("nodeName", g_nodeName, NULL),
    JS_CGETSET_DEF("tagName", g_nodeName, NULL),
    JS_CGETSET_DEF("namespaceURI", g_namespaceURI, NULL),
    JS_CGETSET_DEF("localName", g_localName, NULL),
    JS_CGETSET_DEF("parentNode", g_parentNode, NULL),
    JS_CGETSET_DEF("parentElement", g_parentElement, NULL),
    JS_CGETSET_DEF("firstChild", g_firstChild, NULL),
    JS_CGETSET_DEF("lastChild", g_lastChild, NULL),
    JS_CGETSET_DEF("nextSibling", g_nextSibling, NULL),
    JS_CGETSET_DEF("previousSibling", g_prevSibling, NULL),
    JS_CGETSET_DEF("firstElementChild", g_firstElementChild, NULL),
    JS_CGETSET_DEF("lastElementChild", g_lastElementChild, NULL),
    JS_CGETSET_DEF("nextElementSibling", g_nextElementSibling, NULL),
    JS_CGETSET_DEF("previousElementSibling", g_prevElementSibling, NULL),
    JS_CGETSET_DEF("ownerDocument", g_ownerDocument, NULL),
    JS_CGETSET_DEF("isConnected", g_isConnected, NULL),
    JS_CGETSET_DEF("textContent", g_textContent, s_textContent),
    JS_CGETSET_DEF("innerText", g_textContent, s_textContent),
    JS_CGETSET_DEF("innerHTML", g_innerHTML, s_innerHTML),
    JS_CGETSET_DEF("outerHTML", g_outerHTML, NULL),
    JS_CGETSET_DEF("nodeValue", g_data, s_data),
    JS_CGETSET_DEF("documentElement", g_documentElement, NULL),
    JS_CGETSET_DEF("body", g_body, NULL),
    JS_CGETSET_DEF("head", g_head, NULL),
    JS_CGETSET_DEF("title", g_title, s_title),
    JS_CFUNC_DEF("_childNodes", 0, m_childNodes),
    JS_CFUNC_DEF("_children", 0, m_children),
    JS_CFUNC_DEF("getAttribute", 1, m_getAttribute),
    JS_CFUNC_DEF("setAttribute", 2, m_setAttribute),
    JS_CFUNC_DEF("removeAttribute", 1, m_removeAttribute),
    JS_CFUNC_DEF("hasAttribute", 1, m_hasAttribute),
    JS_CFUNC_DEF("getAttributeNames", 0, m_getAttributeNames),
    JS_CFUNC_DEF("appendChild", 1, m_appendChild),
    JS_CFUNC_DEF("insertBefore", 2, m_insertBefore),
    JS_CFUNC_DEF("removeChild", 1, m_removeChild),
    JS_CFUNC_DEF("replaceChild", 2, m_replaceChild),
    JS_CFUNC_DEF("remove", 0, m_remove),
    JS_CFUNC_DEF("cloneNode", 1, m_cloneNode),
    JS_CFUNC_DEF("contains", 1, m_contains),
    JS_CFUNC_DEF("hasChildNodes", 0, m_hasChildNodes),
    JS_CFUNC_DEF("insertAdjacentHTML", 2, m_insertAdjacentHTML),
    JS_CFUNC_DEF("querySelector", 1, m_querySelector),
    JS_CFUNC_DEF("querySelectorAll", 1, m_querySelectorAll),
    JS_CFUNC_DEF("matches", 1, m_matches),
    JS_CFUNC_DEF("closest", 1, m_closest),
    JS_CFUNC_DEF("createElement", 1, m_createElement),
    JS_CFUNC_DEF("createElementNS", 2, m_createElementNS),
    JS_CFUNC_DEF("createTextNode", 1, m_createTextNode),
    JS_CFUNC_DEF("createComment", 1, m_createComment),
    JS_CFUNC_DEF("_tcontent", 0, m_templateContent),
    JS_CFUNC_DEF("createDocumentFragment", 0, m_createDocumentFragment),
    JS_CFUNC_DEF("getElementById", 1, m_getElementById),
    JS_CFUNC_DEF("write", 1, m_write),
    JS_CFUNC_DEF("writeln", 1, m_write),
    JS_CFUNC_DEF("getBoundingClientRect", 0, m_rect),
    JS_CFUNC_DEF("_computed", 0, m_computed),
};

/* ------------------------------------------------------------------ */
/*  Lifecycle                                                          */
/* ------------------------------------------------------------------ */

static void report_exception(JSContext *ctx, const char *where) {
    JSValue e = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, e);
    JSValue stack = JS_IsObject(e) ? JS_GetPropertyStr(ctx, e, "stack") : JS_UNDEFINED;
    const char *st = JS_IsString(stack) ? JS_ToCString(ctx, stack) : NULL;
    web_log("js error (%s): %s %s", where, s ? s : "?", st ? st : "");
    if (st) JS_FreeCString(ctx, st);
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, e);
}

static void run_jobs(jsctx_t *j) {
    JSContext *c;
    for (int i = 0; i < 1000; i++) {
        if (interrupt_cb(j->rt, j)) break;
        int r = JS_ExecutePendingJob(j->rt, &c);
        if (r <= 0) { if (r < 0) report_exception(c, "job"); break; }
    }
}

static bool eval(jsctx_t *j, const char *src, size_t len, const char *name) {
    JSValue r = JS_Eval(j->ctx, src, len, name, JS_EVAL_TYPE_GLOBAL);
    bool ok = !JS_IsException(r);
    if (!ok) report_exception(j->ctx, name);
    JS_FreeValue(j->ctx, r);
    run_jobs(j);
    return ok;
}

/* ---- ES modules ------------------------------------------------------- */

static void mod_set_meta(JSContext *ctx, JSValueConst func, const char *url) {
    JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(func);
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (JS_IsException(meta)) return;
    JS_DefinePropertyValueStr(ctx, meta, "url", JS_NewString(ctx, url), JS_PROP_C_W_E);
    JS_FreeValue(ctx, meta);
}

/* "./x.js" against the importing module's address; a bare name through the
 * page's import map when it has one. */
static char *mod_normalize(JSContext *ctx, const char *base, const char *name, void *opaque) {
    jsctx_t *j = (jsctx_t *)opaque;
    char out[1024];
    bool rel = name[0] == '/' || name[0] == '.' || strstr(name, "://") || !strncmp(name, "data:", 5);
    if (!rel && JS_IsObject(j->importmap)) {
        JSValue v = JS_GetPropertyStr(ctx, j->importmap, name);
        const char *s = JS_IsString(v) ? JS_ToCString(ctx, v) : NULL;
        JS_FreeValue(ctx, v);
        if (s) { url_resolve(j->pg->url, s, out, sizeof out); JS_FreeCString(ctx, s); return js_strdup(ctx, out); }
    }
    url_resolve((base && strstr(base, "://")) ? base : j->pg->url, name, out, sizeof out);
    return js_strdup(ctx, out);
}

/* ---- Module prefetch: the static imports of each module are fetched in the background, several at once,
 * while the runtime is still loading the module before them (it asks for them one by one). ---- */
static jpf_t *pf_find(jsctx_t *j, const char *url) {
    for (int i = 0; i < j->npf; i++) if (j->pf[i].url && !strcmp(j->pf[i].url, url)) return &j->pf[i];
    return NULL;
}
/* Remember url as loaded (h -1), so it is not fetched again. */
static void pf_mark_loaded(jsctx_t *j, const char *url) {
    jpf_t *p = pf_find(j, url);
    if (p) { p->h = -1; return; }
    if (j->npf >= JS_PREFETCH) return;
    char *u = strdup(url);
    if (u) { j->pf[j->npf].url = u; j->pf[j->npf].h = -1; j->npf++; }
}
static void pf_start(jsctx_t *j, const char *url) {
    if (!g_web.fetch_start || !g_web.net_poll || j->npf >= JS_PREFETCH || j->modules_loaded >= JS_MAX_MODULES) return;
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) return;
    if (pf_find(j, url) || web_url_blocked(j->pg, url)) return;
    int busy = 0;                         /* leave the request table to the page's own fetch() */
    for (int i = 0; i < j->npf; i++) if (j->pf[i].h > 0 && ++busy >= 16) return;
    char *u = strdup(url);
    if (!u) return;
    int h = g_web.fetch_start(g_web.ctx, url);
    if (h <= 0) { free(u); return; }
    j->pf[j->npf].url = u; j->pf[j->npf].h = h; j->npf++;
}
/* The prefetched body of url (waiting for it if it is still coming), or NULL to fetch it the usual way. */
static unsigned char *pf_take(jsctx_t *j, const char *url, size_t *len) {
    jpf_t *p = pf_find(j, url);
    if (!p || p->h <= 0) return NULL;
    web_resp_t r; memset(&r, 0, sizeof r);
    uint64_t t0 = now_ms();
    int st;
    while ((st = g_web.net_poll(g_web.ctx, p->h, &r)) == 0) {
        if (now_ms() - t0 > 30000) { if (g_web.net_cancel) g_web.net_cancel(g_web.ctx, p->h); st = -1; break; }
        if (!p->warned && now_ms() - t0 > 3000) { p->warned = 1; int busy = 0; for (int i = 0; i < j->npf; i++) busy += j->pf[i].h > 0; web_log("js: still waiting for %s (%d fetched ahead)", url, busy); }
        if (g_web.wait) g_web.wait(g_web.ctx);
    }
    uint64_t dt = now_ms() - t0;
    j->fetch_ms += dt;
    p->h = -1;
    if (st != 1) return NULL;
    free(r.headers);
    if (r.status >= 200 && r.status < 300 && r.body) { *len = r.len; return r.body; }
    free(r.body);
    return NULL;
}
static void pf_free(jsctx_t *j) {
    for (int i = 0; i < j->npf; i++) {
        if (j->pf[i].h > 0 && g_web.net_cancel) g_web.net_cancel(g_web.ctx, j->pf[i].h);
        free(j->pf[i].url);
    }
    j->npf = 0;
}
static char *mod_normalize(JSContext *ctx, const char *base, const char *name, void *opaque);
static bool pf_ident(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.'; }
/* Start fetching what a module's source imports statically: from "x" / import "x" (not import("x")). Only
 * relative or absolute addresses, and bare names the import map knows; anything else may be text. */
static void pf_scan(jsctx_t *j, const char *base, const char *src, size_t len) {
    if (!g_web.fetch_start || !src) return;
    for (size_t i = 0; i + 6 < len; i++) {
        const char *p = src + i;
        size_t kw;
        if (p[0] == 'f' && p[1] == 'r' && p[2] == 'o' && p[3] == 'm') kw = 4;
        else if (p[0] == 'i' && !memcmp(p, "import", 6)) kw = 6;
        else continue;
        if (i > 0 && pf_ident(src[i - 1])) continue;
        size_t k = i + kw;
        while (k < len && (src[k] == ' ' || src[k] == '\t' || src[k] == '\n' || src[k] == '\r')) k++;
        if (k >= len) break;
        char q = src[k];
        if (q != '"' && q != '\'') continue;
        size_t s = k + 1, e = s;
        while (e < len && src[e] != q && src[e] != '\n' && e - s < 1000) e++;
        if (e >= len || src[e] != q || e == s) continue;
        char spec[1024];
        size_t n = e - s;
        memcpy(spec, src + s, n); spec[n] = 0;
        i = e;
        bool ok = spec[0] == '/' || !strncmp(spec, "./", 2) || !strncmp(spec, "../", 3) || !strncmp(spec, "https://", 8) || !strncmp(spec, "http://", 7);
        if (!ok && JS_IsObject(j->importmap)) {
            JSValue v = JS_GetPropertyStr(j->ctx, j->importmap, spec);
            ok = JS_IsString(v);
            JS_FreeValue(j->ctx, v);
        }
        if (!ok) continue;
        char *u = mod_normalize(j->ctx, base, spec, j);
        if (u) { pf_start(j, u); js_free(j->ctx, u); }
    }
}

static JSModuleDef *mod_loader_inner(JSContext *ctx, const char *name, jsctx_t *j);
/* Loading a module (download + compile) is not the page's script running: it does not use up the budget. */
static JSModuleDef *mod_loader(JSContext *ctx, const char *name, void *opaque) {
    jsctx_t *j = (jsctx_t *)opaque;
    uint64_t t0 = now_ms(), d0 = j->deadline;
    JSModuleDef *m = mod_loader_inner(ctx, name, j);
    if (d0 && j->deadline) j->deadline = d0 + (now_ms() - t0);
    return m;
}
static JSModuleDef *mod_loader_inner(JSContext *ctx, const char *name, jsctx_t *j) {
    size_t len = 0;
    unsigned char *body = NULL;
    if (web_url_blocked(j->pg, name)) { body = (unsigned char *)strdup(""); len = 0; }   /* a tracker: an empty module, so the importer still runs */
    else if (!strncmp(name, "data:", 5)) body = data_url_decode(name, &len);
    else if (!strncmp(name, "blob:", 5)) {      /* a module made from a Blob (URL.createObjectURL) */
        if (JS_IsFunction(j->ctx, j->blob_reader)) {
            JSValue u = JS_NewString(j->ctx, name);
            JSValue r = JS_Call(j->ctx, j->blob_reader, JS_UNDEFINED, 1, &u);
            JS_FreeValue(j->ctx, u);
            if (JS_IsString(r)) { size_t l = 0; const char *s = JS_ToCStringLen(j->ctx, &l, r); if (s) { body = (unsigned char *)malloc(l + 1); if (body) { memcpy(body, s, l); body[l] = 0; len = l; } JS_FreeCString(j->ctx, s); } }
            JS_FreeValue(j->ctx, r);
        }
    }
    else if (j->modules_loaded < JS_MAX_MODULES) {
        body = pf_take(j, name, &len);
        if (!body) body = js_fetch(j, name, &len);
    }
    if (!body) { JS_ThrowReferenceError(ctx, "could not load module '%s'", name); return NULL; }
    j->modules_loaded++;
    pf_mark_loaded(j, name);
    if (!strncmp(name, "http", 4)) pf_scan(j, name, (const char *)body, len);
    css_note_script_names(j->pg, (const char *)body, len);
    JSValue f = JS_Eval(ctx, (const char *)body, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(body);
    if (JS_IsException(f)) return NULL;
    mod_set_meta(ctx, f, name);
    JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(f);
    JS_FreeValue(ctx, f);                /* the runtime keeps its own reference */
    return m;
}

/* Run source as a classic script or as a module. jobs: also run the promise
 * jobs it leaves (not when called from inside a running script). */
static bool eval_any(jsctx_t *j, const char *src, size_t len, const char *name, bool module, bool jobs) {
    JSContext *ctx = j->ctx;
    bool ok;
    if (!module) {
        JSValue r = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_GLOBAL);
        ok = !JS_IsException(r);
        if (!ok) report_exception(ctx, name);
        JS_FreeValue(ctx, r);
    } else {
        pf_scan(j, (name && strstr(name, "://")) ? name : j->pg->url, src, len);   /* its imports start coming now */
        JSValue f = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        ok = !JS_IsException(f);
        if (!ok) report_exception(ctx, name);
        else {
            mod_set_meta(ctx, f, name);
            JSValue r = JS_EvalFunction(ctx, f);
            if (JS_IsException(r)) { ok = false; report_exception(ctx, name); }
            else if (jobs) {
                run_jobs(j);
                if (JS_PromiseState(ctx, r) == JS_PROMISE_REJECTED) {
                    JS_Throw(ctx, JS_PromiseResult(ctx, r));
                    report_exception(ctx, name);
                    ok = false;
                }
            }
            JS_FreeValue(ctx, r);
        }
    }
    if (jobs) run_jobs(j);
    return ok;
}

jsctx_t *js_create(page_t *pg) {
    if (!g_web.now_ms) return NULL; /* Require a clock to bound untrusted code. */
    jsctx_t *j = (jsctx_t *)calloc(1, sizeof *j);
    if (!j) return NULL;
    j->pg = pg;
    j->scroll_req = -1;
    j->rt = JS_NewRuntime();
    if (!j->rt) { free(j); return NULL; }
    JS_SetMemoryLimit(j->rt, JS_MEM_LIMIT);
    JS_SetMaxStackSize(j->rt, JS_STACK_LIMIT);
    JS_SetInterruptHandler(j->rt, interrupt_cb, j);
    JS_SetModuleLoaderFunc(j->rt, mod_normalize, mod_loader, j);
    j->importmap = JS_UNDEFINED;
    j->blob_reader = JS_UNDEFINED;
    for (int t = 0; t < JS_TAG_PROTOS; t++) j->tag_proto[t] = JS_UNDEFINED;
    j->ctx = JS_NewContext(j->rt);
    if (!j->ctx) { JS_FreeRuntime(j->rt); free(j); return NULL; }
    JS_SetContextOpaque(j->ctx, j);
    JS_NewClassID(j->rt, &j->node_class);
    JSClassDef def = { .class_name = "Node" };
    if (JS_NewClass(j->rt, j->node_class, &def) < 0) { js_destroy(j); return NULL; }
    j->node_proto = JS_NewObject(j->ctx);
    JS_SetPropertyFunctionList(j->ctx, j->node_proto, node_funcs, (int)(sizeof node_funcs / sizeof node_funcs[0]));
    j->text_proto = JS_NewObjectProto(j->ctx, j->node_proto);
    JS_SetPropertyFunctionList(j->ctx, j->text_proto, text_funcs, (int)(sizeof text_funcs / sizeof text_funcs[0]));
    JS_SetClassProto(j->ctx, j->node_class, JS_DupValue(j->ctx, j->node_proto));
    j->sel_parser = lxb_css_parser_create();
    if (!j->sel_parser || lxb_css_parser_init(j->sel_parser, NULL) != LXB_STATUS_OK) { js_destroy(j); return NULL; }
    j->selectors = lxb_selectors_create();
    if (!j->selectors || lxb_selectors_init(j->selectors) != LXB_STATUS_OK) { js_destroy(j); return NULL; }

    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_NewObject(j->ctx);
    JS_SetPropertyFunctionList(j->ctx, host, host_funcs, (int)(sizeof host_funcs / sizeof host_funcs[0]));
    JS_SetPropertyStr(j->ctx, host, "url", JS_NewString(j->ctx, pg->url));
    { extern bool web_mse_log; JS_SetPropertyStr(j->ctx, host, "debugClicks", JS_NewBool(j->ctx, web_mse_log)); }
    JS_SetPropertyStr(j->ctx, host, "width", JS_NewInt32(j->ctx, pg->vw));
    JS_SetPropertyStr(j->ctx, host, "height", JS_NewInt32(j->ctx, pg->vh));
    JS_SetPropertyStr(j->ctx, host, "NodeProto", JS_DupValue(j->ctx, j->node_proto));
    JS_SetPropertyStr(j->ctx, host, "TextProto", JS_DupValue(j->ctx, j->text_proto));
    JS_SetPropertyStr(j->ctx, host, "document", wrap(j->ctx, lxb_dom_interface_node(pg->doc)));
    JS_SetPropertyStr(j->ctx, global, "__weave", host);
    JS_FreeValue(j->ctx, global);
    j->deadline = now_ms() + 2000;
    if (!eval(j, JS_PRELUDE, sizeof JS_PRELUDE - 1, "<prelude>")) { js_destroy(j); return NULL; }
    j->deadline = 0;
    return j;
}

static void pf_free(jsctx_t *j);
void js_destroy(jsctx_t *j) {
    if (!j) return;
    pf_free(j);
    for (int k = 0; k < j->nnet; k++) if (g_web.net_cancel) g_web.net_cancel(g_web.ctx, j->nets[k]);
    if (j->pg && j->pg->media_mse >= 0 && g_web.media_ctl) g_web.media_ctl(g_web.ctx, WEB_MEDIA_STOP, 0);
    for (int k = 0; k < j->nmse; k++) web_mse_free(j->mse[k]);
    for (int i = 0; i < JS_MAX_TIMERS; i++) if (j->timers[i].used) JS_FreeValue(j->ctx, j->timers[i].fn);
    for (size_t i = 0; i < j->nwrap; i++) {
        lxb_dom_node_t *n = (lxb_dom_node_t *)JS_GetOpaque(j->wrappers[i], j->node_class);
        if (n) n->user = NULL;
        JS_FreeValue(j->ctx, j->wrappers[i]);
    }
    free(j->wrappers);
    JS_FreeValue(j->ctx, j->importmap);
    JS_FreeValue(j->ctx, j->blob_reader);
    JS_FreeValue(j->ctx, j->node_proto);
    JS_FreeValue(j->ctx, j->text_proto);
    for (int t = 0; t < JS_TAG_PROTOS; t++) JS_FreeValue(j->ctx, j->tag_proto[t]);
    for (int i = 0; i < j->nworkers; i++) if (j->workers[i]) JS_FreeContext(j->workers[i]);
    JS_FreeContext(j->ctx);
    JS_FreeRuntime(j->rt);
    if (j->selectors) lxb_selectors_destroy(j->selectors, true);
    if (j->sel_parser) lxb_css_parser_destroy(j->sel_parser, true);
    free(j);
}

/* 0: not something to run, 1: a classic script, 2: a module, 3: an import map. */
static int script_kind(lxb_dom_element_t *el) {
    size_t l = 0;
    const char *t = (const char *)lxb_dom_element_get_attribute(el, (const lxb_char_t *)"type", 4, &l);
    if (!t || !l) return 1;
    if (w_ieqn(t, l, "module")) return 2;
    if (w_ieqn(t, l, "importmap")) return 3;
    return (w_ieqn(t, l, "text/javascript") || w_ieqn(t, l, "application/javascript") ||
            w_ieqn(t, l, "text/ecmascript") || w_ieqn(t, l, "application/x-javascript")) ? 1 : 0;
}

static void collect_scripts(lxb_dom_node_t *n, lxb_dom_node_t **out, int *cnt, int depth) {
    if (depth > 400) return;
    for (lxb_dom_node_t *c = n->first_child; c && *cnt < JS_MAX_SCRIPTS; c = c->next) {
        if (c->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (lxb_dom_node_tag_id(c) == LXB_TAG_SCRIPT) { out[(*cnt)++] = c; continue; }
        if (lxb_dom_node_tag_id(c) == LXB_TAG_TEMPLATE) continue;
        collect_scripts(c, out, cnt, depth + 1);
    }
}

static int run_timers(jsctx_t *j, unsigned budget_ms);

/* After the load event: let the page finish what it started. Pages that build
 * themselves fetch their data and render from timers and promises; without
 * this the first picture would be the empty shell. Runs timers that are due
 * soon (never intervals, and animation frames only for a while) until the page
 * goes quiet or the budget is spent. */
static void settle(jsctx_t *j) {
    uint64_t start = now_ms(), f0 = j->fetch_ms;
    j->frames = 0;
    for (int round = 0; round < 600; round++) {
        uint64_t t = now_ms();
        if (t - start - (j->fetch_ms - f0) > JS_SETTLE_BUDGET || t - start > JS_SETTLE_WALL) break;
        uint64_t next = UINT64_MAX;
        for (int i = 0; i < JS_MAX_TIMERS; i++) {
            jtimer_t *tm = &j->timers[i];
            if (!tm->used || tm->interval || (tm->frame && j->frames >= JS_SETTLE_FRAMES)) continue;
            if (tm->due < next) next = tm->due;
        }
        bool jobs = JS_IsJobPending(j->rt);
        if (j->nnet && next > t + 10) next = t + 10;      /* requests in flight: look again soon */
        if (!jobs && (next == UINT64_MAX || next > t + JS_SETTLE_GAP)) break;
        while (!jobs && now_ms() < next) { /* the platform has no sleep; the wait is short */ }
        run_timers(j, JS_SCRIPT_BUDGET);
    }
}

/* Run the document's scripts (inline + external): classic ones in order, then
 * modules, then DOMContentLoaded / load, then what they leave running. Called
 * before styles are computed. */
void js_run_scripts(jsctx_t *j) {
    page_t *pg = j->pg;
    JSContext *ctx = j->ctx;
    lxb_dom_node_t *list[JS_MAX_SCRIPTS]; int cnt = 0, ran = 0;
    collect_scripts(lxb_dom_interface_node(pg->doc), list, &cnt, 0);
    uint64_t start = now_ms();
    bool spent = false;
    j->fetch_ms = 0;
    JS_UpdateStackTop(j->rt);
    for (int i = 0; i < cnt; i++) {      /* the import map, before any module resolves a name */
        if (script_kind(lxb_dom_interface_element(list[i])) != 3) continue;
        size_t tl = 0;
        lxb_char_t *txt = lxb_dom_node_text_content(list[i], &tl);
        if (!txt) continue;
        JSValue map = JS_ParseJSON(ctx, (const char *)txt, tl, "<importmap>");
        lxb_dom_document_destroy_text(list[i]->owner_document, txt);
        if (JS_IsException(map)) { report_exception(ctx, "importmap"); continue; }
        JSValue imports = JS_GetPropertyStr(ctx, map, "imports");
        JS_FreeValue(ctx, map);
        if (JS_IsObject(imports)) { JS_FreeValue(ctx, j->importmap); j->importmap = imports; }
        else JS_FreeValue(ctx, imports);
        break;
    }
#ifdef WEAVE_DEBUG_THROW
    {   /* host debugging: WEB_BOOT_EVAL runs before the page's own scripts */
        extern char *getenv(const char *);
        const char *boot = getenv("WEB_BOOT_EVAL");
        if (boot) eval(j, boot, strlen(boot), "<boot-eval>");
    }
#endif
    for (int pass = 1; pass <= 2 && !spent; pass++) {
        for (int i = 0; i < cnt; i++) {
            lxb_dom_element_t *el = lxb_dom_interface_element(list[i]);
            if (script_kind(el) != pass) continue;
            if (pass == 1 && lxb_dom_element_has_attribute(el, (const lxb_char_t *)"nomodule", 8)) continue;   /* the fallback for browsers without modules */
            uint64_t used = now_ms() - start - j->fetch_ms;
            if (used > JS_LOAD_BUDGET) { web_log("js: load budget exhausted, %d scripts not run", cnt - i); spent = true; break; }
            j->deadline = now_ms() + (JS_LOAD_BUDGET - used);
            j->current_script = pass == 1 ? list[i] : NULL;
            size_t sl = 0;
            const char *src = (const char *)lxb_dom_element_get_attribute(el, (const lxb_char_t *)"src", 3, &sl);
            if (src && sl) {
                char ref[1024], url[1024];
                snprintf(ref, sizeof ref, "%.*s", (int)(sl < 1023 ? sl : 1023), src);
                url_resolve(pg->url, ref, url, sizeof url);
                size_t len = 0;
                unsigned char *body = !web_url_blocked(pg, url) ? js_fetch(j, url, &len) : NULL;
                if (body) { css_note_script_names(pg, (const char *)body, len); eval_any(j, (const char *)body, len, url, pass == 2, true); free(body); ran++; }
                else if (!web_url_blocked(pg, url)) web_log("js: could not fetch script %s", url);
            } else {
                size_t tl = 0;
                lxb_char_t *txt = lxb_dom_node_text_content(list[i], &tl);
                if (txt) {
                    char name[1100];
                    if (pass == 2) snprintf(name, sizeof name, "%s#module-%d", pg->url, ++j->inline_mods);
                    else snprintf(name, sizeof name, "<inline>");
                    css_note_script_names(pg, (const char *)txt, tl);
                    eval_any(j, (const char *)txt, tl, name, pass == 2, true);
                    lxb_dom_document_destroy_text(list[i]->owner_document, txt);
                    ran++;
                }
            }
        }
    }
    j->current_script = NULL;
    j->deadline = now_ms() + 1000;
    const char load[] = "__weave.fireLoad && __weave.fireLoad()";
    eval(j, load, sizeof load - 1, "<load>");
    j->deadline = 0;
    uint64_t t1 = now_ms();
    if (!spent) settle(j);
    j->deadline = 0;
    web_log("js: %d of %d scripts in %ums (network %ums), then %ums settling; %d modules, %d added by scripts", ran, cnt,
            (unsigned)(t1 - start), (unsigned)j->fetch_ms, (unsigned)(now_ms() - t1), j->modules_loaded, j->dyn_scripts);
}

#define NO_POINT (-1000000)
static bool dispatch_ex(jsctx_t *j, lxb_dom_node_t *node, const char *type, int key, int x, int y);

/* Dispatch a DOM event to node; true if a handler called preventDefault(). */
bool js_dispatch(jsctx_t *j, lxb_dom_node_t *node, const char *type) { return dispatch_ex(j, node, type, -1, NO_POINT, NO_POINT); }

/* A mouse or pointer event at document point x, y (clientX/Y are viewport coordinates). */
static void flush_focus(jsctx_t *j);
/* The pointer moved over the page: W.hover(to, from, x, y) (over/out/enter/leave) or W.pointerMove(to, x, y). */
void js_hover(jsctx_t *j, lxb_dom_node_t *to, lxb_dom_node_t *from, int x, int y, bool moved_only) {
    if (!j) return;
    JS_UpdateStackTop(j->rt);
    flush_focus(j);
    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_GetPropertyStr(j->ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(j->ctx, host, moved_only ? "pointerMove" : "hover");
    if (JS_IsFunction(j->ctx, fn)) {
        int cy = y - (j->pg ? j->pg->scroll_y : 0);
        JSValue args[4] = { to ? wrap(j->ctx, to) : JS_NULL, from ? wrap(j->ctx, from) : JS_NULL, JS_NewInt32(j->ctx, x), JS_NewInt32(j->ctx, cy) };
        JSValue margs[3] = { args[0], args[2], args[3] };
        j->deadline = now_ms() + JS_EVENT_BUDGET;
        JSValue r = moved_only ? JS_Call(j->ctx, fn, host, 3, margs) : JS_Call(j->ctx, fn, host, 4, args);
        if (JS_IsException(r)) report_exception(j->ctx, "hover");
        JS_FreeValue(j->ctx, r);
        JS_FreeValue(j->ctx, args[0]); JS_FreeValue(j->ctx, args[1]);
        run_jobs(j);
        j->deadline = 0;
    }
    JS_FreeValue(j->ctx, fn); JS_FreeValue(j->ctx, host); JS_FreeValue(j->ctx, global);
}

/* The element scripts have focused (document.activeElement), or NULL. */
lxb_dom_element_t *js_active_element(jsctx_t *j) {
    if (!j) return NULL;
    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_GetPropertyStr(j->ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(j->ctx, host, "activeEl");
    lxb_dom_element_t *el = NULL;
    if (JS_IsFunction(j->ctx, fn)) {
        JSValue r = JS_Call(j->ctx, fn, host, 0, NULL);
        lxb_dom_node_t *n = JS_IsObject(r) ? (lxb_dom_node_t *)JS_GetOpaque(r, j->node_class) : NULL;
        if (n && n->type == LXB_DOM_NODE_TYPE_ELEMENT) el = lxb_dom_interface_element(n);
        JS_FreeValue(j->ctx, r);
    }
    JS_FreeValue(j->ctx, fn); JS_FreeValue(j->ctx, host); JS_FreeValue(j->ctx, global);
    return el;
}

/* A wheel turn over node (dy: pixels down); true if a script cancelled it. */
bool js_dispatch_wheel(jsctx_t *j, lxb_dom_node_t *node, int dy, int x, int y) {
    return dispatch_ex(j, node, "wheel", dy, x, y - (j && j->pg ? j->pg->scroll_y : 0));
}

/* The browser scrolled the page: scripts see window.scrollY and get "scroll" (before their next timer). */
static void flush_page_scroll(jsctx_t *j) {
    if (!j || !j->pg || j->pg->scroll_y == j->seen_scroll_y) return;
    j->seen_scroll_y = j->pg->scroll_y;
    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_GetPropertyStr(j->ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(j->ctx, host, "pageScrolled");
    if (JS_IsFunction(j->ctx, fn)) {
        JSValue arg = JS_NewInt32(j->ctx, j->pg->scroll_y);
        uint64_t saved = j->deadline;
        j->deadline = now_ms() + JS_EVENT_BUDGET;
        JSValue r = JS_Call(j->ctx, fn, host, 1, &arg);
        if (JS_IsException(r)) report_exception(j->ctx, "scroll");
        JS_FreeValue(j->ctx, r);
        run_jobs(j);
        j->deadline = saved;
    }
    JS_FreeValue(j->ctx, fn); JS_FreeValue(j->ctx, host); JS_FreeValue(j->ctx, global);
}

bool js_dispatch_mouse(jsctx_t *j, lxb_dom_node_t *node, const char *type, int x, int y) {
    return dispatch_ex(j, node, type, -1, x, y - (j && j->pg ? j->pg->scroll_y : 0));
}

/* A keyboard event (keydown, keyup): key is the character typed, or 8, 9, 13, 27. */
bool js_dispatch_key(jsctx_t *j, lxb_dom_node_t *node, const char *type, uint32_t key) {
    int k = key == WEB_KEY_BACKSPACE ? 8 : key == WEB_KEY_TAB ? 9 : key == WEB_KEY_ENTER ? 13 : key == WEB_KEY_ESCAPE ? 27 : (int)key;
    return dispatch_ex(j, node, type, k, NO_POINT, NO_POINT);
}

/* The engine moved the text focus (a click, Tab, Esc): scripts hear of it
 * (activeElement, focus/blur/focusin/focusout) before the next event or timer,
 * so a page that handles keys on the document knows which field they are for. */
void js_focus_changed(jsctx_t *j, lxb_dom_node_t *node) {
    if (!j) return;
    j->focus_pending = node; j->focus_dirty = true;
}
static void flush_focus(jsctx_t *j) {
    if (!j || !j->focus_dirty) return;
    j->focus_dirty = false;
    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_GetPropertyStr(j->ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(j->ctx, host, "focusChanged");
    if (JS_IsFunction(j->ctx, fn)) {
        JSValue arg = j->focus_pending ? wrap(j->ctx, j->focus_pending) : JS_NULL;
        uint64_t saved = j->deadline;
        if (!j->deadline) j->deadline = now_ms() + JS_EVENT_BUDGET;
        JSValue r = JS_Call(j->ctx, fn, host, 1, &arg);
        if (JS_IsException(r)) report_exception(j->ctx, "focus");
        JS_FreeValue(j->ctx, r); JS_FreeValue(j->ctx, arg);
        j->deadline = saved;
    }
    JS_FreeValue(j->ctx, fn); JS_FreeValue(j->ctx, host); JS_FreeValue(j->ctx, global);
}

static bool dispatch_ex(jsctx_t *j, lxb_dom_node_t *node, const char *type, int key, int x, int y) {
    JS_UpdateStackTop(j->rt);
    flush_focus(j);
    JSValue global = JS_GetGlobalObject(j->ctx);
    JSValue host = JS_GetPropertyStr(j->ctx, global, "__weave");
    JSValue fn = JS_GetPropertyStr(j->ctx, host, "dispatch");
    bool prevented = false;
    if (JS_IsFunction(j->ctx, fn)) {
        JSValue args[5] = { wrap(j->ctx, node), JS_NewString(j->ctx, type), JS_NewInt32(j->ctx, key),
                            JS_NewInt32(j->ctx, x), JS_NewInt32(j->ctx, y) };
        j->deadline = now_ms() + JS_EVENT_BUDGET;
        JSValue r = JS_Call(j->ctx, fn, host, x == NO_POINT ? 3 : 5, args);
        if (JS_IsException(r)) report_exception(j->ctx, type);
        else prevented = JS_ToBool(j->ctx, r);
        JS_FreeValue(j->ctx, r);
        JS_FreeValue(j->ctx, args[0]); JS_FreeValue(j->ctx, args[1]);
        run_jobs(j);
        j->deadline = 0;
    }
    JS_FreeValue(j->ctx, fn); JS_FreeValue(j->ctx, host); JS_FreeValue(j->ctx, global);
    return prevented;
}

/* Run due timers, each batch within budget_ms. Returns the number run. */
static int run_timers(jsctx_t *j, unsigned budget_ms) {
    uint64_t t = now_ms();
    int ran = 0;
    JS_UpdateStackTop(j->rt);
    flush_page_scroll(j);
    j->deadline = t + budget_ms;
    ran += poll_nets(j);
    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        jtimer_t *tm = &j->timers[i];
        if (!tm->used || tm->due > t) continue;
        JSValue fn = JS_DupValue(j->ctx, tm->fn);
        if (tm->frame) j->frames++;
        if (tm->interval) tm->due = t + (uint64_t)tm->interval;
        else { JS_FreeValue(j->ctx, tm->fn); tm->used = false; }
        JSValue r = JS_Call(j->ctx, fn, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(r)) report_exception(j->ctx, "timer");
        JS_FreeValue(j->ctx, r);
        JS_FreeValue(j->ctx, fn);
        ran++;
        if (now_ms() > j->deadline) break;
    }
    if (JS_IsJobPending(j->rt)) { run_jobs(j); ran++; }
    j->deadline = 0;
    return ran;
}

int js_run_timers(jsctx_t *j) { JS_UpdateStackTop(j->rt); flush_focus(j); return run_timers(j, JS_EVENT_BUDGET); }

bool js_has_timers(jsctx_t *j) {
    if (j->nnet) return true;
    for (int i = 0; i < JS_MAX_TIMERS; i++) if (j->timers[i].used) return true;
    return false;
}

/* Navigation requested by script (location.href = ...). */
bool js_take_navigation(jsctx_t *j, char *url, size_t cap) {
    if (!j->nav[0]) return false;
    snprintf(url, cap, "%s", j->nav);
    j->nav[0] = 0;
    return true;
}

/* Debugging: evaluate src on the page and write the result as text. */
void web_page_eval(web_page_t *pg, const char *src, char *out, size_t cap) {
    page_t *p = (page_t *)pg;
    if (cap) out[0] = 0;
    if (!p || !p->js) { snprintf(out, cap, "(no scripts)"); return; }
    jsctx_t *j = p->js;
    JS_UpdateStackTop(j->rt);
    j->deadline = now_ms() + 5000;
    JSValue r = JS_Eval(j->ctx, src, strlen(src), "<eval>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) { JSValue e = JS_GetException(j->ctx); const char *s = JS_ToCString(j->ctx, e); snprintf(out, cap, "exception: %s", s ? s : "?"); if (s) JS_FreeCString(j->ctx, s); JS_FreeValue(j->ctx, e); }
    else { const char *s = JS_ToCString(j->ctx, r); snprintf(out, cap, "%s", s ? s : "?"); if (s) JS_FreeCString(j->ctx, s); }
    JS_FreeValue(j->ctx, r);
    j->deadline = 0;
}

bool web_page_fullscreen(web_page_t *pg) { return pg && ((page_t *)pg)->fullscreen; }
void web_page_exit_fullscreen(web_page_t *pg) {
    page_t *p = (page_t *)pg;
    if (!p || !p->fullscreen) return;
    p->fullscreen = false;
    if (!p->js) return;
    char out[16];
    web_page_eval(pg, "__weave.leaveFullscreen && __weave.leaveFullscreen()", out, sizeof out);
    if (p->js_dirty) { p->js_dirty = 0; web_page_restyle_and_relayout(p); }
}

/* Bytes the page's scripts hold (malloc'd by the JS runtime). */
size_t web_page_js_bytes(web_page_t *pg) {
    page_t *p = (page_t *)pg;
    if (!p || !p->js) return 0;
    JSMemoryUsage mu; JS_ComputeMemoryUsage(p->js->rt, &mu);
    return (size_t)mu.malloc_size;
}

int js_take_scroll(jsctx_t *j) { int s = j->scroll_req; j->scroll_req = -1; return s; }
