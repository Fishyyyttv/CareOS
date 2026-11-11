/* gui/pip/pip_actions_builtin.h -- built-in Pip actions for the stock apps, the audit
 * sink, and the chat bridge ("run notes.create ...", "why did my browser crash?").
 *
 * For app authors: register an action once (e.g. at app/service init) with
 *     pip_register_action("myapp.do_thing", "What it does, one line",
 *                         "arg1:str!,arg2:int", PIP_PERM_WRITE_FILES, false, my_fn);
 * where my_fn(args, out, cap) does the work and writes a plain reply into `out`.
 * Pip can then discover it ("what actions do you have?") and invoke it, but only
 * through pip_action_invoke(): permission-checked, confirmed when consequential,
 * and logged to /var/log/pip-actions.log. */
#ifndef CAREOS_PIP_ACTIONS_BUILTIN_H
#define CAREOS_PIP_ACTIONS_BUILTIN_H
#include "kernel.h"

void pip_actions_builtin_init(void);                 /* idempotent; called at sign-in */
/* Chat bridge. Returns true when `text` was an action/diagnosis request (reply filled in). */
bool pip_actions_chat(const char *text, char *reply, u32 cap);

#define PIP_CRASH_DIR "/var/crash"
#define PIP_AUDIT_FILE "/var/log/pip-actions.log"

#endif
