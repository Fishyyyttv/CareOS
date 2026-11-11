#ifndef GUI_TIMELINE_H
#define GUI_TIMELINE_H
#include "../kernel/timeline_core.h"
tl_t *timeline_get(void);
u32   timeline_now(void);
void  timeline_mark_dirty(void);   /* settings or events changed outside timeline_note */
#endif
