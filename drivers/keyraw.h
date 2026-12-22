/* CareOS drivers/keyraw.h -- key presses and releases for programs that want
 * the keys themselves, beside the character queue (drivers/keyboard.c). The
 * desktop reads characters and may use one as a shortcut; a key reaches the
 * program only when all its characters were read and the last one was offered
 * to the program (or it makes none). Pure; the caller holds the lock. */
#ifndef CAREOS_KEYRAW_H
#define CAREOS_KEYRAW_H
#include "pure.h"

typedef struct { u8 code; bool down, repeat; u16 chars; u32 first; } key_raw_t;   /* code: set 1, + 0x80 for E0 keys */

void keyraw_key(u8 code, bool down, bool repeat);   /* a key event begins; the characters that follow are its */
void keyraw_char(void);                             /* a character went into the queue */
void keyraw_read(void);                             /* one was taken out */
void keyraw_flush(void);                            /* all were thrown away */
void keyraw_offer(void);                            /* the one taken last was for the program */
/* The next event whose characters are all read. mine: it is the program's. lost: events were dropped before it. */
bool keyraw_take(key_raw_t *k, bool *mine, bool *lost);
u32  keyraw_evdev(u8 code);                         /* Linux's number for it, 0 = none */
#endif
