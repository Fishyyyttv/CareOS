/* CareOS gui/admin.h -- may this be done with administrator rights? Asks for the
 * password, and remembers the answer for five minutes of the same sign-in. */
#ifndef CAREOS_ADMIN_H
#define CAREOS_ADMIN_H
#include "gui.h"
bool admin_ask(const char *what);          /* what: "install discord"; false: no */
void admin_forget(void);                   /* care -k, signing out, the lock screen */
#endif
