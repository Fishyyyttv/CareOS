/* CareOS -- apps/app_careflow.c -- CareFlow: visual automation rules, plus the
 * place where the user decides what Pip may do (permission chips) and sees what
 * Pip actually did (audit log). Rules are WHEN trigger / IF conditions / DO actions,
 * shown as plain sentences; rules are created from templates and then toggled,
 * run now or deleted. */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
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

static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static i32 bw_of(const char *l) { return gfx_str_role_width(l, FONT_ROLE_UI, 1, FONT_W_BOLD) + 26; }
static ui_state_t hov(rect_t r, i32 mx, i32 my) { return rect_contains(r, mx, my) ? UI_HOVER : UI_NORMAL; }

/* CareOS Next: the heading with the master switch, the rules in one outlined
 * group (a sentence each, Run now / Delete / on-off at the right), templates,
 * then what Pip may do and what Pip did. Everything shown is the live rule set,
 * the live grants and the real audit log. */
void app_careflow_draw(window_t *w) {
    cstate_t *s = cst(w);
    rect_t cr = wm_client_rect(w);
    u32 body = g_theme->window_body;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, body);
    if (!s) return;
    s->nhits = 0;
    i32 mx, my; wm_pointer(&mx, &my);
    i32 pad = cr.w >= 560 ? 22 : 14, x = cr.x + pad, y = cr.y + 18, iw = cr.w - 2 * pad;
    if (iw < 260) return;
    gfx_set_clip(cr.x, cr.y, cr.w, cr.h);

    i32 dlh = gfx_role_line_h(FONT_ROLE_DISPLAY, 1);
    gfx_str_role(x, y, "CareFlow", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    gfx_str_role_fit(x, y + dlh + 2, iw - UI_TOGGLE_W - 16, careflow_running() ? "Automation is on" : "Automation is paused",
                     g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    rect_t mr = rect_make(x + iw - UI_TOGGLE_W, y + 6, UI_TOGGLE_W, UI_TOGGLE_H);
    ui_toggle(mr.x, mr.y, careflow_running(), hov(mr, mx, my));
    hit(s, mr, CA_MASTER, 0);
    y += dlh + 2 + lh(1) + 18;

    /* rules */
    ui_label(x + 2, y, "Rules"); y += lh(0) + 8;
    cf_set_t *set = careflow_rules();
    const i32 rh = 56;
    if (set->n == 0) {
        ui_group(rect_make(x, y, iw, 48), body);
        gfx_str_role_fit(x + 14, gfx_role_label_y(y, 48, FONT_ROLE_UI, 1, FONT_W_REGULAR), iw - 28, "No rules yet. Add one from a template below.", g_theme->tx3,
                         FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += 48;
    } else {
        ui_group(rect_make(x, y, iw, (i32)set->n * rh), body);
        i32 runw = bw_of("Run now"), delw = bw_of("Delete");
        for (u32 i = 0; i < set->n; i++) {
            cf_rule_t *r = &set->rules[i];
            i32 ry = y + (i32)i * rh;
            if (i) gfx_hline(x + 1, ry, iw - 2, tk_hair(body));
            rect_t tg = rect_make(x + iw - 14 - UI_TOGGLE_W, ry + (rh - UI_TOGGLE_H) / 2, UI_TOGGLE_W, UI_TOGGLE_H);
            rect_t db = rect_make(tg.x - 12 - delw, ry + (rh - TK_BTN_SM_H) / 2, delw, TK_BTN_SM_H);
            rect_t rb = rect_make(db.x - 6 - runw, db.y, runw, TK_BTN_SM_H);
            i32 tw = rb.x - 12 - (x + 14), th = lh(1) + lh(0) + 1;
            gfx_str_role_fit(x + 14, ry + (rh - th) / 2, tw, r->name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            char d[160]; cf_describe(r, d, sizeof d);
            gfx_str_role_fit(x + 14, ry + (rh - th) / 2 + lh(1) + 1, tw, d, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            ui_toggle(tg.x, tg.y, r->enabled, hov(tg, mx, my));
            hit(s, tg, CA_TOGGLE, (i32)i);
            ui_button(rb, "Run now", UI_BTN_SECONDARY, hov(rb, mx, my));
            hit(s, rb, CA_RUN, (i32)i);
            ui_button(db, "Delete", UI_BTN_GHOST, hov(db, mx, my));
            hit(s, db, CA_DEL, (i32)i);
        }
        y += (i32)set->n * rh;
    }
    y += 18;

    /* templates */
    ui_label(x + 2, y, "Add a rule"); y += lh(0) + 8;
    static const char *const TPL[3] = { "Sort Downloads", "Morning notes", "Big file alert" };
    {
        i32 bx = x;
        for (u32 k = 0; k < 3; k++) {
            i32 bw = bw_of(TPL[k]);
            if (bx + bw > x + iw) { bx = x; y += TK_BTN_SM_H + 6; }
            rect_t b = rect_make(bx, y, bw, TK_BTN_SM_H);
            ui_button(b, TPL[k], UI_BTN_SECONDARY, hov(b, mx, my));
            hit(s, b, CA_TPL, (i32)k);
            bx += bw + 6;
        }
    }
    y += TK_BTN_SM_H + 8;
    if (s->report[0]) gfx_str_role_fit(x + 2, y, iw - 4, s->report, g_theme->ac_tx, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    else if (careflow_last_log()[0]) gfx_str_role_fit(x + 2, y, iw - 4, careflow_last_log(), g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    y += lh(0) + 16;

    /* Pip permissions */
    ui_label(x + 2, y, "What Pip may do"); y += lh(0) + 8;
    u32 g = pip_grants();
    i32 px = x;
    for (u32 k = 0; k < NPERMS; k++) {
        i32 cw = gfx_str_role_width(PERMS[k].label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 30;
        if (px + cw > x + iw) { px = x; y += 34; }
        rect_t c = rect_make(px, y, cw, 28);
        ui_chip(c, PERMS[k].label, UI_ICON_COUNT, (g & PERMS[k].bit) != 0, hov(c, mx, my));
        hit(s, c, CA_PERM, (i32)PERMS[k].bit);
        px += cw + 6;
    }
    y += 28 + 8;
    gfx_str_role_fit(x + 2, y, iw - 4, "Deleting, power, shell and network are never allowed.", g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    y += lh(0) + 16;

    /* audit log */
    ui_label(x + 2, y, "What Pip did recently"); y += lh(0) + 8;
    char log[420]; pip_audit_format(log, sizeof log, 4);
    char lines[4][96]; u32 nl = 0, n = 0;
    for (const char *p = log; nl < 4; p++) {
        if (*p == '\n' || *p == 0) {
            if (n) { lines[nl][n] = 0; nl++; }
            n = 0;
            if (!*p) break;
        } else if (n + 1 < sizeof lines[0]) lines[nl][n++] = *p;
    }
    if (!nl) { kstrcpy(lines[0], "Nothing yet."); nl = 1; }
    if (y + (i32)nl * 32 <= cr.y + cr.h - 6) {
        ui_group(rect_make(x, y, iw, (i32)nl * 32), body);
        for (u32 i = 0; i < nl; i++) {
            if (i) gfx_hline(x + 1, y + (i32)i * 32, iw - 2, tk_hair(body));
            gfx_str_role_fit(x + 14, gfx_role_label_y(y + (i32)i * 32, 32, FONT_ROLE_UI, 0, FONT_W_REGULAR), iw - 28, lines[i], g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
    }
    gfx_clear_clip();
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
