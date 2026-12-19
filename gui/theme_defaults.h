/* gui/theme_defaults.h -- the one place where CareOS writes a colour down.
 *
 * Everything else names a colour: a role of the live theme (g_theme), or one of
 * the constants below for things that keep their colour in every theme.
 * tools/check-colors.py, run by make, refuses a raw 0xRRGGBB anywhere else.
 *
 * Dusk lifts closer surfaces by making them lighter; Daylight lifts them with
 * shadow. Values come from the "Design language" artboard of CareOS Next. */
#ifndef CAREOS_THEME_DEFAULTS_H
#define CAREOS_THEME_DEFAULTS_H
#include "theme_types.h"
#include "tokens.h"

#define CD_WHITE        0xFFFFFFu
#define CD_BLACK        0x000000u
#define CD_INK          0x14161Eu         /* text on a bright fill */
#define CD_HOVER_INK    0x141828u         /* what darkens a light surface under the pointer */

/* Dusk and Daylight, for pictures of the themes (Settings, the first-run pages, drawn wallpapers). */
#define CD_DUSK_BG             0x0F131Du
#define CD_DUSK_WB             0x141A28u
#define CD_DUSK_WIN            0x171B26u
#define CD_DUSK_PANE           0x12151Eu
#define CD_DUSK_INK            0xE8EAF1u
#define CD_DUSK_INK2           0xA7ADC0u
#define CD_DUSK_INK3           0x838AA0u
#define CD_DUSK_EDGE           0x2E323Cu
#define CD_DAY_BG              0xDDE2ECu
#define CD_DAY_WB              0xD2D9E7u
#define CD_DAY_SHELF           0xF7F8FAu
#define CD_DAY_INK2            0x555B6Eu
#define CD_DAY_EDGE            0xC9CDD8u

/* The coloured backgrounds, as they are in Daylight. */
static const struct { const char *name; unsigned color; } CD_WALLS[12] __attribute__((unused)) = {
    { "Red", 0xE5484D }, { "Orange", 0xF2762E }, { "Yellow", 0xF5C33B }, { "Lime", 0x9CCB3B },
    { "Green", 0x3DAF5C }, { "Teal", 0x17A398 }, { "Cyan", 0x2BB5E0 }, { "Blue", 0x3B7BF0 },
    { "Indigo", 0x4F49D8 }, { "Purple", 0x8E4EE0 }, { "Magenta", 0xD633B8 }, { "Pink", 0xF472A8 },
};

/* Panels that stand apart from the windows. Use them through theme_neutral(), which follows the wallpaper. */
#define CD_VEIL                0x050814u
#define CD_VEIL_LIGHT          0x161A2Bu
#define CD_SEARCH_VEIL         0x05070Fu
#define CD_SEARCH_VEIL_LIGHT   0x30364Au
#define CD_PANEL               0x151B2Eu
#define CD_PANEL_MENU          0x1C2440u
#define CD_PANEL_FIELD         0x1A2140u
#define CD_PANEL_LIST          0x10162Au
#define CD_PANEL_INK2          0xD5DAEAu

/* Care itself: the mark, the start screen, the first-run pages. */
#define CD_CARE                0xFF7A59u
#define CD_CARE_INK            0x2A120Au
#define CD_CARE_FILL           0xFF8562u
#define CD_CARE_FILL_INK       0x2E1108u
#define CD_BOOT_BG             0x05070Bu
#define CD_BOOT_INK3           0x6B7186u
#define CD_BOOT_OK             0x4CC38Au
#define CD_CURTAIN_MID   0xFF2A3042u      /* the Flow switch: the bands behind the accent one */
#define CD_CURTAIN_DARK  0xFF05070Bu
#define CD_BOOT_TRACK          0x1C2130u
#define CD_NIGHT               0x0B1020u
#define CD_PAPER               0xE9ECF7u
#define CD_NIGHT_INK           0xEEF1FAu
#define CD_PAPER_INK           0x161A2Bu
#define CD_OB_GLOW_L           0xD5DCFFu
#define CD_OB_GLOW_D           0x1C2A78u
#define CD_OB_EMBER            0x5A3438u
#define CD_OB_BAR_L            0xFAFAFDu
#define CD_OB_BAR_D            0x0E1328u
#define CD_OB_WIN_D            0x1A2038u
#define CD_OB_DOCK_L           0xF2F4FBu
#define CD_DONE_INK            0x06281Au
#define CD_SU_GLOW             0x4F5EF2u
#define CD_SU_TEXT             0xC9CFE2u
#define CD_SU_RING             0x5A6385u
#define CD_SU_DIM              0xB4BBD2u
#define CD_GUEST               0x36D1C0u
#define CD_GUEST_INK           0x062A26u

/* Signals that mean the same in every theme. */
#define CD_ORANGE              0xFB923Cu
#define CD_CYAN                0x22D3EEu
#define CD_PURPLE              0x7C3AEDu
#define CD_CAUTION             0xF5AE2Eu
#define CD_RECORDING           0xD93025u
#define CD_DANGER_INK          0x2A0C0Au
#define CD_POINTER_EDGE        0x080810u
#define CD_VIDEO_NOTE          0xD0D0D6u
#define CD_GRID                0x00E5FFu
#define CD_ON_GRID             0x00C8E0u
#define CD_OFF_GRID            0xFF3B5Cu
#define CD_PICKED              0xFFD400u
#define CD_TAG                 0x101418u

/* Storage, by kind (Settings). */
#define CD_STOR_SYSTEM         0x8B9BFFu
#define CD_STOR_FILES          0xE9B04Fu
#define CD_STOR_PICS           0xEE82AAu
#define CD_STOR_TRASH          0x838AA0u

/* Kinds of files: the badge and the letters on it. */
#define CD_KIND_ASM            0x8C9BFFu
#define CD_KIND_ASM_INK        0x141A3Au
#define CD_KIND_NOTE           0xFFC24Bu
#define CD_KIND_NOTE_INK       0x3A2A05u
#define CD_KIND_C              0x6CB8FFu
#define CD_KIND_C_INK          0x0A2440u
#define CD_KIND_TEXT           0xD5DAEAu
#define CD_KIND_TEXT_INK       0x2A2F45u
#define CD_KIND_PACKAGE        0xC08BFFu
#define CD_KIND_PACKAGE_INK    0x22104Au
#define CD_KIND_IMAGE          0xFF8FA8u
#define CD_KIND_IMAGE_INK      0x3A0A16u
#define CD_KIND_MAKE           0x7CF0B5u
#define CD_KIND_MAKE_INK       0x0A3A22u
#define CD_KIND_OTHER          0xDDE1ECu
#define CD_KIND_OTHER_INK      0x4A5168u
#define CD_PAPER_NOTE          0xE5A22Au

/* Code, on a dark page (D) and a light one (L). */
#define CD_SYN_KEYWORD_D       0xB9A6FFu
#define CD_SYN_STRING_D        0x86DDB0u
#define CD_SYN_NUMBER_D        0xF0C674u
#define CD_SYN_COMMENT_D       0x6F768Cu
#define CD_SYN_BUILTIN_D       0x7FB4FFu
#define CD_SYN_KEYWORD_L       0x6B46D6u
#define CD_SYN_STRING_L        0x17794Bu
#define CD_SYN_NUMBER_L        0x9A5B00u
#define CD_SYN_COMMENT_L       0x7B8194u
#define CD_SYN_BUILTIN_L       0x2563C9u

/* Terminal, beside its schemes. */
#define CD_TERM_STOP           0xFF5F57u
#define CD_TERM_ERR_D          0xFF8A84u
#define CD_TERM_ERR_L          0xD03A32u
#define CD_TERM_WARM_D         0xFF9A76u
#define CD_TERM_WARM_L         0xE05A38u

/* Pip's room, and the paper Pip is shown on. */
#define CD_PIP_PAPER           0xF3F0FFu
#define CD_PIP_INK             0x1A1630u
#define CD_ROOM_TOP            0x242C5Au
#define CD_ROOM_LOW            0x3B2F6Eu
#define CD_ROOM_FLOOR          0x2A224Au
#define CD_ROOM_WINDOW         0x161C40u
#define CD_ROOM_FRAME          0x5A6395u
#define CD_ROOM_MOON           0xFFE08Au
#define CD_PIP_PAT             0xFF8EC4u
#define CD_PIP_TUCK            0xB7C1FFu
#define CD_PIP_GOLD            0xFFC24Bu

/* The 3D maze. */
#define CD_MAZE_CEILING        0x1E1E28u
#define CD_MAZE_FLOOR          0x3C3C46u
#define CD_MAZE_NOTE           0xD8DCE8u

/* Terminal schemes: page, text, dim, prompt, input bar, cursor, border. */
#define CD_TERM_SCHEMES { \
    { "Care Dark", 0x0D1120, 0xEEF1FA, 0xB4BBD2, 0xFF7A59, 0x1C2440, 0x7CF0B5, 0x8C9BFF }, \
    { "Solarized Dark", 0x002B36, 0x839496, 0x586E75, 0x859900, 0x073642, 0x2AA198, 0x586E75 }, \
    { "Nord", 0x2E3440, 0xD8DEE9, 0x616E88, 0xA3BE8C, 0x242933, 0x88C0D0, 0x4C566A }, \
    { "Gruvbox Dark", 0x282828, 0xEBDBB2, 0x928374, 0xB8BB26, 0x1D2021, 0xFE8019, 0x3C3836 }, \
    { "Care Light", 0xFAFAF7, 0x21252B, 0x6B7280, 0xE85D3C, 0xEDEEEA, 0x1FA562, 0x2C3FA8 }, \
    { "Monokai", 0x272822, 0xF8F8F2, 0x75715E, 0xA6E22E, 0x1E1F1C, 0xF92672, 0x3E3D32 }, \
    { "Dracula", 0x282A36, 0xF8F8F2, 0x6272A4, 0x50FA7B, 0x21222C, 0xFF79C6, 0x44475A } }

/* Terminal: one colour per group of commands. */
#define CD_TERM_GROUPS_D { 0x7CF0B5, 0x6CB8FF, 0xFFC24B, 0xC08BFF, 0xFF8FA8, 0xFF9A76 }
#define CD_TERM_GROUPS_L { 0x1F9E63, 0x1A6FD8, 0xB07412, 0x7B4FD6, 0xD04068, 0xE05A38 }

/* Theme Studio: colours to pick from. */
#define CD_STUDIO_SWATCHES { \
    0xFF7A59, 0xFF5F57, 0xF5B83D, 0xFFD166, 0x34C759, 0x2FA39A, 0x559AFF, 0x8C9BFF, \
    0xA855F7, 0xE879B9, 0xFFFFFF, 0xE9ECF7, 0x9AA3BD, 0x4A5168, 0x2D3243, 0x151B2E, \
    0x0D1120, 0x0B1020, 0x000000, 0x161A2B, 0xFAFAFD, 0xFFF4E6, 0xE6F4EA, 0x1E293B }

/* Paint: the paint box (with alpha). */
#define CD_PAINTS { \
    0xFF000000, 0xFF5A6178, 0xFFB4BBD2, 0xFFFFFFFF, 0xFFFF5F57, 0xFFFF7A59, 0xFFF5B83D, 0xFFFFE066, \
    0xFF3DD68C, 0xFF1FA562, 0xFF22D3EE, 0xFF559AFF, 0xFF4F5EF2, 0xFFA855F7, 0xFFFF7EB6, 0xFF8B5A2B }

/* Photos: the pens (with alpha). */
#define CD_PENS { \
    0xff000000, 0xffffffff, 0xffff3030, 0xff22cc55, 0xff4a6fff, 0xfffbba00, 0xff22d3ee, 0xffa78bfa }

/* Browser: a tile for a site without an icon. */
#define CD_SITE_TILES { \
    0xC8461F, 0xA467E8, 0x2A7FD6, 0x35A873, 0xE5A22A, 0x4A58D9 }

/* Account pictures: Sunset, Ocean, Mint, Honey, Grape, Rose. */
#define CD_AVATARS { \
    { 0xFF9A76, 0x7B61FF }, \
    { 0x3CC8E8, 0x3F6DF2 }, \
    { 0x7CF0B5, 0x0E9E8F }, \
    { 0xFFD36B, 0xF2782E }, \
    { 0xC08BFF, 0x6A4FF0 }, \
    { 0xFF8FA8, 0xE2508F } }

#ifdef THEME_TABLES                       /* gui/theme_build.c only */
static const theme_t THEME_DARK = {
    /* Next roles */
    .pane = 0x12151E, .card = 0x1F2433, .field = 0x0F1219, .pop = 0x1C2130,
    .shelf = 0x12151E, .hover2 = 0x283044,
    .line = 0x2A2D37, .line2 = 0x3A3D47,          /* white 8 % / 15 % over the window */
    .tx3 = 0x838AA0,
    .wb = 0x141A28, .wring = 0xFFFFFF, .wring_alpha = 9,
    .term = 0x0C0E14, .scrim = 0x07090F, .scrim_alpha = 153,
    /* Legacy mapping */
    .bg = 0x0F131D, .ground = 0x0F131D,
    .surface = 0x171B26, .window_body = 0x171B26, .winbar = 0x171B26,
    .surface2 = 0x1F2433, .surface3 = 0x283044,
    .surface_alt = 0x12151E, .raised = 0x1F2433, .raised2 = 0x283044,
    .border = 0x2A2D37, .track = 0x3A3D47,
    .hover = 0x252933,                            /* white 6 % over the window */
    .text = 0xE8EAF1, .ink = 0xE8EAF1,
    .dim = 0xA7ADC0, .ink2 = 0xA7ADC0,
    .muted = 0x838AA0,
    .success = 0x4CC38A, .warning = 0xE5B34B, .error = 0xF27F78, .info = 0x8B9BFF,
    .taskbar = 0x12151E, .shadow = 0x000000, .shadow_alpha = 82,
    .input_bg = 0x0F1219, .cursor = 0xE8EAF1,
    .glass_tint = 0x1C2130, .glass_alpha = 255,
    .hairline = 0xFFFFFF, .hairline_alpha = 20,
    .menubar_tint = 0x12151E, .menubar_alpha = 255,
    .dock_tint = 0x12151E, .dock_alpha = 255,
    .panel_tint = 0x1C2130, .panel_alpha = 255,
    .window_alpha = 255,
    .term_green = 0x4CC38A,
    .is_dark = true
};

static const theme_t THEME_LIGHT = {
    .pane = 0xF4F5F8, .card = 0xF2F3F7, .field = 0xFFFFFF, .pop = 0xFFFFFF,
    .shelf = 0xF7F8FA, .hover2 = 0xE6E9F0,
    .line = 0xE8E8E9, .line2 = 0xD5D5D8,          /* ink 10 % / 18 % over the window */
    .tx3 = 0x6B7186,
    .wb = 0xD2D9E7, .wring = 0xFFFFFF, .wring_alpha = 140,
    .term = 0xFBFBFD, .scrim = 0xE1E5EE, .scrim_alpha = 178,
    .bg = 0xDDE2EC, .ground = 0xDDE2EC,
    .surface = 0xFFFFFF, .window_body = 0xFFFFFF, .winbar = 0xFFFFFF,
    .surface2 = 0xF2F3F7, .surface3 = 0xE6E9F0,
    .surface_alt = 0xF4F5F8, .raised = 0xF2F3F7, .raised2 = 0xE6E9F0,
    .border = 0xE8E8E9, .track = 0xD5D5D8,
    .hover = 0xF2F2F3,                            /* ink 5.5 % over the window */
    .text = 0x1A1D27, .ink = 0x1A1D27,
    .dim = 0x555B6E, .ink2 = 0x555B6E,
    .muted = 0x6B7186,
    .success = 0x1E8E5A, .warning = 0x8F6400, .error = 0xC6403A, .info = 0x4A58D9,
    .taskbar = 0xF7F8FA, .shadow = 0x1E2850, .shadow_alpha = 40,
    .input_bg = 0xFFFFFF, .cursor = 0x1A1D27,
    .glass_tint = 0xFFFFFF, .glass_alpha = 255,
    .hairline = 0x141828, .hairline_alpha = 26,
    .menubar_tint = 0xF7F8FA, .menubar_alpha = 255,
    .dock_tint = 0xF7F8FA, .dock_alpha = 255,
    .panel_tint = 0xFFFFFF, .panel_alpha = 255,
    .window_alpha = 255,
    .term_green = 0x1E8E5A,
    .is_dark = false
};

/* Accents: one per kind of Flow. */
typedef struct {
    const char *name;
    u32 d_ac, d_ink, d_tx;      /* Dusk: fill, text on fill, accent text */
    u32 l_ac, l_ink, l_tx;      /* Daylight */
} accent_t;

static const accent_t ACCENTS[TK_AC_COUNT] = {
    [TK_AC_CARE]    = { "Care",    0xFF8562, 0x2E1108, 0xFFA387,  0xC8461F, 0xFFFFFF, 0xB53C17 },
    [TK_AC_DEVELOP] = { "Develop", 0x8B9BFF, 0x10142E, 0xAAB6FF,  0x4A58D9, 0xFFFFFF, 0x3F4CC4 },
    [TK_AC_STUDY]   = { "Study",   0xE9B04F, 0x2B1C00, 0xF0C273,  0xA66300, 0xFFFFFF, 0x8F5500 },
    [TK_AC_CREATE]  = { "Create",  0xEE82AA, 0x33091C, 0xF5A0C0,  0xC43A72, 0xFFFFFF, 0xB02F64 },
    [TK_AC_FRESH]   = { "Fresh",   0x52C7B2, 0x052A24, 0x7ADBC9,  0x0F8573, 0xFFFFFF, 0x0C7262 },
};

/* What "Auto" shows before there is a photo to take a colour from. */
#define CD_AUTO_FILL    CD_CARE_FILL
#define CD_AUTO_SWATCH  0x8A99BAu

/* High contrast (Settings > Accessibility): Dusk, Daylight. */
typedef struct { u32 ink, ink2, ink3, win, ground, pane, card, hover, line, line2, success, warning, error; u8 hair, ring; } contrast_t;
static const contrast_t CONTRAST[2] = {
    { 0xFFFFFF, 0xE4E7EF, 0xC8CCD8, 0x05070B, 0x000000, 0x000000, 0x141821, 0x262C3B, 0xA3A9BA, 0xD0D4DF, 0x5FE0A0, 0xFFD060, 0xFF9A93, 120, 90 },
    { 0x000000, 0x1B1F2B, 0x323849, 0xFFFFFF, 0xD5DAE5, 0xF2F3F6, 0xE8EAF0, 0xD9DDE7, 0x444B60, 0x252A3A, 0x0B6B3F, 0x6E4A00, 0xA3241F, 140, 120 },
};
#endif

#endif
