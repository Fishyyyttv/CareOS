/* CareOS kernel/syscall_ui.c -- syscalls 32..38: notifications, dialogs,
 * screenshots and per-app sound for native programs (sdk/include/care_ui_abi.h).
 *
 * Dispatched from syscall_handler() for numbers outside the core table. Every
 * user pointer goes through copy_from_user/copy_to_user. Dialogs are modal and
 * run in the calling program's task; the time spent in them is credited back so
 * native_run's 5 s budget is not eaten by a human thinking. */
#include "kernel.h"
#include "gui.h"
#include "shellext.h"
#include "mixer.h"
#include "../sdk/include/care_ui_abi.h"

#define E_PERM   1
#define E_NOENT  2
#define E_NOMEM 12
#define E_FAULT 14
#define E_INVAL 22
#define E_NOSPC 28

#define NOTIFY_PER_RUN 16

static u8 s_posted[MAX_TASKS + 1];
static u16 s_stream_owner[MIXER_MAX_STREAMS];  /* task id + 1; 0 = none */

static u32 tid_now(void) { task_t *t = task_current(); return t ? t->id : 0; }
static void app_name(char out[20]) {
    task_t *t = task_current();
    u32 i = 0;
    if (t) for (; t->name[i] && i < 19; i++) out[i] = t->name[i];
    if (!i) { kstrcpy(out, "App"); return; }
    out[i] = '\0';
}

/* Called by native_run after a program exits. */
void syscall_ui_cleanup(int tid) {
    if (tid >= 0 && tid <= MAX_TASKS) s_posted[tid] = 0;
    for (int i = 0; i < MIXER_MAX_STREAMS; i++)
        if (s_stream_owner[i] == (u16)(tid + 1)) { mixer_stream_close(i); s_stream_owner[i] = 0; }
}

static void clamp_str(char *s, u32 max) { s[max - 1] = '\0'; }

static i64 do_notify(u64 up) {
    care_notify_t k;
    if (copy_from_user(&k, (const void *)up, sizeof k) < 0) return -E_FAULT;
    clamp_str(k.title, sizeof k.title); clamp_str(k.body, sizeof k.body);
    clamp_str(k.action0, sizeof k.action0); clamp_str(k.action1, sizeof k.action1);
    u32 tid = tid_now();
    if (tid > MAX_TASKS) return -E_INVAL;
    if (s_posted[tid] >= NOTIFY_PER_RUN) return -E_NOSPC;     /* no flooding from one run */
    if (k.delay_ms > 7u * 24u * 3600u * 1000u) return -E_INVAL;
    char name[20];
    app_name(name);
    notify_spec_t sp;
    kmemset(&sp, 0, sizeof sp);
    sp.app_name = name; sp.title = k.title; sp.body = k.body;
    sp.action0 = k.action0[0] ? k.action0 : NULL;
    sp.action1 = k.action1[0] ? k.action1 : NULL;
    sp.delay_ms = k.delay_ms; sp.snooze_ms = k.snooze_ms;
    u32 id = notify_post(&sp);
    if (!id) return -E_NOMEM;
    s_posted[tid]++;
    return (i64)id;
}

static i64 do_dialog(u64 up, u64 outp, u64 cap) {
    care_dialog_t d;
    if (copy_from_user(&d, (const void *)up, sizeof d) < 0) return -E_FAULT;
    clamp_str(d.title, sizeof d.title); clamp_str(d.message, sizeof d.message);
    clamp_str(d.initial, sizeof d.initial); clamp_str(d.yes, sizeof d.yes); clamp_str(d.no, sizeof d.no);
    char out[FS_PATH_MAX];
    out[0] = '\0';
    i64 r = 0;
    switch (d.kind) {
    case CARE_DLG_MESSAGE: dialog_message(d.title, d.message); return 1;
    case CARE_DLG_CONFIRM: return dialog_confirm(d.title, d.message, d.yes, d.no) == DLG_YES ? 1 : 0;
    case CARE_DLG_PROMPT:  r = dialog_prompt(d.title, d.message, d.initial, out, sizeof out) ? 1 : 0; break;
    case CARE_DLG_OPEN:    r = dialog_file_open(d.title, d.initial, out, sizeof out) ? 1 : 0; break;
    case CARE_DLG_SAVE:    r = dialog_file_save(d.title, NULL, d.initial, out, sizeof out) ? 1 : 0; break;
    default: return -E_INVAL;
    }
    if (r && outp && cap) {
        u32 n = (u32)kstrlen(out) + 1;
        if (n > cap) n = (u32)cap;
        if (copy_to_user((void *)outp, out, n) < 0) return -E_FAULT;
        char z = '\0';
        if (n == cap) copy_to_user((char *)outp + n - 1, &z, 1);
    }
    return r;
}

static i64 do_screenshot(u64 mode, u64 outp, u64 cap) {
    char path[160];
    bool ok;
    if (mode == CARE_SHOT_FULL) ok = screenshot_save_rect(NULL, path, sizeof path);
    else if (mode == CARE_SHOT_FOCUSED_WINDOW) {
        window_t *w = wm_focused();
        if (!w) return -E_NOENT;
        ok = screenshot_save_window(w, path, sizeof path);
    } else return -E_INVAL;
    if (!ok) return -E_NOMEM;
    if (outp && cap) {
        u32 n = (u32)kstrlen(path) + 1;
        if (n > cap) n = (u32)cap;
        if (copy_to_user((void *)outp, path, n) < 0) return -E_FAULT;
    }
    return 0;
}

static bool owns(int id) {
    return id > MIXER_SYSTEM_STREAM && id < MIXER_MAX_STREAMS && s_stream_owner[id] == (u16)(tid_now() + 1);
}

static i64 do_mixer(u64 op, u64 a, u64 b) {
    switch (op) {
    case CARE_MIX_OPEN: {
        char nm[MIXER_NAME_MAX];
        if (a) {
            u32 i = 0;
            for (; i < MIXER_NAME_MAX - 1; i++) {
                char c;
                if (copy_from_user(&c, (const char *)a + i, 1) < 0) return -E_FAULT;
                nm[i] = c;
                if (!c) break;
            }
            nm[i] = '\0';
        } else {
            char n20[20];
            app_name(n20);
            kstrcpy(nm, n20);
        }
        int id = mixer_stream_open(nm);
        if (id <= MIXER_SYSTEM_STREAM) return -E_NOMEM;
        if (!s_stream_owner[id]) s_stream_owner[id] = (u16)(tid_now() + 1);
        return owns(id) ? id : -E_PERM;
    }
    case CARE_MIX_CLOSE:
        if (!owns((int)a)) return -E_PERM;
        mixer_stream_close((int)a); s_stream_owner[(int)a] = 0;
        return 0;
    case CARE_MIX_SET_VOLUME: if (!owns((int)a)) return -E_PERM; mixer_stream_set_volume((int)a, (int)b); return 0;
    case CARE_MIX_SET_MUTE:   if (!owns((int)a)) return -E_PERM; mixer_stream_set_muted((int)a, b != 0); return 0;
    case CARE_MIX_GET_VOLUME: {
        mixer_stream_info_t si;
        if (!owns((int)a) || !mixer_stream_get((int)a, &si)) return -E_PERM;
        return si.volume;
    }
    case CARE_MIX_GET_GAIN:   if (!owns((int)a)) return -E_PERM; return mixer_stream_gain((int)a);
    case CARE_MIX_GET_MASTER: return mixer_master_muted() ? -(1000 + mixer_master_volume()) : mixer_master_volume();
    default: return -E_INVAL;
    }
}

i64 syscall_ext(u64 nr, u64 a, u64 b, u64 c) {
    switch (nr) {
    case CARE_SYS_NOTIFY:        return do_notify(a);
    case CARE_SYS_NOTIFY_RESULT: return notify_result((u32)a);
    case CARE_SYS_NOTIFY_CANCEL: return notify_cancel((u32)a) ? 0 : -E_NOENT;
    case CARE_SYS_NOTIFY_DND:    return notify_dnd() ? 1 : 0;
    case CARE_SYS_DIALOG:        return do_dialog(a, b, c);
    case CARE_SYS_SCREENSHOT:    return do_screenshot(a, b, c);
    case CARE_SYS_MIXER:         return do_mixer(a, b, c);
    default:                     return -E_INVAL;
    }
}
