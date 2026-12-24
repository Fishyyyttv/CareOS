/* apps/settings_index.c -- Settings sections and search (pure). */
#include "settings_index.h"

const settings_section_t SETTINGS_SECTIONS[SET_COUNT] = {
    { "Network",       "wi-fi wifi ethernet internet ip address router gateway dns dhcp link speed diagnostics" },
    { "Display",       "resolution screen brightness dim pointer mouse speed sensitivity night light warm blue light sunset widgets widget clock visualizer" },
    { "Appearance",    "theme light dark auto dusk daylight wallpaper background picture photo accent colour color colors font" },
    { "Sound",         "audio speaker beep volume mute system sounds effects" },
    { "Notifications", "do not disturb dnd focus alerts toasts clear" },
    { "Date & time",   "clock 24-hour hour time zone region utc" },
    { "Accounts",      "user password avatar display name administrator profile sign" },
    { "Storage",       "disk space ext2 free used drive set up format" },
    { "Flows",         "flow workspace desktops focus later rename accent" },
    { "Keyboard",      "care key super ctrl space shortcuts keys home snap tile" },
    { "Accessibility", "reduce motion animation transparency blur" },
    { "Pip",           "assistant companion helper pet tips suggestions animations character show hide reset enable disable"  },
    { "Default apps",  "browser web firefox links pages open with" },
    { "Updates",       "update upgrade new release system package repository" },
    { "About",         "careos version cpu processor memory ram hardware system fast boot startup uptime" },
};

/* Sidebar order (the canvas order; Sound and Accounts, which the canvas has no
 * page for, sit next to their neighbours: Sound after Display, Accounts before
 * Updates). */
const u32 SETTINGS_ORDER[SET_COUNT] = {
    SET_APPEARANCE, SET_DISPLAY, SET_SOUND, SET_NETWORK, SET_FLOWS, SET_KEYBOARD,
    SET_NOTIFY, SET_PIP, SET_ACCESS, SET_APPS, SET_STORAGE, SET_DATETIME, SET_ACCOUNTS,
    SET_UPDATES, SET_ABOUT
};

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Case-insensitive search for word[0..n) in hay. */
static bool contains_word(const char *hay, const char *word, u32 n) {
    for (; *hay; hay++) {
        u32 k = 0;
        while (k < n && hay[k] && lower(hay[k]) == lower(word[k])) k++;
        if (k == n) return true;
    }
    return false;
}

bool settings_section_matches(u32 section, const char *query) {
    if (section >= SET_COUNT) return false;
    if (!query) return true;
    const settings_section_t *s = &SETTINGS_SECTIONS[section];
    const char *p = query;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        u32 n = 0;
        while (p[n] && p[n] != ' ') n++;
        if (!contains_word(s->title, p, n) && !contains_word(s->keywords, p, n)) return false;
        p += n;
    }
    return true;
}

u32 settings_filter(const char *query, u32 *out, u32 max) {
    u32 n = 0;
    for (u32 i = 0; i < SET_COUNT; i++) {
        if (!settings_section_matches(i, query)) continue;
        if (out && n < max) out[n] = i;
        n++;
    }
    return n;
}

int version_compare(const char *a, const char *b) {
    if (*a == 'v' || *a == 'V') a++;
    if (*b == 'v' || *b == 'V') b++;
    while (*a || *b) {
        u32 x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (u32)(*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (u32)(*b++ - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++; else if (*a) return 0;
        if (*b == '.') b++; else if (*b) return 0;
    }
    return 0;
}
