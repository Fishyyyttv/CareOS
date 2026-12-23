#ifndef CAREOS_PERF_H
#define CAREOS_PERF_H
#include "gui.h"

void perf_init(void);
u64 perf_now_us(void);
void perf_frame_begin(void);     /* before the apps draw into their surfaces */
void perf_render_end(void);      /* they are done: composing starts */
void perf_compose_end(void);   /* drawing done; the rest of the frame is present */
void perf_frame_end(void);
void perf_note_input(u64 tsc);   /* the input that came in at tsc is on the screen now */
u32  perf_last_damage_permille(void);
void perf_note_redraw_why(u32 mask);
u32 perf_last_why(void);                 /* what the latest frame was drawn for */
void perf_idle_begin(void);
void perf_idle_end(void);
void perf_tick(void);
u32 perf_cpu_busy_pct(void);
bool perf_hud_enabled(void);
void perf_hud_set(bool on);
void perf_hud_draw(void);
void perf_bench_start(const char *url);
bool perf_bench_active(void);
bool perf_bench_sampling(void);   /* the 10 s run itself, not its set-up or close */
void perf_bench_step(void);

#endif
