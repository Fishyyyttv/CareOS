/* gui/wsource.h -- what ${...} in a .cwidget file can read (docs/spatial/WIDGETS.md).
 *
 * Every name belongs to a source. wsource_poll() looks at the sources in use, each
 * at its own pace, and says which of them now read differently; a widget is worked
 * out again only when one of its own did. */
#ifndef CAREOS_WSOURCE_H
#define CAREOS_WSOURCE_H
#include "gui.h"
#include "cwidget.h"

enum { WS_SEC, WS_MIN, WS_MEDIA, WS_PLAYED, WS_VOLUME, WS_SPECTRUM, WS_CPU, WS_RAM, WS_DISK, WS_NET,
       WS_FLOW, WS_NOTES, WS_PIP, WS_THEME, WS_STATE, WS_COUNT };

int  wsource_of(const char *name, const char *field);      /* -1: there is no such name */
bool wsource_get(const char *name, i32 index, const char *field, cw_val *out);
/* used: one bit per source. The bits of those that changed since they were last looked at. */
u32  wsource_poll(u32 used, u32 now);
u32  wsource_note_id(u32 i);                               /* of notifications.list[i], 0: none */
u32  wsource_fft_us(void);                                 /* what the last look at the sound took */
void wsource_forget(void);                                 /* another user: everything counts as changed */

#endif
