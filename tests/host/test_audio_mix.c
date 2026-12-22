/* tests/host/test_audio_mix.c -- the mixer (kernel/audio.c) and a card that plays
 * 192 frames a tick: a sound that starts has no hole, wherever the mixer's tick
 * falls between the first writes; a short one is not held back. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define AUDIO_HOST_TEST
#include "../../kernel/audio.c"
static u32 now, played; static i16 *ring, heard[6000000]; static u32 nheard;
u32 timer_ms(void) { return now; }
void task_yield(void) { }
void serial_write(const char *s) { (void)s; }
void kfree(void *p) { (void)p; }
void *kmemset(void *d, int c, size_t n) { return memset(d, c, n); }
bool audio_hw_init(i16 *r) { ring = r; return true; }
audio_backend_t audio_hw_kind(void) { return AUDIO_BACKEND_AC97; }
u32 audio_hw_position(void) { return played & HW_MASK; }
static void tick(void) {
    for (u32 i = 0; i < 192; i++, played++) heard[nheard++] = ring[(played & HW_MASK) * 2];
    now += 4; audio_pump();
}
static i16 one[512];
/* 4320 frames are written in pieces; a tick falls after piece k. */
/* The writer comes by every so many ticks. */
static void start(int k, u32 total, int every) {
    int s = audio_stream_open("t", 48000, 1, 16, 0, 0); assert(s >= 0);
    u32 from = nheard, left = total, piece = 0;
    for (int t = 0; t < 200; t++) {
        while (!(t % every) && left && audio_stream_queued_ms((u32)s) < 90) {
            u32 n = left < 512 ? left : 512; assert(audio_stream_write((u32)s, one, n * 2) == (int)n * 2); left -= n;
            if ((int)piece++ == k) tick();
        }
        tick();
    }
    audio_stream_close((u32)s, true); tick();
    u32 a = from, b = nheard, holes = 0; while (a < nheard && !heard[a]) a++; while (b > a && !heard[b - 1]) b--;
    for (u32 i = a; i < b; i++) holes += !heard[i];
    if (holes || b - a + 40 < total || a - from > 192 * 9) { fprintf(stderr, "tick after piece %d of %u frames: %u heard, %u of them silence, first after %u ms\n", k, total, b - a, holes, (a - from) / 48); assert(0); }
}
int main(void) {
    for (u32 i = 0; i < 512; i++) one[i] = 9000;
    audio_init(); audio_master_set(100); for (int i = 0; i < 60; i++) tick();
    for (int k = -1; k < 9; k++) for (int e = 1; e < 9; e++) start(k, 24000, e);
    start(-1, 600, 1); start(0, 600, 1);                         /* 12 ms: all there is */
    /* One that stops writing does not take the others' lead: after a while they are mixed far ahead again. */
    int q = audio_stream_open("q", 48000, 1, 16, 0, 0), s = audio_stream_open("s", 48000, 1, 16, 0, 0); audio_stream_write((u32)q, one, 1024);
    for (int t = 0; t < 100; t++) { while (audio_stream_queued_ms((u32)s) < 90) audio_stream_write((u32)s, one, 1024); tick(); }
    assert(audio_lead_ms() > 140);
    puts("audio_mix: ok"); return 0;
}
