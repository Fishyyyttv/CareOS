/* CareOS -- apps/app_careflow.c -- CareFlow: visual automation rules, plus the
 * place where the user decides what Pip may do (permission chips) and sees what
 * Pip actually did (audit log). Rules are WHEN trigger / IF conditions / DO actions,
 * shown as plain sentences; rules are created from templates and then toggled,
 * run now or deleted. */
#include "apps_common.h"
#include "ui.h"
#include "../gui/careflow/careflow_runner.h"
#include "../gui/pip/pip_actions.h"

enum { CA_NONE = 0, CA_MASTER, CA_TOGGLE, CA_RUN, CA_DEL, CA_TPL, CA_PERM };
typedef struct { rect_t r; u8 act; i32 arg; } chit_t;
typedef struct { chit_t hits[64]; u32 nhits; char report[96]; } cstate_t;

static cstate_t *cst(window_t *w) {
    if (!w->app_state) {
        cstate_t *s = (cstate_t *)kmalloc(sizeof(cstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        w->app_state = s;
    }
    return (cstate_t *)w->app_state;
}
static void hit(cstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < sizeof s->hits / sizeof s->hits[0]) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}

static const struct { u32 bit; const char *label; } PERMS[] = {
    { PIP_PERM_READ_SYSTEM, "System info" }, { PIP_PERM_OPEN_APPS, "Open apps" },
    { PIP_PERM_READ_FILES, "Read files" },   { PIP_PERM_WRITE_FILES, "Write files" },
    { PIP_PERM_SETTINGS, "Settings" },       { PIP_PERM_SESSION, "Lock screen" },
};
#define NPERMS ((u32)(sizeof PERMS / sizeof PERMS[0]))

void app_careflow_init(window_t *w) { (void)cst(w); }

void app_careflow_draw(window_t *w) {
    cstate_t *s = cst(w);
    rect_t cr = wm_client_rect(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, COL_BG);
    if (!s) return;
    s->nhits = 0;
    i32 x = cr.x + 14, y = cr.y + 10, iw = cr.w - 28;

    gfx_str_ex(x, y, "CareFlow", COL_TEXT, COL_TRANSPARENT, FONT_H3);
    gfx_str(x + 130, y + 4, careflow_running() ? "Automation is on" : "Automation is paused", COL_DIM, COL_TRANSPARENT);
    rect_t mr = rect_make(cr.x + cr.w - 14 - UI_TOGGLE_W, y, UI_TOGGLE_W, UI_TOGGLE_H);
    ui_toggle(mr.x, mr.y, careflow_running(), UI_NORMAL);
    hit(s, mr, CA_MASTER, 0);
    y += 38;

    /* rules */
    cf_set_t *set = careflow_rules();
    if (set->n == 0) {
        gfx_str(x, y + 6, "No rules yet. Add one from a template below.", COL_DIM, COL_TRANSPARENT);
        y += 30;
    }
    for (u32 i = 0; i < set->n; i++) {
        cf_rule_t *r = &set->rules[i];
        rect_t row = rect_make(x, y, iw, 44);
        gfx_rect_rounded(row.x, row.y, row.w, row.h, 8, COL_SURFACE);
        gfx_str_clipped(row.x + 10, row.y + 5, iw - 230, r->name, COL_TEXT, COL_TRANSPARENT);
        char d[160]; cf_describe(r, d, sizeof d);
        gfx_str_clipped(row.x + 10, row.y + 24, iw - 230, d, COL_DIM, COL_TRANSPARENT);
        rect_t tg = rect_make(row.x + row.w - 52, row.y + 7, UI_TOGGLE_W, UI_TOGGLE_H);
        ui_toggle(tg.x, tg.y, r->enabled, UI_NORMAL);
        hit(s, tg, CA_TOGGLE, (i32)i);
        rect_t rb = rect_make(row.x + row.w - 52 - 150, row.y + 8, 66, 28);
        ui_button(rb, "Run now", UI_BTN_SECONDARY, UI_NORMAL);
        hit(s, rb, CA_RUN, (i32)i);
        rect_t db = rect_make(row.x + row.w - 52 - 78, row.y + 8, 66, 28);
        ui_button(db, "Delete", UI_BTN_GHOST, UI_NORMAL);
        hit(s, db, CA_DEL, (i32)i);
        y += 50;
    }

    /* templates */
    y += 4;
    gfx_str(x, y, "Add a rule", COL_DIM, COL_TRANSPARENT); y += 20;
    static const char *const TPL[3] = { "Sort Downloads", "Morning notes", "Big file alert" };
    for (u32 k = 0; k < 3; k++) {
        rect_t b = rect_make(x + (i32)k * 150, y, 140, 30);
        ui_button(b, TPL[k], UI_BTN_SECONDARY, UI_NORMAL);
        hit(s, b, CA_TPL, (i32)k);
    }
    y += 40;
    if (s->report[0]) { gfx_str_clipped(x, y, iw, s->report, COL_PRIMARY, COL_TRANSPARENT); }
    else if (careflow_last_log()[0]) gfx_str_clipped(x, y, iw, careflow_last_log(), COL_DIM, COL_TRANSPARENT);
    y += 26;

    /* Pip permissions */
    gfx_str(x, y, "What Pip may do (deleting, power, shell and network are never allowed)", COL_DIM, COL_TRANSPARENT); y += 20;
    u32 g = pip_grants();
    i32 px = x;
    for (u32 k = 0; k < NPERMS; k++) {
        i32 cw = 96;
        if (px + cw > cr.x + cr.w - 10) { px = x; y += 34; }
        rect_t c = rect_make(px, y, cw, 28);
        ui_chip(c, PERMS[k].label, UI_ICON_COUNT, (g & PERMS[k].bit) != 0, UI_NORMAL);
        hit(s, c, CA_PERM, (i32)PERMS[k].bit);
        px += cw + 8;
    }
    y += 40;

    /* audit log */
    gfx_str(x, y, "What Pip did recently", COL_DIM, COL_TRANSPARENT); y += 18;
    char log[420]; pip_audit_format(log, sizeof log, 4);
    if (!log[0]) gfx_str(x, y, "Nothing yet.", COL_MUTED, COL_TRANSPARENT);
    else {
        char line[96]; u32 n = 0;
        for (const char *p = log;; p++) {
            if (*p == '\n' || *p == 0) {
                line[n] = 0;
                if (n && y + 16 < cr.y + cr.h) { gfx_str_clipped(x, y, iw, line, COL_MUTED, COL_TRANSPARENT); y += 16; }
                n = 0;
                if (!*p) break;
            } else if (n + 1 < sizeof line) line[n++] = *p;
        }
    }
}

void app_careflow_click(window_t *w, i32 x, i32 y) {
    cstate_t *s = cst(w);
    if (!s) return;
    for (u32 k = s->nhits; k-- > 0;) {
        const chit_t *h = &s->hits[k];
        if (!rect_contains(h->r, x, y)) continue;
        cf_set_t *set = careflow_rules();
        s->report[0] = 0;
        switch (h->act) {
        case CA_MASTER: careflow_set_running(!careflow_running()); break;
        case CA_TOGGLE:
            if ((u32)h->arg < set->n) { set->rules[h->arg].enabled = !set->rules[h->arg].enabled; careflow_rule_changed((u32)h->arg); careflow_save(); }
            break;
        case CA_RUN: careflow_run_now((u32)h->arg, s->report, sizeof s->report); break;
        case CA_DEL:
            if ((u32)h->arg < set->n) { cf_set_remove(set, (u32)h->arg); for (u32 i = 0; i < set->n + 1 && i < CF_MAX_RULES; i++) careflow_rule_changed(i); careflow_save(); }
            break;
        case CA_TPL: {
            cf_rule_t r; cf_rule_clear(&r);
            char dl[80]; careflow_downloads_path(dl);
            if (h->arg == 0) cf_template_sort_downloads(&r, dl);
            else if (h->arg == 1) cf_template_morning_notes(&r);
            else cf_template_big_files(&r, dl);
            if (cf_set_add(set, &r) < 0) kstrcpy(s->report, "That's the most rules CareFlow can hold.");
            else careflow_save();
            break;
        }
        case CA_PERM: pip_set_grants(pip_grants() ^ (u32)h->arg); break;   /* NEVER bits are stripped inside */
        default: break;
        }
        return;
    }
}

void app_careflow_key(window_t *w, char c) { (void)w; (void)c; }
