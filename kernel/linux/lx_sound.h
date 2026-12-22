/* CareOS kernel/linux/lx_sound.h -- sound from Linux programs: PulseAudio's
 * socket in their run folder, played by the CareOS mixer (pulse.c). */
#ifndef CAREOS_LX_SOUND_H
#define CAREOS_LX_SOUND_H
#include "kernel.h"
void lx_sound_start(const char *run, u32 uid, u32 gid);    /* before a program starts; run: its /run/user/N */
#endif
