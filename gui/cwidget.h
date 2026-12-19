/* gui/cwidget.h -- .cwidget files: parsing, ${...} expressions, layout (pure,
 * host-tested). Where the data comes from, drawing and reloading are in
 * gui/widgethost.c; the format is described in docs/spatial/WIDGETS.md.
 *
 *   widget "clock" {
 *     layer: background   anchor: top left   margin: 24 24
 *     column {
 *       text { value: ${time.hh}:${time.mm}  size: 72  color: ${color.on_surface} }
 *     }
 *   }
 *
 * A file can only fail with a message: everything it can ask for has a limit. */
#ifndef CAREOS_CWIDGET_H
#define CAREOS_CWIDGET_H
#include "pure.h"

#define CW_FILE_MAX  16384u
#define CW_NODES     96
#define CW_EXPRS     768
#define CW_POOL      8192u
#define CW_ITEMS     192              /* elements on show, list rows counted one by one */
#define CW_ITEM_POOL 6144u
#define CW_STR       128u             /* the longest text one value can be */
#define CW_DEPTH     12
#define CW_ROWS      16               /* of a list */
#define CW_BARS      64

typedef enum { CK_ROW, CK_COLUMN, CK_STACK, CK_TEXT, CK_IMAGE, CK_RECT, CK_PROGRESS, CK_BARS, CK_BUTTON, CK_SLIDER, CK_LIST, CK_INPUT, CK_COUNT } cw_kind_t;
typedef enum {
    CP_LAYER, CP_ANCHOR, CP_MARGIN, CP_WIDTH, CP_HEIGHT, CP_PADDING, CP_GAP, CP_ALIGN, CP_GROW, CP_VISIBLE,
    CP_VALUE, CP_SIZE, CP_FONT, CP_WEIGHT, CP_COLOR, CP_WRAP, CP_BACKGROUND, CP_OPACITY, CP_RADIUS, CP_BORDER, CP_TRACK,
    CP_SRC, CP_ICON, CP_SHAPE, CP_FOR, CP_MAX, CP_PLACEHOLDER,
    CP_ON_CLICK, CP_ON_CHANGE, CP_ON_SUBMIT, CP_ON_TICK, CP_COUNT
} cw_prop_t;

typedef struct { bool text; i32 num; char s[CW_STR]; } cw_val;

typedef struct { u8 op; i16 a, b, c; i32 num; u16 str, field; } cw_expr_t;
typedef struct { u8 kind; i16 parent, child, next; u16 line; i16 prop[CP_COUNT]; } cw_node_t;      /* prop: an expression, -1: not given */

typedef struct {
    char name[32];
    u32  nn, ne, np;
    cw_node_t n[CW_NODES];            /* 0 is the widget itself, laid out as a stack */
    cw_expr_t e[CW_EXPRS];
    char pool[CW_POOL];
    u16  script;                      /* in pool: the script, then one func on_<node>_<prop>(value, index) per event; 0: none */
    u16  script_line;                 /* where the script starts in the file */
    u32  err_line;
    char err[96];
} cw_t;

/* false: w->err says what is wrong in line w->err_line. */
bool cw_parse(cw_t *w, const char *src, u32 len);

/* Where ${a.b}, ${a.b[i]} and ${a.b[i].c} come from. index -1 and field "": not given;
 * field "count" with index -1 asks how many there are. false: no such thing. */
typedef bool (*cw_get_fn)(void *u, const char *name, i32 index, const char *field, cw_val *out);
/* Every name the file uses; stops at the first one fn refuses and returns its line, 0: all fine. */
u32  cw_names(const cw_t *w, bool (*fn)(void *u, const char *name, const char *field), void *u);
void cw_eval(const cw_t *w, i32 e, i32 row, cw_get_fn get, void *u, cw_val *out);
i32  cw_num(const cw_val *v);                                /* text counts as the number it starts with */
bool cw_true(const cw_val *v);
void cw_set_num(cw_val *v, i32 n);
void cw_set_text(cw_val *v, const char *s);

enum { CW_FONT_UI, CW_FONT_DISPLAY, CW_FONT_MONO };
enum { CW_START, CW_CENTER, CW_END, CW_FILL };
#define CW_NONE 0xFFFFFFFFu                                   /* no colour given */
typedef struct {
    i16  node, parent, row;                                  /* row: of the list it is in, -1 */
    u8   kind, font, bold, align, wrap, ring;
    i32  x, y, w, h;
    i32  size, num, max, radius, opacity;
    u32  color, back, border, track;
    u16  text, src;                                          /* in pool; text of an input: its placeholder */
} cw_item_t;
typedef struct { u32 n, np; i32 w, h; cw_item_t it[CW_ITEMS]; char pool[CW_ITEM_POOL]; bool full; } cw_scene_t;

typedef void (*cw_measure_fn)(void *u, const char *s, u32 font, i32 size, bool bold, i32 wrap_w, i32 *w, i32 *h);
/* Evaluates everything and places it; parents come before their children. max: the room there is. */
void cw_layout(const cw_t *w, cw_scene_t *s, i32 max_w, i32 max_h, cw_get_fn get, cw_measure_fn measure, void *u);
/* The box in which b looks different from a; false: nowhere. */
bool cw_diff(const cw_scene_t *a, const cw_scene_t *b, i32 *x, i32 *y, i32 *w, i32 *h);
/* The topmost item at (x, y) that does something with the pointer, -1. */
int  cw_hit(const cw_t *w, const cw_scene_t *s, i32 x, i32 y);
bool cw_has(const cw_t *w, int node, cw_prop_t ev);
i32  cw_slider_at(const cw_item_t *it, i32 x);               /* the value under the pointer */

/* A widget's time: one very slow frame, or several slow ones in a row, and it is paused. */
#define CW_BUDGET_US  4000u
#define CW_LIMIT_US   60000u
#define CW_STRIKES    8u
typedef struct { u32 strikes, worst; bool paused; } cw_budget_t;
bool cw_spent(cw_budget_t *b, u32 us);                       /* true: it has just been paused */

/* Where (dx, dy) lies seen from the middle: the angle clockwise from the top, 4096 to a turn, and the distance times 16. */
void cw_polar(i32 dx, i32 dy, u32 *angle, u32 *dist16);

/* The picture of something see-through from how it looks on black and on white, as 0xAARRGGBB. */
void cw_unblend(const u32 *on_black, const u32 *on_white, u32 *out, u32 n);

#endif
