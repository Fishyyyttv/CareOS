/* CareOS v9 -- apps/app_users.c -- live user management */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"

static void users_set_status(window_t *w, const char *msg, u32 color) {
    kstrncpy(w->users_status, msg, sizeof(w->users_status) - 1);
    w->users_status[sizeof(w->users_status) - 1] = '\0';
    w->users_status_color = color;
}

static void users_mask(const char *src, char *out, u32 max) {
    u32 len = (u32)kstrlen(src);
    if (len >= max) len = max - 1;
    for (u32 i = 0; i < len; i++) out[i] = '*';
    out[len] = '\0';
}

static u32 users_collect(user_t **list, u32 max) {
    u32 count = 0;
    user_t *u = (user_t*)user_get_by_uid(0);
    if (u && count < max) list[count++] = u;
    for (u32 uid = 1000; uid < 1128 && count < max; uid++) {
        u = (user_t*)user_get_by_uid(uid);
        if (u) list[count++] = u;
    }
    return count;
}

static const user_t *users_selected(window_t *w) {
    return (const user_t*)user_get_by_uid(w->um_sel ? w->um_sel : user_current_uid());
}

void app_users_init(window_t *w){
    w->um_sel = user_current_uid();
    w->um_input_name[0] = '\0';
    w->um_input_pass[0] = '\0';
    w->um_field = 0;
    users_set_status(w, user_is_root()
        ? "Root can create, delete, and promote users"
        : "Sign in as root to manage other accounts", COL_DIM);
}

/* Shared layout — must match between draw and click.
 *
 * Every panel here stacks an H2 heading over a BODY subtitle, so the offsets
 * are expressions over the live line heights rather than the old literals
 * (52 header, 40 rows, +20 subtitle). Those were tuned for a 13px body face
 * and a 2x-scaled heading; with JetBrains Mono's 17px body and 26px H2 the
 * headings landed on top of their own subtitles. */
#define UM_BODY_H     (FONT_H * (i32)GFX_FONT_SCALE)
#define UM_H2_H       gfx_line_h_ex(FONT_H2)
#define UM_HDR_TOP    10
#define UM_HDR_SUB_Y  (UM_HDR_TOP + UM_H2_H + 2)
#define UM_LIST_HDR   (UM_HDR_SUB_Y + UM_BODY_H + 6)
#define UM_LIST_START (UM_LIST_HDR + 8)
#define UM_ROW_PAD     7
#define UM_ROW_H      44
#define UM_ROW_GAP     4
#define UM_INFO_Y      12
#define UM_INFO_H     136
#define UM_INFO_ROW    34
#define UM_FORM_Y     (UM_INFO_Y + UM_INFO_H + 20)
#define UM_FORM_SUB_Y (UM_FORM_Y + UM_H2_H + 2)
#define UM_INPUT_Y    (UM_FORM_SUB_Y + UM_BODY_H + 8)
#define UM_BTN_Y      (UM_INPUT_Y + UM_INPUT_H + 10)
#define UM_BTN_H       34
#define UM_INPUT_H     36
#define UM_SB_H       (UM_BODY_H + 9)

/* CareOS Next: accounts on the pane at the left (34 px rows, the accent tint on
 * the selected one), the chosen account's facts in a group at the right, then
 * the create form. The geometry constants are shared with app_users_click. */
static i32 ulh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static void ufield(rect_t r, const char *text, const char *ph, bool focused) {
    ui_field_frame(r, TK_R_BUTTON, focused);
    i32 ty = r.y + (r.h - ulh(1)) / 2;
    if (text[0]) gfx_str_role_fit(r.x + 12, ty, r.w - 24, text, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else gfx_str_role_fit(r.x + 12, ty, r.w - 24, ph, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (focused && ((timer_ms() / 500) & 1) == 0) {
        i32 cx = r.x + 12 + (text[0] ? gfx_str_role_width(text, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0) + 1;
        if (cx < r.x + r.w - 10) gfx_rect(cx, ty + 1, 2, ulh(1) - 2, g_theme->ac);
    }
}

void app_users_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    user_t *list[24];
    const user_t *selected;
    u32 count = users_collect(list, 24);
    i32 list_w = cr.w * 44 / 100;
    i32 det_x  = cr.x + list_w + 1;
    i32 det_w  = cr.w - list_w - 1;
    i32 dpx    = det_x + 14;
    i32 dpw    = det_w - 28;
    char masked[32];
    char last_login[32];
    u32 body = g_theme->window_body, pane = g_theme->pane;
    i32 mx, my; wm_pointer(&mx, &my);

    gfx_rect(cr.x, cr.y, cr.w, cr.h, body);
    gfx_rect(cr.x, cr.y, list_w, cr.h, pane);
    gfx_vline(cr.x + list_w, cr.y, cr.h, g_theme->line);

    /* Left: heading, then the accounts. */
    gfx_str_role(cr.x + 14, cr.y + UM_HDR_TOP, "Accounts", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    {
        char sub[40]; ksprintf(sub, "%u on this computer", count);
        gfx_str_role_fit(cr.x + 14, cr.y + UM_HDR_SUB_Y, list_w - 28, sub, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
    i32 um_pitch   = UM_ROW_H + UM_ROW_GAP;
    i32 um_list_bot = cr.y + cr.h - 8;
    {
        i32 vis = (um_list_bot - (cr.y + UM_LIST_START)) / um_pitch; if (vis < 1) vis = 1;
        u32 maxs = (count > (u32)vis) ? count - (u32)vis : 0;
        if (w->scroll > maxs) w->scroll = maxs;
    }
    for (u32 i = w->scroll; i < count; i++) {
        user_t *u = list[i];
        i32 ry = cr.y + UM_LIST_START + ((i32)i - (i32)w->scroll) * um_pitch;
        if (ry + UM_ROW_H > um_list_bot) break;
        rect_t r = rect_make(cr.x + 8, ry, list_w - 16, UM_ROW_H);
        bool sel = (u->uid == w->um_sel) || (!w->um_sel && u->uid == user_current_uid());
        if (sel) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_soft(pane));
        else if (rect_contains(r, mx, my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(pane));
        /* Avatar: the initial on the accent for administrators, neutral otherwise. */
        i32 ay = ry + UM_ROW_H / 2;
        gfx_circle_fill(r.x + 10 + 13, ay, 13, u->is_root ? g_theme->ac : g_theme->card);
        char init[2] = { (char)((u->name[0] >= 'a' && u->name[0] <= 'z') ? u->name[0] - 32 : u->name[0]), '\0' };
        gfx_str_role(r.x + 10 + 13 - gfx_str_role_width(init, FONT_ROLE_UI, 1, FONT_W_BOLD) / 2, ay - ulh(1) / 2, init,
                     u->is_root ? g_theme->ac_ink : g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 tx = r.x + 10 + 26 + 10, th = ulh(1) + ulh(0);
        gfx_str_role_fit(tx, ry + (UM_ROW_H - th) / 2, r.w - (tx - r.x) - 8, u->name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(tx, ry + (UM_ROW_H - th) / 2 + ulh(1), r.w - (tx - r.x) - 8, u->is_root ? "Administrator" : "Standard",
                         g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    /* Right: the chosen account. */
    selected = users_selected(w);
    if (!selected && count > 0) selected = list[0];
    gfx_str_role_fit(dpx, cr.y + UM_HDR_TOP, dpw, selected ? selected->name : "No account selected", g_theme->ink,
                     FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    if (selected)
        gfx_str_role(dpx, cr.y + UM_HDR_SUB_Y, selected->is_root ? "Administrator" : "Standard account", g_theme->tx3,
                     FONT_ROLE_UI, 0, FONT_W_REGULAR);

    if (selected) {
        if (selected->last_login_year)
            ksprintf(last_login, "%u-%s%u-%s%u %s%u:%s%u", (u32)selected->last_login_year,
                     selected->last_login_month < 10 ? "0" : "", (u32)selected->last_login_month,
                     selected->last_login_day < 10 ? "0" : "", (u32)selected->last_login_day,
                     selected->last_login_hour < 10 ? "0" : "", (u32)selected->last_login_hour,
                     selected->last_login_minute < 10 ? "0" : "", (u32)selected->last_login_minute);
        else kstrcpy(last_login, "Never recorded");

        i32 card_y = cr.y + UM_LIST_HDR + UM_INFO_Y;
        ui_group(rect_make(dpx, card_y, dpw, UM_INFO_H), body);
        const char *lbls[] = { "User id", "Role", "Home folder", "Last sign-in" };
        char uid_buf[12]; kutoa(selected->uid, uid_buf, 10);
        const char *vals[] = { uid_buf, selected->is_root ? "Administrator" : "Standard account", selected->home, last_login };
        for (int r = 0; r < 4; r++) {
            i32 ry2 = card_y + r * UM_INFO_ROW + 3;
            if (r) gfx_hline(dpx + 1, ry2 - 2, dpw - 2, tk_hair(body));
            i32 ty = ry2 + (UM_INFO_ROW - ulh(1)) / 2 - 2;
            gfx_str_role(dpx + 14, ty, lbls[r], g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            i32 lw = gfx_str_role_width(lbls[r], FONT_ROLE_UI, 1, FONT_W_REGULAR);
            i32 vw = gfx_str_role_width(vals[r], FONT_ROLE_UI, 1, FONT_W_REGULAR), room = dpw - 28 - lw - 14;
            if (vw > room) vw = room;
            gfx_str_role_fit(dpx + dpw - 14 - vw, ty, room, vals[r], g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }

        if (user_is_root()) {                          /* only an administrator can act on accounts */
        /* Create an account. */
        i32 form_base = cr.y + UM_LIST_HDR;
        ui_label(dpx + 2, form_base + UM_FORM_Y + 4, "New account");
        gfx_str_role_fit(dpx + 2, form_base + UM_FORM_SUB_Y, dpw, "Passwords need a mix of letters, numbers and symbols.",
                         g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        i32 inp_w = (dpw - 10) / 2;
        i32 inp_y  = form_base + UM_INPUT_Y;
        ufield(rect_make(dpx, inp_y, inp_w, UM_INPUT_H), w->um_input_name, "Username", w->um_field == 0);
        users_mask(w->um_input_pass, masked, sizeof(masked));
        ufield(rect_make(dpx + inp_w + 10, inp_y, inp_w, UM_INPUT_H), masked, "Password", w->um_field == 1);

        i32 btn_base = form_base + UM_BTN_Y;
        i32 btn_w    = (dpw - 8) / 3;
        rect_t b0 = rect_make(dpx, btn_base, btn_w, UM_BTN_H);
        rect_t b1 = rect_make(dpx + btn_w + 4, btn_base, btn_w, UM_BTN_H);
        rect_t b2 = rect_make(dpx + (btn_w + 4) * 2, btn_base, btn_w, UM_BTN_H);
        ui_button(b0, "Create", UI_BTN_PRIMARY, rect_contains(b0, mx, my) ? UI_HOVER : UI_NORMAL);
        ui_button(b1, selected->is_root ? "Make standard" : "Make administrator", UI_BTN_SECONDARY, rect_contains(b1, mx, my) ? UI_HOVER : UI_NORMAL);
        ui_button(b2, "Delete", UI_BTN_SECONDARY, rect_contains(b2, mx, my) ? UI_HOVER : UI_NORMAL);
        }
    }

    /* Status bar */
    i32 sb_y = cr.y + cr.h - UM_SB_H;
    gfx_rect(det_x, sb_y, det_w, UM_SB_H, body);
    gfx_hline(det_x, sb_y, det_w, g_theme->line);
    gfx_str_role_fit(dpx, sb_y + (UM_SB_H - ulh(0)) / 2, det_w - 28, w->users_status,
                     w->users_status_color ? w->users_status_color : g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

void app_users_key(window_t *w, char c){
    char *target = (w->um_field == 0) ? w->um_input_name : w->um_input_pass;
    u32 max = 31;
    if (c == '\t') { w->um_field = 1 - w->um_field; return; }
    if (c == '\n') {
        int rc;
        if (!user_is_root()) {
            users_set_status(w, "Root access is required to create accounts", COL_YELLOW);
            return;
        }
        rc = user_create(w->um_input_name, w->um_input_pass);
        if (rc == 0) {
            users_set_status(w, "User created successfully", COL_GREEN);
            w->um_input_name[0] = '\0';
            w->um_input_pass[0] = '\0';
        } else if (rc == -2) {
            users_set_status(w, "Password must include upper/lowercase letters and a number", COL_YELLOW);
        } else {
            users_set_status(w, "Unable to create user", COL_RED);
        }
        return;
    }
    if (c == '\b') {
        u32 len = (u32)kstrlen(target);
        if (len > 0) target[len - 1] = '\0';
        return;
    }
    if (c >= 32 && c < 127) {
        u32 len = (u32)kstrlen(target);
        if (len < max) { target[len] = c; target[len + 1] = '\0'; }
    }
}

void app_users_click(window_t *w, i32 x, i32 y){
    rect_t cr = wm_client_rect(w);
    user_t *list[24];
    const user_t *selected = users_selected(w);
    u32 count = users_collect(list, 24);
    i32 list_w = cr.w * 44 / 100;
    i32 det_x  = cr.x + list_w + 1;
    i32 det_w  = cr.w - list_w - 1;
    i32 dpx    = det_x + 14;
    i32 dpw    = det_w - 28;

    /* User list rows (mirror the scrolled layout from draw). */
    i32 um_pitch = UM_ROW_H + UM_ROW_GAP;
    for (u32 i = w->scroll; i < count; i++) {
        i32 ry = cr.y + UM_LIST_START + ((i32)i - (i32)w->scroll) * um_pitch;
        if (ry + UM_ROW_H > cr.y + cr.h) break;
        if (rect_contains(rect_make(cr.x + 8, ry, list_w - 16, UM_ROW_H), x, y)) {
            w->um_sel = list[i]->uid;
            return;
        }
    }

    /* Input fields */
    i32 inp_w  = (dpw - 10) / 2;
    i32 inp_y  = cr.y + UM_LIST_HDR + UM_INPUT_Y;
    if (rect_contains(rect_make(dpx, inp_y, inp_w, UM_INPUT_H), x, y))
        w->um_field = 0;
    if (rect_contains(rect_make(dpx + inp_w + 10, inp_y, inp_w, UM_INPUT_H), x, y))
        w->um_field = 1;

    /* Buttons */
    i32 btn_base = cr.y + UM_LIST_HDR + UM_BTN_Y;
    i32 btn_w    = (dpw - 8) / 3;

    if (rect_contains(rect_make(dpx, btn_base, btn_w, UM_BTN_H), x, y)) {
        app_users_key(w, '\n');
        return;
    }
    if (rect_contains(rect_make(dpx + btn_w + 4, btn_base, btn_w, UM_BTN_H), x, y)) {
        int rc;
        if (!selected || !user_is_root()) {
            users_set_status(w, "Root access is required to change roles", COL_YELLOW);
            return;
        }
        rc = user_set_admin(selected->name, selected->is_root ? false : true);
        if (rc == 0)
            users_set_status(w, selected->is_root ? "User demoted to standard" : "User promoted to administrator", COL_GREEN);
        else
            users_set_status(w, "Unable to change account role", COL_RED);
        return;
    }
    if (rect_contains(rect_make(dpx + (btn_w + 4)*2, btn_base, btn_w, UM_BTN_H), x, y)) {
        int rc;
        if (!selected || !user_is_root()) {
            users_set_status(w, "Root access is required to delete users", COL_YELLOW);
            return;
        }
        rc = user_delete(selected->name);
        if (rc == 0) {
            users_set_status(w, "User deleted", COL_GREEN);
            w->um_sel = user_current_uid();
        } else {
            users_set_status(w, "Unable to delete selected user", COL_RED);
        }
    }
}
