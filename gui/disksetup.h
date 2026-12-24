/* gui/disksetup.h -- see disksetup.c */
#ifndef CAREOS_DISKSETUP_H
#define CAREOS_DISKSETUP_H
#include "kernel.h"
void disk_setup_start(void);
bool disk_setup_busy(u32 *pct);
bool disk_setup_failed(void);
bool disk_setup_tick(void);
void app_settings_show(u32 section);          /* apps/app_settings.c: the window, at SET_* */
#endif
