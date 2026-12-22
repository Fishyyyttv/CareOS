#include "wl_core.h"
int main(int c, char **v) { u32 n; fputs(wl_keymap_text(c > 1 ? (u32)atoi(v[1]) : 0, &n), stdout); return 0; }
