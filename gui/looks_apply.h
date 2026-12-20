/* gui/looks_apply.h -- putting a Look in force, trying one on, and look packs on disk.
 * The Looks themselves and the pack format are in gui/looks.h (pure). */
#ifndef CAREOS_LOOKS_APPLY_H
#define CAREOS_LOOKS_APPLY_H
#include "gui.h"
#include "looks.h"

#define LOOKS_PACKS_MAX 8

/* The whole Look: mode, background, tokens, widgets and layout, behind one fade. */
bool looks_apply(u32 i);
/* Trying a Look on (Settings, on hover): its colours, background and tokens only, so
 * the desktop does not rearrange under the pointer. looks_try(-1) puts back what was
 * there; looks_keep() keeps what is shown instead. */
void looks_try(int i);
int  looks_trying(void);                         /* -1: nothing */
void looks_keep(void);
int  looks_current(void);                        /* the Look in force, -1 when changed since */
/* Settings lists where each Look's card is as it draws; each frame the loop calls
 * looks_hover_tick(), which tries a card on after the pointer rests on it and puts
 * things back when it leaves. True: Settings should draw again. */
void looks_hover_begin(void);
void looks_hover_add(int look, rect_t r);
int  looks_hover_over(void);
bool looks_hover_tick(void);

/* One change from Pip ("look.set"): a token, "mode" or "accent". False: refused. */
bool looks_set(const char *token, const char *value);

/* Packs: ~/<name>.carelook out; any .carelook in home, Downloads or Documents in. */
bool        looks_export(char *path_out, u32 cap, const char **why);
u32         looks_packs_scan(void);
const char *looks_pack_path(u32 i);
const char *looks_pack_name(u32 i);              /* from inside the pack */
bool        looks_import(const char *path, const char **why);
#endif
