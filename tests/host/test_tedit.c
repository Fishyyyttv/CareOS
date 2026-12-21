/* Host tests for gui/tedit.c: caret, selection, word jumps, clipboard keys
 * and undo/redo of the shared text-editing engine. */
#include "kernel.h"
#include "tedit.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *kmalloc(size_t n) { return malloc(n); }
void  kfree(void *p) { free(p); }

/* Clipboard stand-in. */
static char s_clip[256]; static u32 s_clip_len; static bool s_clip_cut;
bool clip_set_text(const char *s, u32 len, bool cut) { memcpy(s_clip, s, len); s_clip_len = len; s_clip_cut = cut; return true; }
const char *clip_text(u32 *len) { if (!s_clip_len) return NULL; if (len) *len = s_clip_len; return s_clip; }

static char g_buf[512];
static tedit_t mk(const char *s, bool multi) {
    tedit_t t; memset(&t, 0, sizeof t);
    strcpy(g_buf, s); t.buf = g_buf; t.len = (u32)strlen(s); t.cap = sizeof g_buf - 1;
    t.caret = t.anchor = t.len; t.multiline = multi; t.undo = tedit_undo_new();
    return t;
}
static void is(const tedit_t *t, const char *want) {
    char got[512]; memcpy(got, t->buf, t->len); got[t->len] = 0;
    if (strcmp(got, want)) { printf("want \"%s\" got \"%s\"\n", want, got); assert(0); }
}

static void test_insert_and_backspace(void) {
    tedit_t t = mk("helo", false);
    tedit_set_caret(&t, 3, false);
    tedit_insert(&t, "l", 1); is(&t, "hello"); assert(t.caret == 4 && !tedit_has_sel(&t));
    tedit_key(&t, '\b', 0); is(&t, "helo"); assert(t.caret == 3);
    tedit_set_caret(&t, 0, false);
    tedit_key(&t, KEY_NAV_DELETE, 0); is(&t, "elo");
    tedit_undo_free(t.undo);
}

static void test_shift_arrows_select_and_typing_replaces(void) {
    tedit_t t = mk("hello world", false);
    tedit_set_caret(&t, 0, false);
    for (int i = 0; i < 5; i++) tedit_key(&t, (char)KEY_NAV_RIGHT, TE_SHIFT);
    u32 a, b; assert(tedit_sel(&t, &a, &b) == 5 && a == 0 && b == 5);
    tedit_key(&t, 'H', 0); is(&t, "H world"); assert(t.caret == 1 && !tedit_has_sel(&t));
    /* An arrow without Shift collapses the selection to its edge. */
    tedit_set_caret(&t, 2, false); tedit_set_caret(&t, 5, true);
    tedit_key(&t, (char)KEY_NAV_LEFT, 0); assert(t.caret == 2 && !tedit_has_sel(&t));
    tedit_undo_free(t.undo);
}

static void test_select_all_copy_cut_paste(void) {
    tedit_t t = mk("abc def", false);
    tedit_key(&t, 0x01, 0);                       /* Ctrl+A */
    u32 a, b; assert(tedit_sel(&t, &a, &b) == 7);
    tedit_key(&t, 0x03, 0);                       /* Ctrl+C */
    assert(s_clip_len == 7 && !memcmp(s_clip, "abc def", 7) && !s_clip_cut);
    tedit_set_caret(&t, 4, false); tedit_set_caret(&t, 7, true);
    tedit_key(&t, 0x18, 0);                       /* Ctrl+X */
    is(&t, "abc "); assert(s_clip_len == 3 && !memcmp(s_clip, "def", 3));
    tedit_set_caret(&t, 0, false);
    tedit_key(&t, 0x16, 0);                       /* Ctrl+V */
    is(&t, "defabc "); assert(t.caret == 3);
    tedit_undo_free(t.undo);
}

static void test_paste_single_line_drops_newlines(void) {
    tedit_t t = mk("", false);
    clip_set_text("a\nb\r\nc", 6, false);
    tedit_key(&t, 0x16, 0);
    is(&t, "a b c");
    tedit_t m = mk("", true);
    strcpy(g_buf, ""); m.len = 0; m.caret = m.anchor = 0;
    tedit_key(&m, 0x16, 0);
    is(&m, "a\nb\nc");
    tedit_undo_free(t.undo); tedit_undo_free(m.undo);
}

static void test_words(void) {
    tedit_t t = mk("one two  three", false);
    assert(tedit_word_left(&t, 14) == 9);
    assert(tedit_word_left(&t, 9) == 4);
    assert(tedit_word_right(&t, 0) == 3);
    assert(tedit_word_right(&t, 3) == 7);
    tedit_select_word(&t, 5);
    u32 a, b; tedit_sel(&t, &a, &b); assert(a == 4 && b == 7);
    tedit_set_caret(&t, 14, false);
    tedit_key(&t, (char)KEY_NAV_LEFT, TE_CTRL | TE_SHIFT);
    tedit_sel(&t, &a, &b); assert(a == 9 && b == 14);
    tedit_undo_free(t.undo);
}

static void test_home_end_multiline(void) {
    tedit_t t = mk("ab\ncdef\ng", true);
    tedit_set_caret(&t, 5, false);
    tedit_key(&t, (char)KEY_NAV_HOME, 0); assert(t.caret == 3);
    tedit_key(&t, (char)KEY_NAV_END, TE_SHIFT); assert(t.caret == 7 && t.anchor == 3);
    tedit_select_line(&t, 4);
    u32 a, b; tedit_sel(&t, &a, &b); assert(a == 3 && b == 8);   /* includes its newline */
    tedit_undo_free(t.undo);
}

static void test_undo_redo_and_typing_coalesces(void) {
    tedit_t t = mk("", false);
    tedit_key(&t, 'h', 0); tedit_key(&t, 'i', 0); tedit_key(&t, ' ', 0);
    tedit_key(&t, 'y', 0); tedit_key(&t, 'o', 0);
    is(&t, "hi yo");
    tedit_key(&t, 0x1A, 0); is(&t, "hi ");        /* one word per step */
    tedit_key(&t, 0x1A, 0); is(&t, "");
    assert(!tedit_undo(&t));                      /* nothing left */
    tedit_key(&t, 0x19, 0); is(&t, "hi ");        /* Ctrl+Y redo */
    tedit_redo(&t); is(&t, "hi yo"); assert(t.caret == 5);
    /* Undo restores what a replacing insert removed, and the selection. */
    tedit_set_caret(&t, 0, false); tedit_set_caret(&t, 2, true);
    tedit_insert(&t, "HEY", 3); is(&t, "HEY yo");
    tedit_undo(&t); is(&t, "hi yo");
    u32 a, b; assert(tedit_sel(&t, &a, &b) == 2 && a == 0 && b == 2);
    /* A new edit after undo drops the redo history. */
    tedit_key(&t, 'Z', 0); assert(!tedit_redo(&t));
    tedit_undo_free(t.undo);
}

static void test_undo_of_backspace_run_and_cut(void) {
    tedit_t t = mk("abcdef", false);
    tedit_key(&t, '\b', 0); tedit_key(&t, '\b', 0); tedit_key(&t, '\b', 0);
    is(&t, "abc");
    tedit_undo(&t); is(&t, "abcdef"); assert(t.caret == 6);
    tedit_set_caret(&t, 1, false); tedit_set_caret(&t, 3, true);
    tedit_key(&t, 0x18, 0); is(&t, "adef");
    tedit_undo(&t); is(&t, "abcdef");
    tedit_undo_free(t.undo);
}

static void test_full_buffer_refuses_without_damage(void) {
    tedit_t t = mk("abc", false);
    t.cap = 4;
    assert(tedit_insert(&t, "d", 1));
    assert(!tedit_insert(&t, "e", 1));
    is(&t, "abcd");
    tedit_undo_free(t.undo);
}

static bool grow(tedit_t *t, u32 need) {
    static char big[2048];
    if (need > sizeof big - 1) return false;
    memcpy(big, t->buf, t->len); t->buf = big; t->cap = sizeof big - 1; return true;
}
static void test_reserve_grows(void) {
    tedit_t t = mk("abc", false);
    t.cap = 3; t.reserve = grow;
    assert(tedit_insert(&t, "defg", 4));
    is(&t, "abcdefg");
    tedit_undo_free(t.undo);
}

static void test_no_undo_store_still_edits(void) {
    tedit_t t = mk("x", false);
    tedit_undo_free(t.undo); t.undo = NULL;
    tedit_key(&t, 'y', 0); is(&t, "xy");
    assert(!tedit_undo(&t));
}

static void test_tedit_key_reports(void) {
    tedit_t t = mk("ab", false);
    assert(tedit_key(&t, 'c', 0) == TE_EDITED);
    assert(tedit_key(&t, (char)KEY_NAV_LEFT, 0) == TE_MOVED);
    assert(tedit_key(&t, 0x03, 0) == TE_MOVED);   /* copy: handled, text unchanged */
    assert(tedit_key(&t, (char)KEY_NAV_UP, 0) == TE_NONE);   /* the app moves between lines */
    tedit_undo_free(t.undo);
}

/* A double click picks a word; dragging from there grows the selection by
 * whole words, either way, and never loses the first word. */
static void test_drag_after_double_click_keeps_words(void) {
    tedit_t t = mk("one two three four", false);
    tdrag_t d;
    tedit_click(&t, 5, 2, false, &d);                 /* "two" */
    assert(t.anchor == 4 && t.caret == 7);
    tedit_drag(&t, 10, &d);                           /* into "three" */
    assert(t.anchor == 4 && t.caret == 13);
    tedit_drag(&t, 1, &d);                            /* back into "one" */
    assert(t.anchor == 7 && t.caret == 0);
    tedit_drag(&t, 6, &d);                            /* inside the first word */
    assert(t.anchor == 4 && t.caret == 7);
    tedit_click(&t, 3, 1, false, &d);                 /* a single click: plain drags */
    tedit_drag(&t, 9, &d);
    assert(t.anchor == 3 && t.caret == 9);
    tedit_drag(&t, 2, NULL);                          /* no origin: plain too */
    assert(t.anchor == 3 && t.caret == 2);
    tedit_undo_free(t.undo);
}

/* Triple click picks a line; dragging grows it by lines. */
static void test_drag_after_triple_click_keeps_lines(void) {
    tedit_t t = mk("ab\ncd\nef", true);
    tdrag_t d;
    tedit_click(&t, 4, 3, false, &d);                 /* "cd" */
    tedit_drag(&t, 7, &d);                            /* into "ef" */
    assert(t.anchor == 3 && t.caret == 8);
    tedit_undo_free(t.undo);
}

int main(void) {
    test_insert_and_backspace();
    test_shift_arrows_select_and_typing_replaces();
    test_select_all_copy_cut_paste();
    test_paste_single_line_drops_newlines();
    test_words();
    test_home_end_multiline();
    test_undo_redo_and_typing_coalesces();
    test_undo_of_backspace_run_and_cut();
    test_full_buffer_refuses_without_damage();
    test_reserve_grows();
    test_no_undo_store_still_edits();
    test_tedit_key_reports();
    test_drag_after_double_click_keeps_words();
    test_drag_after_triple_click_keeps_lines();
    puts("tedit: all tests passed");
    return 0;
}
