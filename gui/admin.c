/* CareOS gui/admin.c -- see admin.h. */
#include "admin.h"
#include "shellext.h"
#define KEEP_MS (5u * 60u * 1000u)
static bool s_ok; static u32 s_ms, s_uid;

void admin_forget(void) { s_ok = false; }
bool admin_ask(const char *what) {
    if (!user_session_active()) return false;
    if (s_ok && s_uid == user_current_uid() && timer_ms() - s_ms < KEEP_MS) { s_ms = timer_ms(); return true; }
    s_ok = false;
    bool own = user_admin_own_password();
    const char *why = "";
    for (u32 i = 0; i < 3; i++) {
        char msg[400], pw[TEXTINPUT_MAX];
        ksprintf(msg, "%s%.160s\n%s", why, what, own ? "Your password:" : "The password of an administrator of this computer:");
        if (!dialog_password("Allow this as administrator?", msg, "Allow", pw, sizeof pw)) return false;
        int e = user_admin_check(pw);
        for (volatile char *p = pw; p < pw + sizeof pw; p++) *p = 0;
        if (!e) { s_ok = true; s_uid = user_current_uid(); s_ms = timer_ms(); return true; }
        if (e == -3) { dialog_message("Not now", "Too many wrong passwords. Try again in half a minute."); return false; }
        why = "That was not it. Once more:\n";
    }
    return false;
}
