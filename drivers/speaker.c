/* =============================================================================
 * CareOS - drivers/speaker.c
 * PC Speaker driver (Programmable Interval Timer Channel 2)
 * ============================================================================= */

#include "kernel.h"

/* ── PIT Ports ── */
#define PIT_CH2          0x42
#define PIT_CMD          0x43
#define PIT_SPKR         0x61

/* Menu-bar mute. Muting silences every speaker_play() caller at the source;
 * the PIT keeps its timing, so beeps still take their usual time. */
static bool s_muted = false;
void speaker_stop(void);
void audio_master_set_muted(bool m);   /* mixer follows the menu-bar mute */
bool audio_master_muted(void);
void speaker_set_muted(bool muted) { s_muted = muted; audio_master_set_muted(muted); if (muted) speaker_stop(); }
bool speaker_muted(void) { return s_muted || audio_master_muted(); }

/* All of these ports are 8-bit. (They used to be driven with inl/outl, and
 * a 32-bit write to 0x61 also hits 0x62-0x64; 0x64 is the keyboard
 * controller's command port.) */

/* Stop sound */
void speaker_stop(void) {
    u8 tmp = inb(PIT_SPKR);
    outb(PIT_SPKR, tmp & 0xFC);
}

/* Play a frequency on the PC speaker */
void speaker_play(u32 freq) {
    if (freq == 0 || s_muted) { speaker_stop(); return; }

    u32 div = 1193182 / freq;
    if (div == 0 || div > 0xFFFF) { speaker_stop(); return; }   /* out of range (< 19 Hz) */

    /* PIT channel 2, lobyte/hibyte, mode 3 (square wave) */
    outb(PIT_CMD, 0xB6);
    outb(PIT_CH2, (u8)(div & 0xFF));
    outb(PIT_CH2, (u8)((div >> 8) & 0xFF));

    /* Gate PIT2 to the speaker */
    u8 tmp = inb(PIT_SPKR);
    if ((tmp & 0x03) != 0x03) outb(PIT_SPKR, tmp | 0x03);
}

/* Beep for a duration (blocks) */
void speaker_beep(u32 freq, u32 ms) {
    speaker_play(freq);
    timer_wait(ms);
    speaker_stop();
}


