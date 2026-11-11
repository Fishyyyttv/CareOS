/* gui/pip/pip_actions.h -- Pip's extension/action API (pure, host-tested).
 *
 * Apps register named actions ("notes.create") with a one-line description,
 * an argument schema and the permission they need. Pip never reaches an app
 * any other way: every call goes through pip_action_invoke(), which
 *   1. looks the action up by name (unknown -> refused),
 *   2. checks the action's permission bits against what the user granted Pip
 *      (PIP_PERM_NEVER bits can never be granted: delete, power, shell, net),
 *   3. validates required arguments against the schema,
 *   4. holds consequential actions until the user confirms,
 *   5. writes every outcome (ok / denied / declined / error ...) to the audit log.
 * Pip has no other path to the OS, so a missing grant means "cannot".
 *
 * Schema syntax: "name:type[!],name:type[!]"  ('!' = required; types are
 * informational: str, int, path). Args syntax: "name=value; name=value".
 */
#ifndef CAREOS_PIP_ACTIONS_H
#define CAREOS_PIP_ACTIONS_H
#include "pure.h"

#define PIP_PERM_READ_SYSTEM  0x01u   /* time, memory, window list, crash reports */
#define PIP_PERM_OPEN_APPS    0x02u   /* open / focus app windows */
#define PIP_PERM_READ_FILES   0x04u   /* list / read the user's files */
#define PIP_PERM_WRITE_FILES  0x08u   /* create or modify files in the user's home */
#define PIP_PERM_SETTINGS     0x10u   /* theme, Do Not Disturb, ... */
#define PIP_PERM_SESSION      0x20u   /* lock screen, close windows */
#define PIP_PERM_DELETE       0x40u   /* removing files           -- NEVER grantable */
#define PIP_PERM_POWER        0x80u   /* shutdown / restart       -- NEVER grantable */
#define PIP_PERM_SHELL        0x100u  /* arbitrary commands       -- NEVER grantable */
#define PIP_PERM_NETWORK      0x200u  /* outbound network access  -- NEVER grantable */
#define PIP_PERM_NEVER   (PIP_PERM_DELETE | PIP_PERM_POWER | PIP_PERM_SHELL | PIP_PERM_NETWORK)
#define PIP_PERM_DEFAULT (PIP_PERM_READ_SYSTEM | PIP_PERM_OPEN_APPS | PIP_PERM_READ_FILES | \
                          PIP_PERM_WRITE_FILES | PIP_PERM_SETTINGS | PIP_PERM_SESSION)
/* Permissions that always require an explicit yes before the action runs. */
#define PIP_PERM_CONSEQUENTIAL (PIP_PERM_WRITE_FILES | PIP_PERM_SESSION | PIP_PERM_NEVER)

#define PIP_ACT_MAX      40
#define PIP_ACT_NAME     32
#define PIP_ACT_ARGS     160
#define PIP_ACT_OUT      256
#define PIP_AUDIT_MAX    48

typedef bool (*pip_action_fn)(const char *args, char *out, u32 cap);

typedef struct {
    char          name[PIP_ACT_NAME];
    const char   *desc;          /* must outlive the registration (string literal) */
    const char   *schema;        /* "title:str!,text:str" or "" */
    u32           perm;          /* PIP_PERM_* bits needed */
    bool          confirm;       /* force a confirmation even when perm alone would not */
    pip_action_fn fn;
} pip_action_t;

typedef enum {
    PIP_AR_OK = 0, PIP_AR_UNKNOWN, PIP_AR_DENIED, PIP_AR_BADARGS, PIP_AR_NEEDS_CONFIRM,
    PIP_AR_DECLINED, PIP_AR_FAILED, PIP_AR_BUSY
} pip_ar_t;

typedef struct {
    u32  seq;
    u32  ms;
    char name[PIP_ACT_NAME];
    char args[48];
    u32  perm;
    u8   result;                 /* pip_ar_t */
} pip_audit_t;

/* Host hooks: a millisecond clock and an optional sink that receives every audit
 * line (the kernel appends it to a file). Either may be NULL. */
void pip_actions_init(u32 (*now_ms)(void), void (*sink)(const char *line));
void pip_actions_reset(void);                       /* drop registrations + log (tests) */

bool pip_register_action(const char *name, const char *desc, const char *schema,
                         u32 perm, bool confirm, pip_action_fn fn);
bool pip_unregister_action(const char *name);
u32  pip_action_count(void);
const pip_action_t *pip_action_at(u32 i);
const pip_action_t *pip_action_find(const char *name);

u32  pip_grants(void);
void pip_set_grants(u32 mask);                      /* PIP_PERM_NEVER bits are always stripped */

/* Runs `name`. On PIP_AR_NEEDS_CONFIRM nothing has run; `out` holds the question to
 * show the user and pip_action_confirm() completes or cancels it. */
pip_ar_t pip_action_invoke(const char *name, const char *args, char *out, u32 cap);
bool     pip_action_pending(char *name, u32 cap);   /* a question is waiting? */
pip_ar_t pip_action_confirm(bool yes, char *out, u32 cap);
void     pip_action_cancel_pending(void);

/* Argument helpers. */
bool pip_arg_get(const char *args, const char *key, char *out, u32 cap);
bool pip_args_valid(const char *schema, const char *args, char *why, u32 cap);

/* Audit log (0 = oldest kept). */
u32                pip_audit_count(void);
const pip_audit_t *pip_audit_at(u32 i);
const char        *pip_ar_name(pip_ar_t r);
u32                pip_audit_format(char *out, u32 cap, u32 max_lines);   /* newest last */

/* "list actions" text for chat. */
u32  pip_actions_describe(char *out, u32 cap);

#endif
