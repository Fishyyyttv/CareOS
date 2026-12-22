/* CareOS gui/shellext.h -- shell services added by the notify/screenshot/mixer
 * work: notification publishing + reminders, standard dialogs, screenshots and
 * the Sound popover. Kernel-side C API; native programs reach the same services
 * through the syscalls in kernel/syscall_ui.c (see sdk/include/care.h). */
#ifndef CAREOS_SHELLEXT_H
#define CAREOS_SHELLEXT_H
#include "gui.h"

/* ---- Notifications (gui/notify.c) -------------------------------------------- */
typedef struct {
    app_id_t    app;          /* built-in app id, or APP_NONE */
    const char *app_name;     /* third-party sender name (<= 19 chars); NULL = use `app` */
    const char *title;
    const char *body;
    const char *action0;      /* up to two action buttons; NULL = none */
    const char *action1;
    void      (*on_action)(u32 which);   /* optional, GUI-side callers only */
    u32         delay_ms;     /* > 0: schedule (reminder) instead of showing now */
    u32         snooze_ms;    /* > 0: makes it a snoozable reminder (action 0 = Snooze) */
} notify_spec_t;

#define NOTIFY_RES_PENDING   (-1)   /* still showing / scheduled / unknown id */
#define NOTIFY_RES_DISMISSED   2    /* closed without pressing an action */
/* 0 and 1 mean action button 0 / 1 was pressed. */

u32  notify_post(const notify_spec_t *sp);                 /* handle > 0, or 0 if table full */
u32  notify_post_at(const notify_spec_t *sp, u32 hour, u32 minute);   /* reminder at HH:MM local */
bool notify_cancel(u32 id);                                /* scheduled or showing */
int  notify_result(u32 id);                                /* what the user did, see above */
u32  notify_scheduled_count(void);

/* ---- Standard dialogs (gui/dialog.c) ------------------------------------------- */
/* Modal: each call runs its own small event loop on top of the current screen and
 * returns when the user answers. Callable from the GUI task and (via the syscall
 * layer) from native programs. Esc cancels. */
typedef enum { DLG_OK = 1, DLG_CANCEL = 0, DLG_YES = 1, DLG_NO = 2 } dialog_result_t;
void dialog_message(const char *title, const char *msg);                 /* OK button */
int  dialog_confirm(const char *title, const char *msg, const char *yes, const char *no);
                                                                         /* DLG_YES / DLG_NO */
int  dialog_choice(const char *title, const char *msg, const char *a, const char *b, const char *c, u32 primary);
int  dialog_choice_warn(const char *title, const char *msg, const char *a, const char *b, u32 primary);
bool dialog_prompt(const char *title, const char *msg, const char *initial,
                   char *out, u32 cap);                                  /* false = cancelled */
bool dialog_password(const char *title, const char *msg, const char *yes, char *out, u32 cap);     /* shows stars */
/* File picker. start_dir NULL = the user's home. Writes the chosen absolute path to
 * out. `save` shows a name field and returns the typed name inside the folder. */
bool dialog_file_open(const char *title, const char *start_dir, char *out, u32 cap);
bool dialog_file_save(const char *title, const char *start_dir, const char *default_name,
                      char *out, u32 cap);
u32  dialog_wait_ms_total(void);   /* ms spent inside dialogs (native_run credits it) */

/* ---- Screenshots (gui/screenshot.c) ---------------------------------------------- */
typedef enum { SHOT_FULL = 0, SHOT_REGION, SHOT_WINDOW } shot_mode_t;
/* Immediate capture of the composed screen (no cursor) to <home>/Pictures. rect NULL =
 * whole screen. Writes the saved absolute path into path_out (may be NULL). */
bool screenshot_save_rect(const rect_t *rect, char *path_out, u32 cap);
bool screenshot_save_window(const window_t *w, char *path_out, u32 cap);
void screenshot_request(shot_mode_t mode);   /* interactive: region drag / window click / full next frame */
bool screenshot_busy(void);                  /* overlay active: it owns the mouse */
void screenshot_record_toggle(void);         /* frame-sequence recording on/off */
bool screenshot_recording(void);

/* Internal pieces of gui/screenshot.c driven by shell_ext_* */
bool screenshot_handle_mouse(mouse_t *m);
void screenshot_draw(const mouse_t *m);
void screenshot_post_frame(void);
bool screenshot_active(void);                /* overlay up, capture pending or recording */
bool screenshot_capture_pending(void);
void screenshot_cancel(void);

/* ---- Hooks called from gui_run (gui/shellext.c) ----------------------------------- */
bool shell_ext_handle_key(char c);           /* hotkeys; true = consumed */
bool shell_ext_handle_mouse(mouse_t *m);     /* region/window overlay, Sound popover */
void shell_ext_draw(const mouse_t *m);       /* overlays, popover, recording badge */
void shell_ext_post_frame(void);             /* take pending captures after the frame is composed */
bool shell_ext_active(void);                 /* keep redrawing: overlay / recording / popover open */
#endif
