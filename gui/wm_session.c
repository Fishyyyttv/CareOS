/* gui/wm_session.c -- Flows that remember: the session and saved Flow layouts.
 *
 * ~/.session lists every open window: app, Flow, floating rectangle, filled /
 * snapped / minimized / focused, title and what it had open (gui/flowsave.h,
 * version 2). Windows are written bottom of the stack first, so reopening them
 * in file order rebuilds the stacking. It is written when the Flow changes,
 * before a lock, log-out, restart or shut-down, and a few seconds after windows
 * move (gui.c). At sign-in the windows reopen through the normal wm_open path in
 * their Flows, snapped windows snap again to the zone on this screen, filled
 * ones fill. A missing or damaged file just means an empty session; an app that
 * is not installed any more is skipped.
 *
 * ~/.layouts keeps Flow layouts the user saved, by Flow name: "Save layout" in
 * the Flow menu or Home records the Flow's windows; "Restore layout" puts the
 * open ones back in place and opens the missing ones. Windows that are not in
 * the layout are left alone. Per user, like every other file here. */
#include "kernel.h"
#include "gui.h"
#include "canvas.h"
#include "careshell.h"
#include "flowsave.h"
#include "snapmath.h"
#include "damage.h"
void wm_maximize(window_t *w);                                   /* gui/wm.c */

static bool session_app_ok(app_id_t a) {
    return a > APP_NONE && a <= APP_CALENDAR && a != APP_SCRIPT && a != APP_DOOM;
}

bool app_editor_open_path(window_t *w, const char *path);        /* apps/app_editor.c */
bool app_files_open_dir(window_t *w, const char *path);          /* apps/app_files.c  */
void app_photos_doc(window_t *w, char *out, u32 cap);            /* apps/app_photos.c */
bool app_photos_load(window_t *w, const char *path);

/* What the window has open, so the session can put it back: the folder for
 * Files, the picture for Photos, the file for the editor. "" for the rest. */
static void session_doc(window_t *w, char *out, u32 cap) {
    out[0] = 0;
    if (w->app == APP_FILES && w->fm_dir) { vfs_get_path(w->fm_dir, out, cap); if (!out[0]) kstrcpy(out, "/"); }
    else if (w->app == APP_EDITOR) { kstrncpy(out, w->editor_path, cap - 1); out[cap - 1] = 0; }
    else if (w->app == APP_PHOTOS) app_photos_doc(w, out, cap);
    for (const char *c = out; *c; c++) if ((unsigned char)*c < 32) { out[0] = 0; break; }   /* keep the file one line each */
}

static void session_doc_open(window_t *w, const char *doc) {
    if (!doc[0]) return;                             /* a folder or file that has gone is simply not reopened */
    if (w->app == APP_FILES) app_files_open_dir(w, doc);
    else if (w->app == APP_EDITOR) app_editor_open_path(w, doc);
    else if (w->app == APP_PHOTOS) app_photos_load(w, doc);
}

static bool saveable(const window_t *w) {
    return w && w->active && session_app_ok(w->app) && (w->desktop != 0xFF || w->pinned) && w->anim_kind != WM_ANIM_CLOSE;
}

/* The saveable windows (of one Flow, or all with flow < 0), bottom of the stack first. */
static u32 stack_order(window_t **out, int flow) {
    u32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!saveable(w) || (flow >= 0 && w->desktop != (u32)flow)) continue;
        out[n++] = w;
    }
    for (u32 a = 1; a < n; a++)
        for (u32 b = a; b > 0 && out[b]->z_order < out[b - 1]->z_order; b--) {
            window_t *t = out[b]; out[b] = out[b - 1]; out[b - 1] = t;
        }
    return n;
}

/* The window as a record: its floating rectangle and how it is placed. */
static void to_record(window_t *w, fsv_win_t *r) {
    kmemset(r, 0, sizeof *r);
    bool full = w->fullscreen, max = full ? w->fs_max : w->maximized;        /* full screen is not kept, but what was before it is */
    u8 snap = full ? w->fs_snap : w->snap;
    rect_t g = (w->maximized || w->snap) ? w->restore_rect
             : (w->animating && w->anim_kind == WM_ANIM_NONE ? w->target_rect : w->rect);
    if (w->anim_kind == WM_ANIM_MINIMIZE || w->anim_kind == WM_ANIM_RESTORE || w->anim_kind == WM_ANIM_OPEN)
        if (!w->maximized && !w->snap) g = w->target_rect;
    u32 flow = w->pinned ? g_current_desktop : w->desktop;
    r->app = (u16)w->app; r->flow = (u8)flow;
    r->x = g.x; r->y = g.y; r->w = g.w; r->h = g.h;
    r->flags = (u8)((w->minimized || w->anim_kind == WM_ANIM_MINIMIZE ? FSV_MIN : 0) |
                    (max ? FSV_MAX : 0) | (w->focused ? FSV_FOCUS : 0));
    r->snap = max ? 0 : snap;
    kstrncpy(r->title, w->title, sizeof r->title - 1);
    session_doc(w, r->doc, sizeof r->doc);
}

/* Floating rectangle on this screen: the size it had, kept on screen. */
static rect_t fit_rect(app_id_t app, i32 x, i32 y, i32 w, i32 h) {
    rect_t room = shell_free();
    i32 sw = room.w, uh = room.h;
    i32 mnw, mnh; app_min_size(app, &mnw, &mnh);
    if (w < mnw) w = mnw;
    if (h < mnh) h = mnh;
    if (w > sw) w = sw;
    if (h > uh) h = uh;
    if (canvas_on()) return rect_make(x, y, w, h);      /* the canvas goes on past the screen */
    if (x + w > sw) x = sw - w;
    if (y + h > uh) y = uh - h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    return rect_make(x, y, w, h);
}

/* Puts a window where the record says. animate: glide there (an open window
 * being rearranged); otherwise it is there at once (a window just reopened). */
static void apply_record(window_t *w, const fsv_win_t *r, bool animate) {
    rect_t g = fit_rect(w->app, r->x, r->y, r->w, r->h);
    if (w->fullscreen) wm_set_fullscreen(w, false);
    w->maximized = false;
    w->snap = 0;
    w->restore_rect = g;
    w->target_rect = g;
    if (animate && w->anim_kind == WM_ANIM_NONE && !w->minimized) { w->animating = true; w->anim_start_tick = timer_ms(); }
    else if (w->anim_kind == WM_ANIM_NONE) { w->rect = g; w->animating = false; }
    if (r->snap > SNAP_NONE && r->snap < SNAP_FULL) wm_snap_window(w, r->snap, animate);
    if (r->flags & FSV_MAX) wm_maximize(w);
}

/* Changes whenever something the session file records changes. */
u32 wm_session_signature(void) {
    u32 k = 2166136261u ^ g_current_desktop;
    window_t *list[MAX_WINDOWS];
    u32 n = stack_order(list, -1);
    for (u32 i = 0; i < n; i++) {
        fsv_win_t r; to_record(list[i], &r);
        u32 parts[9] = { r.app, r.flow, (u32)r.x, (u32)r.y, (u32)r.w, (u32)r.h, r.flags, r.snap, i };
        for (u32 p = 0; p < 9; p++) k = (k ^ parts[p]) * 16777619u;
        for (const char *c = r.doc; *c; c++) k = (k ^ (u8)*c) * 16777619u;
    }
    if (!canvas_moving()) for (u32 f = 0; f < wm_desktop_count(); f++) {
        i32 x, y; u32 z;
        if (canvas_view_get(f, &x, &y, &z)) { k = (k ^ (u32)x) * 16777619u; k = (k ^ (u32)y) * 16777619u; k = (k ^ z) * 16777619u; }
    }
    return k;
}

void wm_session_save(void) {
    fs_node_t *f = carehub_home_file(".session", true);
    if (!f) return;                                   /* guests without a home keep nothing */
    static fsv_session_t s;
    static char buf[FSV_SESSION_CAP];
    kmemset(&s, 0, sizeof s);
    s.cur = g_current_desktop;
    for (u32 f = 0; f < wm_desktop_count() && f < FSV_FLOWS; f++) s.view[f].set = canvas_view_get(f, &s.view[f].x, &s.view[f].y, &s.view[f].zoom);
    window_t *list[MAX_WINDOWS];
    u32 n = stack_order(list, -1);
    for (u32 i = 0; i < n && s.n < FSV_WIN_MAX; i++) to_record(list[i], &s.win[s.n++]);
    u32 len = fsv_session_format(&s, buf, sizeof buf);
    if (len) vfs_write(f, buf, len);
}

static u32 reopen(void) {
    fs_node_t *f = carehub_home_file(".session", false);
    if (!f || !f->size || f->size >= FSV_SESSION_CAP) return 0;
    static fsv_session_t s;
    if (!fsv_session_parse(&s, vfs_file_str(f), f->size)) return 0;
    u32 count = wm_desktop_count(), opened = 0;
    for (u32 f = 0; f < count && f < FSV_FLOWS; f++) if (s.view[f].set) canvas_view_set(f, s.view[f].x, s.view[f].y, s.view[f].zoom);
    window_t *focus_in[64] = { 0 };
    for (u32 i = 0; i < s.n && opened < MAX_WINDOWS; i++) {
        const fsv_win_t *r = &s.win[i];
        if (!session_app_ok((app_id_t)r->app) || r->flow >= count) continue;   /* gone, or its Flow is */
        g_current_desktop = r->flow;
        app_id_t app = (app_id_t)r->app;
        window_t *win = wm_app_multi(app) ? wm_open_new(app, r->title[0] ? r->title : "Window", r->x, r->y, r->w, r->h)
                                          : wm_open(app, r->title[0] ? r->title : "Window", r->x, r->y, r->w, r->h);
        if (!win || win->desktop != r->flow) continue;
        win->animating = false; win->anim_kind = WM_ANIM_NONE; win->opacity = 255;   /* no 20 windows opening at once */
        win->focused = false;
        session_doc_open(win, r->doc);
        apply_record(win, r, false);
        if (r->flags & FSV_MIN) win->minimized = true;
        else if ((r->flags & FSV_FOCUS) && r->flow < 64) focus_in[r->flow] = win;
        opened++;
    }
    g_current_desktop = s.cur < count ? s.cur : 0;
    wm_switch_desktop(g_current_desktop);                /* focus the top window of the Flow in front */
    window_t *fw = focus_in[g_current_desktop];
    if (fw && fw->active) wm_focus(fw);                  /* the one that had focus, even if not on top */
    return opened;
}

/* Reopens last time's windows, every Flow as it was left. Returns how many came back. */
u32 wm_session_restore(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) { window_t *w = wm_get_window(i); if (w && w->active) return 0; }   /* a lock, not a sign-in */
    canvas_views_clear();
    u32 n = reopen(); i32 x, y; u32 z;
    bool left = canvas_view_get(g_current_desktop, &x, &y, &z);
    canvas_flow_enter(g_current_desktop);
    if (!left) canvas_reveal(wm_focused());              /* a session from before views were kept */
    return n;
}

/* ---- Saved Flow layouts (~/.layouts) ------------------------------------------ */
static fsv_layouts_t s_lay;
static char s_lay_user[40];
static bool s_lay_loaded;

static void layouts_sync(void) {
    const char *u = user_current_name();
    if (!u) u = "";
    if (s_lay_loaded && !kstrncmp(s_lay_user, u, sizeof s_lay_user)) return;
    kmemset(&s_lay, 0, sizeof s_lay);
    kstrncpy(s_lay_user, u, sizeof s_lay_user - 1);
    s_lay_user[sizeof s_lay_user - 1] = 0;
    s_lay_loaded = true;
    fs_node_t *f = carehub_home_file(".layouts", false);
    if (f && f->size && f->size < FSV_LAYOUTS_CAP) fsv_layouts_parse(&s_lay, vfs_file_str(f), f->size);
}

static bool layouts_write(void) {
    fs_node_t *f = carehub_home_file(".layouts", true);
    if (!f) return false;
    static char buf[FSV_LAYOUTS_CAP];
    u32 n = fsv_layouts_format(&s_lay, buf, sizeof buf);
    return n && vfs_write(f, buf, n) >= 0;
}

bool wm_flow_layout_exists(u32 d) {
    if (d >= wm_desktop_count()) return false;
    layouts_sync();
    fsv_layout_t *l = fsv_layout_find(&s_lay, wm_desktop_name(d));
    return l && l->n;
}

bool wm_flow_layout_save(u32 d) {
    if (d >= wm_desktop_count()) return false;
    layouts_sync();
    window_t *list[MAX_WINDOWS];
    u32 n = stack_order(list, (int)d);
    if (!n) return false;                             /* nothing to remember */
    if (n > FSV_LAYOUT_WIN) {                         /* the most recently used ones */
        for (u32 i = 0; i < FSV_LAYOUT_WIN; i++) list[i] = list[n - FSV_LAYOUT_WIN + i];
        n = FSV_LAYOUT_WIN;
    }
    fsv_layout_t *l = fsv_layout_put(&s_lay, wm_desktop_name(d));
    if (!l) return false;
    for (u32 i = 0; i < n; i++) { to_record(list[i], &l->win[l->n]); l->win[l->n].flow = 0; l->n++; }
    return layouts_write();
}

u32 wm_flow_layout_restore(u32 d) {
    if (d >= wm_desktop_count()) return 0;
    layouts_sync();
    fsv_layout_t *l = fsv_layout_find(&s_lay, wm_desktop_name(d));
    if (!l || !l->n) return 0;
    if (d != g_current_desktop) wm_switch_desktop(d);
    /* What this Flow has open now. */
    window_t *have[MAX_WINDOWS]; u16 apps[MAX_WINDOWS];
    static char docs[MAX_WINDOWS][FSV_DOC_MAX];
    const char *docp[MAX_WINDOWS];
    u32 nh = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!saveable(w) || w->desktop != d) continue;
        have[nh] = w; apps[nh] = (u16)w->app;
        session_doc(w, docs[nh], FSV_DOC_MAX); docp[nh] = docs[nh];
        nh++;
    }
    int assign[FSV_LAYOUT_WIN];
    fsv_match(l, apps, docp, nh, assign);
    u32 placed = 0;
    window_t *order[FSV_LAYOUT_WIN] = { 0 };
    for (u32 i = 0; i < l->n; i++) {
        const fsv_win_t *r = &l->win[i];
        app_id_t app = (app_id_t)r->app;
        if (!session_app_ok(app)) continue;           /* not installed any more */
        window_t *w = NULL;
        if (assign[i] >= 0) {
            w = have[assign[i]];
            if (w->minimized && !(r->flags & FSV_MIN)) { w->minimized = false; w->opacity = 255; }
            apply_record(w, r, true);
            if ((r->flags & FSV_MIN) && !w->minimized) wm_minimize(w);
        } else {
            /* A second Files or Terminal when the layout has two; a single-window
             * app that is open in another Flow comes over here. */
            window_t *open = wm_find_app(app);
            bool multi = wm_app_multi(app);
            if (open && !multi) {                     /* one window only, and the layout already placed it */
                bool dup = false;
                for (u32 k = 0; k < i; k++) if (order[k] == open) dup = true;
                if (dup) continue;
            }
            w = multi ? wm_open_new(app, r->title[0] ? r->title : "Window", r->x, r->y, r->w, r->h)
                      : wm_open(app, r->title[0] ? r->title : "Window", r->x, r->y, r->w, r->h);
            if (!w || w->desktop != d) continue;
            w->animating = false; w->anim_kind = WM_ANIM_NONE; w->opacity = 255; w->minimized = false;
            session_doc_open(w, r->doc);
            apply_record(w, r, false);
            if (r->flags & FSV_MIN) w->minimized = true;
        }
        order[i] = w;
        placed++;
    }
    /* Stack them as saved, bottom first: the last one shown ends up in front, focused. */
    for (u32 i = 0; i < l->n; i++) if (order[i] && !order[i]->minimized) wm_focus(order[i]);
    if (placed) canvas_reveal(wm_focused());
    gui_damage_full();
    return placed;
}

void wm_flow_layout_renamed(const char *from, const char *to) {
    layouts_sync();
    if (fsv_layout_rename(&s_lay, from, to)) layouts_write();
}

/* The Flow menu and Home: do it and say what happened. */
void wm_flow_layout_cmd(u32 d, bool save) {
    if (d >= wm_desktop_count()) return;
    char msg[96];
    const char *name = wm_desktop_name(d);
    if (save) {
        window_t *list[MAX_WINDOWS];
        u32 n = stack_order(list, (int)d);
        if (!n) ksprintf(msg, "%s has no windows to remember yet.", name);
        else if (!wm_flow_layout_save(d)) ksprintf(msg, "The layout could not be saved (no home folder).");
        else ksprintf(msg, "Saved: %u window%s, where they are now.", n > FSV_LAYOUT_WIN ? FSV_LAYOUT_WIN : n, n == 1 ? "" : "s");
    } else {
        u32 n = wm_flow_layout_restore(d);
        if (!wm_flow_layout_exists(d)) ksprintf(msg, "%s has no saved layout.", name);
        else ksprintf(msg, "%u window%s back in place.", n, n == 1 ? "" : "s");
    }
    notify_push(name, msg, COL_ACCENT);
}
