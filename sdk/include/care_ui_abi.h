#ifndef CARE_UI_ABI_H
#define CARE_UI_ABI_H
/* CareOS native ABI v1 additions: notifications, dialogs, screenshots, sound.
 * Shared verbatim by the SDK (sdk/include/care.h) and the kernel
 * (kernel/syscall_ui.c). Only fixed-size char arrays and 32-bit ints. */

/* Syscall numbers (INT 0x80, rax = number, rbx/rcx/rdx = arguments). */
#define CARE_SYS_NOTIFY         32  /* (const care_notify_t *)      -> id > 0, or -errno      */
#define CARE_SYS_NOTIFY_RESULT  33  /* (id)  -> -1 pending, 0/1 action pressed, 2 dismissed   */
#define CARE_SYS_NOTIFY_CANCEL  34  /* (id)  -> 0 ok, -2 unknown                              */
#define CARE_SYS_NOTIFY_DND     35  /* ()    -> 1 if Do Not Disturb is on (read-only for apps) */
#define CARE_SYS_DIALOG         36  /* (const care_dialog_t *, char *out, size) -> 1 accepted, 0 cancelled, -errno */
#define CARE_SYS_SCREENSHOT     37  /* (mode, char *path_out, size) -> 0 ok, -errno           */
#define CARE_SYS_MIXER          38  /* (op, a, b) see CARE_MIX_*                              */

typedef struct {
    char     title[48];
    char     body[160];
    char     action0[20];        /* optional buttons ("" = none) */
    char     action1[20];
    unsigned delay_ms;           /* > 0: schedule as a reminder */
    unsigned snooze_ms;          /* > 0: snoozable reminder (button 0 = Snooze) */
} care_notify_t;

enum { CARE_DLG_MESSAGE = 0, CARE_DLG_CONFIRM, CARE_DLG_PROMPT, CARE_DLG_OPEN, CARE_DLG_SAVE };
typedef struct {
    unsigned kind;
    char     title[48];
    char     message[200];
    char     initial[128];       /* prompt default text / save default name / start folder for open */
    char     yes[16];            /* confirm button labels ("" = Yes / No) */
    char     no[16];
} care_dialog_t;

enum { CARE_SHOT_FULL = 0, CARE_SHOT_FOCUSED_WINDOW = 1 };

/* Sound: an app controls only the stream it opened itself. */
enum {
    CARE_MIX_OPEN = 0,           /* (name ptr or 0)   -> stream id                      */
    CARE_MIX_CLOSE,              /* (id)                                                */
    CARE_MIX_SET_VOLUME,         /* (id, pct)                                           */
    CARE_MIX_GET_VOLUME,         /* (id)              -> pct                            */
    CARE_MIX_SET_MUTE,           /* (id, 0/1)                                           */
    CARE_MIX_GET_GAIN,           /* (id)              -> 0..256 effective gain (master included) */
    CARE_MIX_GET_MASTER          /* ()                -> pct, or -(pct+1000) when muted */
};
#endif
