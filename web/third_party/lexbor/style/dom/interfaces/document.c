/*
 * Copyright (C) 2025-2026 Alexander Borisov
 *
 * Author: Alexander Borisov <borisov@lexbor.com>
 */

#include "lexbor/style/dom/interfaces/document.h"
#include "lexbor/style/dom/interfaces/element.h"


static const lexbor_hash_search_t  lxb_style_dom_document_css_customs_se = {
    .cmp = lexbor_str_data_ncasecmp,
    .hash = lexbor_hash_make_id
};

static const lexbor_hash_insert_t  lxb_style_dom_document_css_customs_in = {
    .copy = lexbor_hash_copy,
    .cmp = lexbor_str_data_ncasecmp,
    .hash = lexbor_hash_make_id
};

typedef struct {
    lexbor_hash_entry_t entry;
    uintptr_t           id;
}
lxb_dom_document_css_custom_entry_t;

typedef struct {
    lxb_dom_element_t               *element;
    lxb_css_rule_declaration_list_t *list;
}
lxb_dom_document_remove_ctx_t;


static lxb_dom_document_css_custom_entry_t *
lxb_dom_document_css_customs_insert(lxb_dom_document_t *document,
                                    const lxb_char_t *key, size_t length);

static lxb_status_t
lxb_dom_document_style_remove_by_rule_cb(lxb_dom_node_t *node,
                                         lxb_css_selector_specificity_t spec,
                                         void *ctx);

static lxb_status_t
lxb_dom_document_style_remove_avl_cb(lexbor_avl_t *avl,
                                     lexbor_avl_node_t **root,
                                     lexbor_avl_node_t *node, void *ctx);

static lxb_status_t
lxb_dom_document_style_attach_cb(lxb_dom_node_t *node,
                                 lxb_css_selector_specificity_t spec, void *ctx);


lxb_status_t
lxb_dom_document_css_init(lxb_dom_document_t *document, bool init_events)
{
    lxb_status_t status;
    lxb_dom_document_css_t *css = document->css;

    (void) init_events; /* Deprecated. */

    if (css != NULL) {
        return LXB_STATUS_OK;
    }

    css = lexbor_calloc(1, sizeof(lxb_dom_document_css_t));
    if (css == NULL) {
        return LXB_STATUS_ERROR_MEMORY_ALLOCATION;
    }

    document->css = css;

    css->memory = lxb_css_memory_create();
    status = lxb_css_memory_init(css->memory, 1024);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    css->css_selectors = lxb_css_selectors_create();
    status = lxb_css_selectors_init(css->css_selectors);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    css->parser = lxb_css_parser_create();
    status = lxb_css_parser_init(css->parser, NULL);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    lxb_css_parser_memory_set(css->parser, css->memory);
    lxb_css_parser_selectors_set(css->parser, css->css_selectors);

    css->selectors = lxb_selectors_create();
    status = lxb_selectors_init(css->selectors);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    css->styles = lexbor_avl_create();
    status = lexbor_avl_init(css->styles, 2048, sizeof(lxb_style_node_t));
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    css->stylesheets = lexbor_array_create();
    status = lexbor_array_init(css->stylesheets, 16);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    css->weak = lexbor_dobject_create();
    status = lexbor_dobject_init(css->weak, 2048,
                                 sizeof(lxb_style_weak_t));
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    status = lxb_dom_document_css_customs_init(document);
    if (status != LXB_STATUS_OK) {
        goto failed;
    }

    return LXB_STATUS_OK;

failed:

    lxb_dom_document_css_destroy(document);

    return status;
}

void
lxb_dom_document_css_destroy(lxb_dom_document_t *document)
{
    lxb_dom_document_css_t *css = document->css;

    if (document->css == NULL
        || lxb_dom_interface_node(document)->owner_document
        != lxb_dom_interface_document(document))
    {
        return;
    }

    css->memory = lxb_css_memory_destroy(css->memory, true);
    css->css_selectors = lxb_css_selectors_destroy(css->css_selectors, true);
    css->parser = lxb_css_parser_destroy(css->parser, true);
    css->selectors = lxb_selectors_destroy(css->selectors, true);
    css->styles = lexbor_avl_destroy(css->styles, true);
    css->stylesheets = lexbor_array_destroy(css->stylesheets, true);
    css->weak = lexbor_dobject_destroy(css->weak, true);

    lxb_dom_document_css_customs_destroy(document);

    document->css = lexbor_free(css);
}

void
lxb_dom_document_css_clean(lxb_dom_document_t *document)
{
    lxb_dom_document_css_t *css;

    if (lxb_dom_interface_node(document)->owner_document
        == lxb_dom_interface_document(document))
    {
        if (document->css == NULL) {
            return;
        }

        css = document->css;

        lxb_css_memory_clean(css->memory);
        lxb_css_selectors_clean(css->css_selectors);
        lxb_css_parser_clean(css->parser);
        lxb_selectors_clean(css->selectors);
        lexbor_avl_clean(css->styles);
        lexbor_array_clean(css->stylesheets);
        lexbor_dobject_clean(css->weak);
    }
}

lxb_status_t
lxb_dom_document_css_customs_init(lxb_dom_document_t *document)
{
    lxb_dom_document_css_t *css = document->css;

    css->customs_id = LXB_CSS_PROPERTY__LAST_ENTRY;

    css->customs = lexbor_hash_create();
    return lexbor_hash_init(css->customs, 512,
                            sizeof(lxb_dom_document_css_custom_entry_t));
}

void
lxb_dom_document_css_customs_destroy(lxb_dom_document_t *document)
{
    document->css->customs = lexbor_hash_destroy(document->css->customs, true);
}

uintptr_t
lxb_dom_document_css_customs_find_id(const lxb_dom_document_t *document,
                                     const lxb_char_t *key, size_t length)
{
    const lxb_dom_document_css_custom_entry_t *entry;

    entry = lexbor_hash_search(document->css->customs,
                               &lxb_style_dom_document_css_customs_se,
                               key, length);

    return (entry != NULL) ? entry->id : 0;
}

static lxb_dom_document_css_custom_entry_t *
lxb_dom_document_css_customs_insert(lxb_dom_document_t *document,
                                    const lxb_char_t *key, size_t length)
{
    lxb_dom_document_css_custom_entry_t *entry;

    if (UINTPTR_MAX - document->css->customs_id == 0) {
        return NULL;
    }

    entry = lexbor_hash_insert(document->css->customs,
                               &lxb_style_dom_document_css_customs_in,
                               key, length);
    if (entry == NULL) {
        return NULL;
    }

    entry->id = document->css->customs_id++;

    return entry;
}

uintptr_t
lxb_dom_document_css_customs_id(lxb_dom_document_t *document,
                                const lxb_char_t *key, size_t length)
{
    lxb_dom_document_css_custom_entry_t *entry;

    entry = lexbor_hash_search(document->css->customs,
                               &lxb_style_dom_document_css_customs_se,
                               key, length);
    if (entry != NULL) {
        return entry->id;
    }

    entry = lxb_dom_document_css_customs_insert(document, key, length);
    if (entry == NULL) {
        return 0;
    }

    return entry->id;
}

lxb_status_t
lxb_dom_document_stylesheet_attach(lxb_dom_document_t *document,
                                   lxb_css_stylesheet_t *sst)
{
    lxb_status_t status;

    status = lexbor_array_push(document->css->stylesheets, sst);
    if (status != LXB_STATUS_OK) {
        return status;
    }

    return lxb_dom_document_stylesheet_apply(document, sst);
}

/* CareOS: rules are matched only against the elements that carry their key (an id or class of the
 * rightmost compound), found in an index of the document built once per sheet. A sheet of thousands of
 * one-class rules (StyleX, Tailwind) then costs one tree walk instead of one walk per rule. Rules
 * without such a key still walk the tree. Keys compare ASCII case-insensitively, so the candidates are
 * a superset; lxb_selectors_match_node makes the exact decision. */
typedef struct { lxb_dom_node_t *node; size_t next; } cx_ent_t;
typedef struct { const lxb_char_t *k; size_t n; uint32_t h; uint8_t kind; size_t head; } cx_slot_t;
typedef struct { lxb_dom_node_t *node; uint32_t gen; } cx_seen_t;
typedef struct {
    cx_slot_t *slots; size_t cap;
    cx_ent_t *ents; size_t nents, ents_cap;
    cx_seen_t *seen; size_t seen_cap; uint32_t gen;
} cx_index_t;

#define CX_NONE ((size_t) -1)

static uint32_t cx_hash(const lxb_char_t *s, size_t n, uint8_t kind) {
    uint32_t h = 2166136261u ^ kind;
    for (size_t i = 0; i < n; i++) {
        lxb_char_t c = s[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 16777619u;
    }
    return h;
}

static bool cx_eq(const lxb_char_t *a, const lxb_char_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        lxb_char_t x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return true;
}

static cx_slot_t *cx_slot(cx_index_t *ix, const lxb_char_t *k, size_t n, uint8_t kind, bool add) {
    uint32_t h = cx_hash(k, n, kind);
    for (size_t i = h & (ix->cap - 1);; i = (i + 1) & (ix->cap - 1)) {
        cx_slot_t *s = &ix->slots[i];
        if (s->k == NULL) {
            if (!add) return NULL;
            s->k = k; s->n = n; s->h = h; s->kind = kind; s->head = CX_NONE;
            return s;
        }
        if (s->h == h && s->n == n && s->kind == kind && cx_eq(s->k, k, n)) return s;
    }
}

static bool cx_ws(lxb_char_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

/* Calls fn for each whitespace-separated token of v (n bytes). */
static void cx_tokens(cx_index_t *ix, const lxb_char_t *v, size_t n, uint8_t kind, lxb_dom_node_t *node, bool add) {
    size_t i = 0;
    while (i < n) {
        while (i < n && cx_ws(v[i])) i++;
        size_t s = i;
        while (i < n && !cx_ws(v[i])) i++;
        if (i == s) break;
        if (!add) { ix->ents_cap++; continue; }
        cx_slot_t *sl = cx_slot(ix, v + s, i - s, kind, true);
        if (sl->head != CX_NONE && ix->ents[sl->head].node == node) continue;   /* class="a a" */
        if (ix->nents >= ix->ents_cap) continue;
        ix->ents[ix->nents].node = node;
        ix->ents[ix->nents].next = sl->head;
        sl->head = ix->nents++;
    }
}

static void cx_walk(cx_index_t *ix, lxb_dom_node_t *root, bool add) {
    lxb_dom_node_t *node = root->first_child;
    while (node != NULL) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            lxb_dom_element_t *el = lxb_dom_interface_element(node);
            size_t n = 0;
            const lxb_char_t *v = lxb_dom_element_get_attribute(el, (const lxb_char_t *) "id", 2, &n);
            if (v != NULL && n) cx_tokens(ix, v, n, 1, node, add);
            n = 0;
            v = lxb_dom_element_get_attribute(el, (const lxb_char_t *) "class", 5, &n);
            if (v != NULL && n) cx_tokens(ix, v, n, 2, node, add);
            if (node->first_child != NULL) { node = node->first_child; continue; }
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
}

static bool cx_build(cx_index_t *ix, lxb_dom_document_t *document) {
    memset(ix, 0, sizeof *ix);
    lxb_dom_node_t *root = lxb_dom_interface_node(document);
    cx_walk(ix, root, false);                       /* count the tokens */
    size_t cap = 64;
    while (cap < ix->ents_cap * 2 + 16) cap <<= 1;
    ix->cap = cap;
    ix->slots = lexbor_calloc(cap, sizeof(cx_slot_t));
    ix->ents = lexbor_malloc((ix->ents_cap ? ix->ents_cap : 1) * sizeof(cx_ent_t));
    ix->seen_cap = cap;
    ix->seen = lexbor_calloc(cap, sizeof(cx_seen_t));
    if (ix->slots == NULL || ix->ents == NULL || ix->seen == NULL) return false;
    cx_walk(ix, root, true);
    return true;
}

static void cx_free(cx_index_t *ix) {
    if (ix->slots) lexbor_free(ix->slots);
    if (ix->ents) lexbor_free(ix->ents);
    if (ix->seen) lexbor_free(ix->seen);
}

/* The id or class of the rightmost compound of one complex selector (an id preferred), or NULL. */
static const lxb_css_selector_t *cx_key(const lxb_css_selector_list_t *list) {
    const lxb_css_selector_t *best = NULL;
    for (const lxb_css_selector_t *s = list->last; s != NULL; s = s->prev) {
        if (s->name.length) {
            if (s->type == LXB_CSS_SELECTOR_TYPE_ID) return s;
            if (s->type == LXB_CSS_SELECTOR_TYPE_CLASS && best == NULL) best = s;
        }
        if (s->combinator != LXB_CSS_SELECTOR_COMBINATOR_CLOSE) break;
    }
    return best;
}

/* true the first time node is seen for the current rule */
static bool cx_first_sight(cx_index_t *ix, lxb_dom_node_t *node) {
    size_t h = ((uintptr_t) node >> 4) * 2654435761u;
    for (size_t i = h & (ix->seen_cap - 1);; i = (i + 1) & (ix->seen_cap - 1)) {
        cx_seen_t *s = &ix->seen[i];
        if (s->gen != ix->gen) { s->gen = ix->gen; s->node = node; return true; }
        if (s->node == node) return false;
    }
}

static lxb_status_t cx_style_attach(lxb_dom_document_t *document, cx_index_t *ix, lxb_css_rule_style_t *style) {
    if (ix == NULL || style->selector == NULL) return lxb_dom_document_style_attach(document, style);
    int nl = 0;
    for (const lxb_css_selector_list_t *l = style->selector; l != NULL; l = l->next) {
        if (cx_key(l) == NULL) return lxb_dom_document_style_attach(document, style);
        nl++;
    }
    lxb_selectors_t *sel = document->css->selectors;
    if (nl > 1 && ++ix->gen == 0) { memset(ix->seen, 0, ix->seen_cap * sizeof(cx_seen_t)); ix->gen = 1; }
    for (const lxb_css_selector_list_t *l = style->selector; l != NULL; l = l->next) {
        const lxb_css_selector_t *k = cx_key(l);
        cx_slot_t *s = cx_slot(ix, k->name.data, k->name.length, k->type == LXB_CSS_SELECTOR_TYPE_ID ? 1 : 2, false);
        if (s == NULL) continue;
        for (size_t i = s->head; i != CX_NONE; i = ix->ents[i].next) {
            lxb_dom_node_t *node = ix->ents[i].node;
            if (nl > 1 && !cx_first_sight(ix, node)) continue;
            lxb_selectors_match_node(sel, node, style->selector, lxb_dom_document_style_attach_cb, style);
        }
    }
    return LXB_STATUS_OK;
}

lxb_status_t
lxb_dom_document_stylesheet_apply(lxb_dom_document_t *document,
                                  lxb_css_stylesheet_t *sst)
{
    lxb_status_t status = LXB_STATUS_OK;
    lxb_css_rule_t *rule;
    lxb_css_rule_list_t *list;
    cx_index_t index, *ix = NULL;

    rule = sst->root;

    if (rule->type != LXB_CSS_RULE_LIST) {
        return LXB_STATUS_ERROR_WRONG_ARGS;
    }

    list = lxb_css_rule_list(rule);
    rule = list->first;
    if (cx_build(&index, document)) ix = &index;

    while (rule != NULL) {
        switch (rule->type) {
            case LXB_CSS_RULE_STYLE:
                status = cx_style_attach(document, ix,
                                         lxb_css_rule_style(rule));
                break;

            default:
                break;
        }

        if (status != LXB_STATUS_OK) {
            /* FIXME: what to do with an error? */
        }

        rule = rule->next;
    }

    cx_free(&index);
    return LXB_STATUS_OK;
}

lxb_status_t
lxb_dom_document_stylesheet_add(lxb_dom_document_t *document,
                                lxb_css_stylesheet_t *sst)
{
    if (sst == NULL) {
        return LXB_STATUS_OK;
    }

    return lexbor_array_push(document->css->stylesheets, sst);
}

lxb_status_t
lxb_dom_document_stylesheet_remove(lxb_dom_document_t *document,
                                   lxb_css_stylesheet_t *sst)
{
    size_t i, length;
    lxb_status_t status = LXB_STATUS_OK;
    lxb_css_rule_t *rule;
    lxb_css_rule_list_t *list;
    lxb_css_stylesheet_t *sst_in;

    if (sst == NULL) {
        return LXB_STATUS_OK;
    }

    rule = sst->root;

    if (rule->type != LXB_CSS_RULE_LIST) {
        return LXB_STATUS_ERROR_WRONG_ARGS;
    }

    list = lxb_css_rule_list(rule);
    rule = list->first;

    while (rule != NULL) {
        switch (rule->type) {
            case LXB_CSS_RULE_STYLE:
                status = lxb_dom_document_style_remove(document,
                                                       lxb_css_rule_style(rule));
                break;

            default:
                break;
        }

        if (status != LXB_STATUS_OK) {
            /* FIXME: what to do with an error? */
        }

        rule = rule->next;
    }

    length = lexbor_array_length(document->css->stylesheets);

    for (i = 0; i < length; i++) {
        sst_in = lexbor_array_get(document->css->stylesheets, i);

        if (sst_in == sst) {
            lexbor_array_delete(document->css->stylesheets, i, 1);
            length = lexbor_array_length(document->css->stylesheets);
        }
    }

    return LXB_STATUS_OK;
}

lxb_status_t
lxb_dom_document_element_styles_attach(lxb_dom_element_t *element)
{
    lxb_status_t status = LXB_STATUS_OK;
    lxb_css_rule_t *rule;
    lexbor_array_t *ssts;
    lxb_css_rule_list_t *list;
    lxb_css_stylesheet_t *sst;
    lxb_dom_document_t *document;

    document = lxb_dom_interface_node(element)->owner_document;
    ssts = document->css->stylesheets;

    for (size_t i = 0; i < lexbor_array_length(ssts); i++) {
        sst = lexbor_array_get(ssts, i);

        list = lxb_css_rule_list(sst->root);
        rule = list->first;

        while (rule != NULL) {
            switch (rule->type) {
                case LXB_CSS_RULE_STYLE:
                    status = lxb_dom_document_style_attach_by_element(document,
                                             element, lxb_css_rule_style(rule));
                    break;

                default:
                    break;
            }

            if (status != LXB_STATUS_OK) {
                /* FIXME: what to do with an error? */
            }

            rule = rule->next;
        }
    }

    return LXB_STATUS_OK;
}

void
lxb_dom_document_stylesheet_destroy_all(lxb_dom_document_t *document,
                                        bool destroy_memory)
{
    bool is;
    size_t length;
    lxb_css_stylesheet_t *sst;
    lxb_dom_document_css_t *css = document->css;

    length = lexbor_array_length(css->stylesheets);

    for (size_t i = 0; i < length; i++) {
        sst = lexbor_array_pop(css->stylesheets);
        is = destroy_memory && css->memory != sst->memory;

        (void) lxb_css_stylesheet_destroy(sst, is);
    }
}

lxb_status_t
lxb_dom_document_style_attach(lxb_dom_document_t *document,
                              lxb_css_rule_style_t *style)
{
    lxb_dom_document_css_t *css = document->css;

    return lxb_selectors_find(css->selectors, lxb_dom_interface_node(document),
                              style->selector, lxb_dom_document_style_attach_cb, style);
}

lxb_status_t
lxb_dom_document_style_remove(lxb_dom_document_t *document,
                              lxb_css_rule_style_t *style)
{
    lxb_dom_document_css_t *css = document->css;

    return lxb_selectors_find(css->selectors, lxb_dom_interface_node(document),
                              style->selector,
                              lxb_dom_document_style_remove_by_rule_cb, style);
}

static lxb_status_t
lxb_dom_document_style_remove_by_rule_cb(lxb_dom_node_t *node,
                                         lxb_css_selector_specificity_t spec,
                                         void *ctx)
{
    lxb_dom_element_t *el;
    lxb_dom_document_t *doc;
    lxb_css_rule_style_t *style = ctx;
    lxb_dom_document_remove_ctx_t context;

    el = lxb_dom_interface_element(node);

    if (el->style == NULL) {
        return LXB_STATUS_OK;
    }

    doc = node->owner_document;

    context.element = el;
    context.list = style->declarations;

    return lexbor_avl_foreach(doc->css->styles, &el->style,
                              lxb_dom_document_style_remove_avl_cb, &context);
}

static lxb_status_t
lxb_dom_document_style_remove_avl_cb(lexbor_avl_t *avl,
                                     lexbor_avl_node_t **root,
                                     lexbor_avl_node_t *node, void *ctx)
{
    lxb_dom_element_t *element;
    lxb_dom_document_remove_ctx_t *context;

    context = ctx;
    element = context->element;

    lxb_dom_element_style_remove_by_list(element, (lxb_style_node_t *) node,
                                         context->list);
    return LXB_STATUS_OK;
}

lxb_status_t
lxb_dom_document_style_attach_by_element(lxb_dom_document_t *document,
                                         lxb_dom_element_t *element,
                                         lxb_css_rule_style_t *style)
{
    lxb_dom_document_css_t *css = document->css;

    return lxb_selectors_match_node(css->selectors, lxb_dom_interface_node(element),
                                    style->selector, lxb_dom_document_style_attach_cb, style);
}

static lxb_status_t
lxb_dom_document_style_attach_cb(lxb_dom_node_t *node,
                                 lxb_css_selector_specificity_t spec, void *ctx)
{
    lxb_css_rule_style_t *style = ctx;

    if (style->declarations == NULL) {
        return LXB_STATUS_OK;
    }

    return lxb_dom_element_style_list_append(lxb_dom_interface_element(node),
                                             style->declarations, spec);
}

lxb_status_t
lxb_document_apply_stylesheets(lxb_dom_document_t *document)
{
    size_t i, length;
    lxb_status_t status;
    lxb_css_stylesheet_t *sst;

    if (document->css == NULL) {
        return LXB_STATUS_OK;
    }

    length = lexbor_array_length(document->css->stylesheets);

    for (i = 0; i < length; i++) {
        sst = lexbor_array_get(document->css->stylesheets, i);

        status = lxb_dom_document_stylesheet_apply(document, sst);
        if (status != LXB_STATUS_OK) {
            return status;
        }
    }

    return LXB_STATUS_OK;
}
