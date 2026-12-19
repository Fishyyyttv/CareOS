/* gui/tokens.h -- CareOS Next design tokens.
 *
 * The one place for every colour role, radius, size, spacing step and duration
 * of the CareOS Next design language (canvas "CareOS Design", page "CareOS
 * Next": Design language, Component library, Motion language). Rule from the
 * roadmap: no shell or app code draws a colour, radius or duration that is not
 * named here. Colours live in theme_t (gui/gui.h) and are filled by
 * gui/theme_build.c from gui/theme_defaults.h; this header names the roles.
 *
 * Pure: no kernel or framebuffer dependency, so host tests can include it.
 */
#ifndef CAREOS_TOKENS_H
#define CAREOS_TOKENS_H

/* ---- Radii (px): 8 control, 12 window, 14 popover, 18 dialog ------------- */
/* Three of them are tokens the user can change (radius.window, radius.panel,
 * radius.control in gui/look.c); the rest keep their distance to those. */
typedef struct { int window, panel, control; } tk_radii_t;
#define TK_RADII_DEFAULT { 12, 14, 8 }
extern tk_radii_t g_tk_r;                                  /* gui/theme.c */
/* A corner drawn at some other size: n is the designed radius, scaled by the token
 * it belongs to (controls below 12, panels from there up). TK_R(10) is 10 as shipped. */
#define TK_R(n)        ((n) < 12 ? (n) * g_tk_r.control / 8 : (n) * g_tk_r.panel / 14)
#define TK_R_TINY      (g_tk_r.control - 3)  /* 5: kbd hints, tags                       */
#define TK_R_CONTROL   (g_tk_r.control)      /* 8: rows, icon buttons, small fields      */
#define TK_R_BUTTON    (g_tk_r.control + 1)  /* 9: buttons, fields, segmented controls   */
#define TK_R_TILE      (g_tk_r.control + 2)  /* 10: file tiles, desktop icons, Flow pill */
#define TK_R_SHELF     (g_tk_r.control + 3)  /* 11: Shelf targets                        */
#define TK_R_WINDOW    (g_tk_r.window)       /* 12: windows, cards, groups, quick tiles  */
#define TK_R_POP       (g_tk_r.panel)        /* 14: popovers, toasts, Home lists         */
#define TK_R_FIND      (g_tk_r.panel + 1)    /* 15: Home find field                      */
#define TK_R_DIALOG    (g_tk_r.panel + 4)    /* 18: dialogs                              */

/* ---- Spacing: 4 px grid --------------------------------------------------- */
#define TK_SP_1        4
#define TK_SP_2        8
#define TK_SP_3        12
#define TK_SP_4        16
#define TK_SP_6        24
#define TK_SP_8        32

/* ---- Control sizes -------------------------------------------------------- */
#define TK_BTN_H       34
#define TK_BTN_SM_H    28
#define TK_BTN_LG_H    44
#define TK_ROW_H       34
#define TK_FIELD_H     34
#define TK_IB          30     /* icon button                             */
#define TK_SW_W        38     /* switch                                  */
#define TK_SW_H        22
#define TK_SEG_H       30     /* segmented control (24 px buttons + 3)   */
#define TK_CHIP_H      28
#define TK_METER_H     5

/* ---- Window chrome -------------------------------------------------------- */
#define TK_BAR_H       40     /* title bar                               */
#define TK_BAR_ICON    20
#define TK_CAP_W       28     /* one capsule button                      */
#define TK_CAP_H       24
#define TK_CAP_GAP     2
#define TK_CAP_PAD     3      /* capsule inner padding                   */
#define TK_TBAR_H      44     /* in-window toolbar                       */
#define TK_SBAR_H      28     /* in-window status bar                    */
#define TK_SIDE_W      168    /* in-window sidebar                       */

/* ---- Shell ----------------------------------------------------------------- */
#define TK_SHELF_H     52
#define TK_SHELF_APP   44     /* Shelf app target                        */
#define TK_SHELF_ICON  30
#define TK_HOME_W      920    /* Home content column                     */
#define TK_FIND_H      54
#define TK_PANEL_W     352
#define TK_TOAST_W     340
#define TK_FLOW_MAX    6      /* "Three ship by default; make up to six" */

/* ---- Motion: four durations, three curves --------------------------------- */
#define TK_T1          90     /* hover, press, selection                 */
#define TK_T2          160    /* menus, popovers, switches, close        */
#define TK_T3          240    /* windows open, snap, Settings pages      */
#define TK_T4          320    /* Flow switch, Home, notifications in     */
#define TK_T_CLOSE     140
#define TK_T_MIN       260
#define TK_T_RESTORE   280

/* ---- Flow accents ----------------------------------------------------------
 * One accent with a job: the Shelf, the focused window's edge, selection and
 * the main button. Index into the accent table in gui/theme_defaults.h. */
enum { TK_AC_CARE = 0, TK_AC_DEVELOP, TK_AC_STUDY, TK_AC_CREATE, TK_AC_FRESH, TK_AC_COUNT };

/* Accent tint strengths over a surface (0..255). */
#define TK_SOFT_DARK   38     /* 15 % */
#define TK_SOFT_LIGHT  26     /* 10 % */
#define TK_LINE_ALPHA  128    /* 50 % accent edge */

#endif
