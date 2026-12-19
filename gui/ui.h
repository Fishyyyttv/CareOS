/* gui/ui.h -- the CareOS Next UI kit (Component library artboard). Shell and
 * app code draw through these components and the theme tokens (gui/tokens.h)
 * instead of raw colours, radii or sizes. */
#ifndef CAREOS_UI_H
#define CAREOS_UI_H
#include "gui.h"

typedef enum { UI_NORMAL = 0, UI_HOVER, UI_PRESSED, UI_FOCUSED, UI_DISABLED } ui_state_t;
typedef enum { UI_BTN_PRIMARY = 0, UI_BTN_SECONDARY, UI_BTN_GHOST, UI_BTN_PILL_LIGHT, UI_BTN_DANGER } ui_button_kind_t;

/* Radii (px) */
#define UI_R_SMALL     TK_R_CONTROL
#define UI_R_BUTTON    TK_R_BUTTON
#define UI_R_INPUT     TK_R_BUTTON
#define UI_R_CARD      TK_R_WINDOW
#define UI_R_WINDOW    TK_R_WINDOW
#define UI_R_PANEL     TK_R_POP
#define UI_R_CC        TK_R_POP
#define UI_TOGGLE_W    TK_SW_W
#define UI_TOGGLE_H    TK_SW_H
#define UI_HIT_MIN     44

/* ui_glass flags */
#define UI_GLASS_HAIRLINE  0x01u
#define UI_GLASS_SHADOW_S  0x02u
#define UI_GLASS_SHADOW_M  0x04u
#define UI_GLASS_SHADOW_L  0x08u
#define UI_GLASS_MOVING    0x10u   /* being dragged: tint only this frame */

/* Order matches tools/gen-ui-glyphs.py (GLYPHS) -- keep them in step. */
typedef enum {
    UI_GLYPH_WIFI = 0, UI_GLYPH_WIRED, UI_GLYPH_BLUETOOTH, UI_GLYPH_SOUND, UI_GLYPH_MUTE,
    UI_GLYPH_BATTERY, UI_GLYPH_SEARCH, UI_GLYPH_BELL, UI_GLYPH_MOON, UI_GLYPH_SUN,
    UI_GLYPH_LOCK, UI_GLYPH_POWER, UI_GLYPH_RESTART, UI_GLYPH_USER, UI_GLYPH_CLOCK,
    UI_GLYPH_PLUS, UI_GLYPH_SLIDERS, UI_GLYPH_GRID, UI_GLYPH_CHEVRON_L, UI_GLYPH_CHEVRON_R,
    UI_GLYPH_CHEVRON_D, UI_GLYPH_CLOSE, UI_GLYPH_CHECK, UI_GLYPH_ARROW_R, UI_GLYPH_EYE,
    UI_GLYPH_CAMERA, UI_GLYPH_HOME, UI_GLYPH_FOLDER, UI_GLYPH_TRASH, UI_GLYPH_HEART,
    /* CareOS Next (NxGlyph) */
    UI_GLYPH_MINUS, UI_GLYPH_ARRANGE, UI_GLYPH_FULL, UI_GLYPH_HALF_L, UI_GLYPH_HALF_R,
    UI_GLYPH_CENTER, UI_GLYPH_TILE, UI_GLYPH_LIST, UI_GLYPH_FILE, UI_GLYPH_DOC,
    UI_GLYPH_CODE, UI_GLYPH_IMAGE, UI_GLYPH_STAR, UI_GLYPH_DOWNLOAD, UI_GLYPH_PLAY,
    UI_GLYPH_FOCUS, UI_GLYPH_UNDO, UI_GLYPH_MORE, UI_GLYPH_LOGOUT, UI_GLYPH_LAYERS,
    UI_GLYPH_INFO, UI_GLYPH_WARN, UI_GLYPH_MOTION, UI_GLYPH_PALETTE, UI_GLYPH_PIP,
    UI_GLYPH_KBD, UI_GLYPH_DISK, UI_GLYPH_CPU, UI_GLYPH_BOX, UI_GLYPH_TERM,
    UI_GLYPH_GLOBE, UI_GLYPH_PAUSE, UI_GLYPH_SPARK, UI_GLYPH_CHEVRON_U, UI_GLYPH_PULSE,
    UI_GLYPH_NIGHT, UI_GLYPH_OVERVIEW, UI_GLYPH_CALENDAR, UI_GLYPH_CALC, UI_GLYPH_TIMER,
    UI_GLYPH_STOPWATCH, UI_GLYPH_ALARM, UI_GLYPH_UPDATE, UI_GLYPH_DISPLAY, UI_GLYPH_PIN,
    UI_GLYPH_COPY, UI_GLYPH_SAVE, UI_GLYPH_ZOOM, UI_GLYPH_SHOT, UI_GLYPH_BOLT,
    UI_GLYPH_EDIT, UI_GLYPH_SYNC, UI_GLYPH_SHIELD, UI_GLYPH_FLAG, UI_GLYPH_DOTS,
    UI_GLYPH_COUNT
} ui_glyph_t;
#define UI_GLYPH_NONE UI_GLYPH_COUNT

typedef enum {
    UI_ICON_CARE = 0, UI_ICON_TERMINAL, UI_ICON_FILES, UI_ICON_BROWSER, UI_ICON_NOTES,
    UI_ICON_EDITOR, UI_ICON_PAINT, UI_ICON_MONITOR, UI_ICON_CLOCK, UI_ICON_CALC,
    UI_ICON_NETMON, UI_ICON_STORE, UI_ICON_SETTINGS, UI_ICON_USERS, UI_ICON_ABOUT,
    UI_ICON_GAMES, UI_ICON_PHOTOS, UI_ICON_MUSIC, UI_ICON_MAIL, UI_ICON_CALENDAR,
    UI_ICON_PET, UI_ICON_LAUNCHER, UI_ICON_TRASH, UI_ICON_COUNT
} ui_icon_t;

/* Frame + damage (compositor). gui_run calls frame_begin/end; anything that
 * changes pixels under glass calls ui_damage. */
void ui_frame_begin(void);
void ui_frame_end(u32 frame_ms);
void ui_damage(rect_t r);
void ui_damage_all(void);

/* Surfaces */
void ui_glass(u32 id, rect_t r, i32 radius, u32 tint, u8 alpha, i32 blur, u32 flags);
void ui_glass_forget(u32 id);
void ui_surface(rect_t r, i32 radius, u32 tint);       /* glass in the spatial look, else a solid fill */
void ui_panel(rect_t r, i32 radius, u32 fill, u32 flags);

/* Controls */
ui_state_t ui_state_for(rect_t r, const mouse_t *m, bool pressed, bool disabled);
void ui_button(rect_t r, const char *label, ui_button_kind_t kind, ui_state_t st);
void ui_icon_button(rect_t r, ui_glyph_t g, ui_state_t st, bool active);
void ui_toggle(i32 x, i32 y, bool on, ui_state_t st);
void ui_slider(rect_t r, u32 value_pct, ui_state_t st);
void ui_chip(rect_t r, const char *label, ui_icon_t icon /* UI_ICON_COUNT = none */, bool selected, ui_state_t st);
void ui_input(rect_t r, const textinput_t *t, const char *placeholder, ui_glyph_t icon, bool focused);
void ui_progress(rect_t r, u32 pct, u32 color);
i32  ui_kbd(i32 x, i32 y, const char *label);          /* returns drawn width */
void ui_traffic_lights(i32 x, i32 y, bool hover, bool focused);
#define UI_TRAFFIC_W  58                                /* 3 x 14 + 2 x 8 */
i32  ui_traffic_hit(i32 x, i32 y, i32 mx, i32 my);      /* -1 none, 0 close, 1 min, 2 max */

/* Glyphs and icons */
void ui_glyph(ui_glyph_t g, i32 x, i32 y, i32 size, u32 color);
void ui_app_icon(ui_icon_t icon, i32 x, i32 y, i32 size);
ui_icon_t ui_icon_for_app(app_id_t app);

/* Helpers beyond the frozen set (additive). */
u32  ui_mix(u32 bg, u32 fg, u8 alpha);                  /* fg over bg at alpha */
void ui_hairline(rect_t r, i32 radius, u32 under);      /* token hairline over `under` */
void ui_care_logo(i32 x, i32 y, i32 size);              /* coral disc + heart */
void ui_set_reduce_transparency(bool on);               /* Home draws its scrim without the blur */
bool ui_reduce_transparency(void);
bool ui_glass_tint_only(void);                          /* always true: Next has no glass */

/* CareOS Next components. */
void ui_shadow(rect_t r, i32 radius, bool raised);      /* --sh2, or --sh3 when raised */
void ui_pop(rect_t r);                                  /* popover surface: 14 radius, hairline, --sh3 */
void ui_group(rect_t r, u32 under);                     /* outlined 12 radius group */
void ui_card(rect_t r);                                 /* --card fill, hairline, 12 radius */
void ui_focus_ring(rect_t r, i32 radius);               /* 2 px accent ring, 2 px out */
void ui_field_frame(rect_t r, i32 radius, bool focused);
void ui_row(rect_t r, ui_glyph_t g, const char *label, bool hover, bool on, u32 under);
void ui_seg(rect_t r, const char *const *labels, u32 n, u32 sel, const mouse_t *m);
i32  ui_seg_hit(rect_t r, u32 n, i32 mx, i32 my);       /* button index, -1 outside */
void ui_label(i32 x, i32 y, const char *s);             /* 11 px bold caps section label */
void ui_dot(i32 cx, i32 cy, i32 r, u32 color);
#endif
