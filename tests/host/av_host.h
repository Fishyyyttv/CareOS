/* tests/host/av_host.h -- what apps/av_play.c needs from the kernel, on the
 * host (tests/host/test_av.c), so it runs under AddressSanitizer. */
#ifndef CAREOS_AV_HOST_H
#define CAREOS_AV_HOST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;

#define kmalloc(n)          malloc(n)
#define kfree(p)            free(p)
#define kmemcpy(d, s, n)    memcpy(d, s, n)
#define kmemset(d, v, n)    memset(d, v, n)
#define kstrcpy(d, s)       strcpy(d, s)
#define kstrncpy(d, s, n)   strncpy(d, s, n)
#define kstrlen(s)          strlen(s)
#define ksprintf            sprintf
#define kvsnprintf          vsnprintf
static inline void serial_write(const char *s) { fputs(s, stderr); }

u32  timer_ms(void);
void timer_wait(u32 ms);
int  task_create(const char *name, void (*fn)(void));
void task_wake(int idx);

#define AUDIO_KIND_MEDIA 1
bool audio_available(void);
int  audio_stream_open(const char *name, u32 rate, u8 channels, u8 bits, u8 kind, int owner_tid);
int  audio_stream_write_all(u32 id, const void *pcm, u32 len, u32 timeout_ms);
u32  audio_stream_free_bytes(u32 id);
bool audio_stream_drained(u32 id);
int  audio_stream_close(u32 id, bool drain);
void audio_stream_stop(u32 id);
int  audio_stream_set_muted(u32 id, bool m);

unsigned char *browser_fetch_range(const char *url, u32 start, u32 want, u32 cap, size_t *len, u32 *total,
                                   bool *whole, char *final_url, size_t final_cap);
unsigned char *browser_fetch_get(const char *url, u32 cap, size_t *len);
#endif
