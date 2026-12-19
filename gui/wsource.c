/* gui/wsource.c -- the system data widgets can show (wsource.h). */
#include "wsource.h"
#include "theme.h"
#include "perf.h"
#include "pip/pip.h"
#include "pip/pip_chat.h"
#include "../apps/media_play.h"
#include "../kernel/ext2.h"
#include "../kernel/spectrum.h"
#include "../include/audio_mixer.h"

extern void term_ip_to_str(u32 ip, char *out);

enum {
    N_HH, N_H, N_MM, N_SS, N_AMPM, N_HOUR, N_MINUTE, N_SECOND, N_TIME,
    N_DAY, N_MONTH, N_MONTH_S, N_MONTH_N, N_YEAR, N_WDAY, N_WDAY_S,
    N_M_TITLE, N_M_NONE, N_M_LEN, N_M_LEN_T, N_M_PLAYING, N_M_ACTIVE, N_M_POS, N_M_POS_T,
    N_VOLUME, N_MUTED, N_SPECTRUM,
    N_CPU, N_RAM, N_RAM_USED, N_RAM_ALL, N_TASKS, N_DISK, N_HAS_DISK, N_UPTIME, N_USER,
    N_NET_UP, N_NET_IP, N_BAT_PRESENT, N_BAT_LEVEL,
    N_FLOW, N_FLOW_NAME, N_FLOW_COLOR, N_FLOW_COUNT, N_FLOWS,
    N_NOTE_COUNT, N_NOTE_UNREAD, N_NOTES,
    N_PIP_MOOD, N_PIP_REPLY, N_PIP_BUSY
};
static const struct { const char *name; u8 src, id; } NAMES[] = {
    { "time.hh", WS_MIN, N_HH }, { "time.h", WS_MIN, N_H }, { "time.mm", WS_MIN, N_MM }, { "time.ss", WS_SEC, N_SS }, { "time.ampm", WS_MIN, N_AMPM },
    { "time.hour", WS_MIN, N_HOUR }, { "time.minute", WS_MIN, N_MINUTE }, { "time.second", WS_SEC, N_SECOND }, { "time.text", WS_MIN, N_TIME },
    { "date.day", WS_MIN, N_DAY }, { "date.month", WS_MIN, N_MONTH }, { "date.month_short", WS_MIN, N_MONTH_S }, { "date.month_number", WS_MIN, N_MONTH_N },
    { "date.year", WS_MIN, N_YEAR }, { "date.weekday", WS_MIN, N_WDAY }, { "date.weekday_short", WS_MIN, N_WDAY_S },
    { "media.title", WS_MEDIA, N_M_TITLE }, { "media.artist", WS_MEDIA, N_M_NONE }, { "media.art", WS_MEDIA, N_M_NONE }, { "media.lyrics", WS_MEDIA, N_M_NONE },
    { "media.length", WS_MEDIA, N_M_LEN }, { "media.length_text", WS_MEDIA, N_M_LEN_T }, { "media.playing", WS_MEDIA, N_M_PLAYING }, { "media.active", WS_MEDIA, N_M_ACTIVE },
    { "media.position", WS_PLAYED, N_M_POS }, { "media.position_text", WS_PLAYED, N_M_POS_T },
    { "audio.volume", WS_VOLUME, N_VOLUME }, { "audio.muted", WS_VOLUME, N_MUTED }, { "audio.spectrum", WS_SPECTRUM, N_SPECTRUM },
    { "sys.cpu", WS_CPU, N_CPU }, { "sys.ram", WS_RAM, N_RAM }, { "sys.ram_used", WS_RAM, N_RAM_USED }, { "sys.ram_total", WS_RAM, N_RAM_ALL },
    { "sys.tasks", WS_CPU, N_TASKS }, { "sys.disk", WS_DISK, N_DISK }, { "sys.has_disk", WS_DISK, N_HAS_DISK }, { "sys.uptime", WS_MIN, N_UPTIME }, { "sys.user", WS_MIN, N_USER },
    { "net.up", WS_NET, N_NET_UP }, { "net.ip", WS_NET, N_NET_IP },
    { "battery.present", WS_MIN, N_BAT_PRESENT }, { "battery.level", WS_MIN, N_BAT_LEVEL },
    { "flow.current", WS_FLOW, N_FLOW }, { "flow.name", WS_FLOW, N_FLOW_NAME }, { "flow.color", WS_FLOW, N_FLOW_COLOR }, { "flow.count", WS_FLOW, N_FLOW_COUNT }, { "flow.list", WS_FLOW, N_FLOWS },
    { "notifications.count", WS_NOTES, N_NOTE_COUNT }, { "notifications.unread", WS_NOTES, N_NOTE_UNREAD }, { "notifications.list", WS_NOTES, N_NOTES },
    { "pip.mood", WS_PIP, N_PIP_MOOD }, { "pip.reply", WS_PIP, N_PIP_REPLY }, { "pip.busy", WS_PIP, N_PIP_BUSY },
};
#define NNAMES (sizeof NAMES / sizeof NAMES[0])
#define NOTES_MAX 8

static const char *const MONTH[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char *const WDAY[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };

/* What the sources read when they were last looked at. */
static rtc_time_t     s_t;
static media_status_t s_media;
static u8             s_spec[SPECTRUM_BANDS];
static notify_item_t  s_note[NOTES_MAX];
static u32            s_notes, s_cpu, s_fft_us;
static struct { u32 sig, next; bool seen; } s_src[WS_COUNT];

static const char *const F_FLOW[] = { "name", "color", "current", 0 };
static const char *const F_NOTE[] = { "title", "body", "app", "when", "unread", 0 };
static int find_name(const char *name) { for (u32 i = 0; i < NNAMES; i++) if (!kstrcmp(NAMES[i].name, name)) return (int)i; return -1; }
static bool one_of(const char *const *f, const char *s) { for (; *f; f++) if (!kstrcmp(*f, s)) return true; return false; }

int wsource_of(const char *name, const char *field) {
    int i = find_name(name);
    if (i < 0) return !field[0] && look_find(name) >= 0 ? WS_THEME : -1;
    bool list = NAMES[i].id == N_SPECTRUM || NAMES[i].id == N_FLOWS || NAMES[i].id == N_NOTES;
    if (!field[0]) return NAMES[i].src;
    if (!list) return -1;
    if (!kstrcmp(field, "count") || (NAMES[i].id == N_FLOWS && one_of(F_FLOW, field)) || (NAMES[i].id == N_NOTES && one_of(F_NOTE, field))) return NAMES[i].src;
    return -1;
}

static void clock_text(cw_val *o, u32 s) {
    char b[16];
    if (s >= 3600) ksprintf(b, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60); else ksprintf(b, "%u:%02u", s / 60, s % 60);
    cw_set_text(o, b);
}
static void short_text(cw_val *o, const char *s) { char b[4] = { s[0], s[1], s[2], 0 }; cw_set_text(o, b); }
static void color_val(cw_val *o, u32 c) { cw_set_num(o, (i32)(c & 0xFFFFFFu)); }
static u32 flow_color(u32 d) { return theme_accent_color(wm_flow_accent(d), g_theme->is_dark); }
static u32 ram_pct(void) { return (u32)((u64)kmem_used() * 100u / (u64)kheap_size()); }

static bool theme_val(const char *name, cw_val *o) {
    theme_value_t v;
    if (!theme_get(name, &v)) return false;
    if (v.type == LT_TEXT) cw_set_text(o, v.text ? v.text : "");
    else if (v.type == LT_COLOR) color_val(o, (u32)v.num);
    else cw_set_num(o, v.type == LT_RATIO ? v.num / 10 : v.num);             /* a share counts in percent */
    return true;
}

bool wsource_get(const char *name, i32 index, const char *field, cw_val *o) {
    int n = find_name(name);
    if (n < 0) return theme_val(name, o);
    const careos_settings_t *cfg = settings_get();
    bool h24 = cfg && cfg->clock_24h;
    i32 h = s_t.hour, h12 = h % 12 ? h % 12 : 12;
    u32 pct = 0; char b[64];
    bool count = index < 0 && !kstrcmp(field, "count");
    switch (NAMES[n].id) {
    case N_HH:      ksprintf(b, "%02d", (int)(h24 ? h : h12)); cw_set_text(o, b); break;
    case N_H:       if (h24) { ksprintf(b, "%02d", (int)h); cw_set_text(o, b); } else cw_set_num(o, h12); break;
    case N_MM:      ksprintf(b, "%02d", (int)s_t.minute); cw_set_text(o, b); break;
    case N_SS:      ksprintf(b, "%02d", (int)s_t.second); cw_set_text(o, b); break;
    case N_AMPM:    cw_set_text(o, h24 ? "" : h >= 12 ? "PM" : "AM"); break;
    case N_HOUR:    cw_set_num(o, h); break;
    case N_MINUTE:  cw_set_num(o, s_t.minute); break;
    case N_SECOND:  cw_set_num(o, s_t.second); break;
    case N_TIME:
        if (h24) ksprintf(b, "%02d:%02d", (int)h, (int)s_t.minute); else ksprintf(b, "%d:%02d %s", (int)h12, (int)s_t.minute, h >= 12 ? "PM" : "AM");
        cw_set_text(o, b); break;
    case N_DAY:     cw_set_num(o, s_t.day); break;
    case N_MONTH:   cw_set_text(o, MONTH[(s_t.month + 11) % 12]); break;
    case N_MONTH_S: short_text(o, MONTH[(s_t.month + 11) % 12]); break;
    case N_MONTH_N: cw_set_num(o, s_t.month); break;
    case N_YEAR:    cw_set_num(o, s_t.year); break;
    case N_WDAY:    cw_set_text(o, WDAY[clock_day_of_week(s_t.year, s_t.month ? s_t.month : 1, s_t.day) % 7]); break;
    case N_WDAY_S:  short_text(o, WDAY[clock_day_of_week(s_t.year, s_t.month ? s_t.month : 1, s_t.day) % 7]); break;
    case N_M_TITLE: cw_set_text(o, s_media.active ? s_media.title : ""); break;
    case N_M_NONE:  cw_set_text(o, ""); break;                                /* the player does not know it yet */
    case N_M_LEN:   cw_set_num(o, s_media.active ? (i32)s_media.len_s : 0); break;
    case N_M_LEN_T: clock_text(o, s_media.active ? s_media.len_s : 0); break;
    case N_M_PLAYING: cw_set_num(o, s_media.active && !s_media.paused && !s_media.loading); break;
    case N_M_ACTIVE: cw_set_num(o, s_media.active); break;
    case N_M_POS:   cw_set_num(o, s_media.active ? (i32)s_media.pos_s : 0); break;
    case N_M_POS_T: clock_text(o, s_media.active ? s_media.pos_s : 0); break;
    case N_VOLUME:  cw_set_num(o, audio_master_get()); break;
    case N_MUTED:   cw_set_num(o, audio_master_muted()); break;
    case N_SPECTRUM:
        if (count) cw_set_num(o, SPECTRUM_BANDS); else cw_set_num(o, index >= 0 && index < SPECTRUM_BANDS ? s_spec[index] : 0);
        break;
    case N_CPU:     cw_set_num(o, (i32)s_cpu); break;
    case N_RAM:     cw_set_num(o, (i32)ram_pct()); break;
    case N_RAM_USED: cw_set_num(o, (i32)(kmem_used() >> 20)); break;
    case N_RAM_ALL: cw_set_num(o, (i32)(kheap_size() >> 20)); break;
    case N_TASKS:   cw_set_num(o, (i32)task_count_active()); break;
    case N_DISK:    cw_set_num(o, ext2_usage(&pct) ? (i32)pct : 0); break;
    case N_HAS_DISK: cw_set_num(o, ext2_usage(&pct)); break;
    case N_UPTIME: {
        u32 m = timer_ms() / 60000u;
        if (m >= 60) ksprintf(b, "%u h %u min", m / 60, m % 60); else ksprintf(b, "%u min", m);
        cw_set_text(o, b); break; }
    case N_USER:    cw_set_text(o, user_current_name()); break;
    case N_NET_UP:  cw_set_num(o, net_is_up()); break;
    case N_NET_IP:  b[0] = 0; if (net_is_up()) term_ip_to_str(net_get_ip(), b); cw_set_text(o, b); break;
    case N_BAT_PRESENT: case N_BAT_LEVEL: cw_set_num(o, 0); break;            /* CareOS has no battery driver */
    case N_FLOW:    cw_set_num(o, (i32)g_current_desktop); break;
    case N_FLOW_NAME: cw_set_text(o, wm_desktop_name(g_current_desktop)); break;
    case N_FLOW_COLOR: color_val(o, flow_color(g_current_desktop)); break;
    case N_FLOW_COUNT: cw_set_num(o, (i32)wm_desktop_count()); break;
    case N_FLOWS:
        if (count) { cw_set_num(o, (i32)wm_desktop_count()); break; }
        if (index < 0 || index >= (i32)wm_desktop_count()) return false;
        if (!kstrcmp(field, "color")) color_val(o, flow_color((u32)index));
        else if (!kstrcmp(field, "current")) cw_set_num(o, (u32)index == g_current_desktop);
        else cw_set_text(o, wm_desktop_name((u32)index));
        break;
    case N_NOTE_COUNT: cw_set_num(o, (i32)notify_count()); break;
    case N_NOTE_UNREAD: cw_set_num(o, (i32)notify_unread_count()); break;
    case N_NOTES: {
        if (count) { cw_set_num(o, (i32)s_notes); break; }
        if (index < 0 || index >= (i32)s_notes) return false;
        const notify_item_t *it = &s_note[index];
        if (!kstrcmp(field, "unread")) cw_set_num(o, it->unread);
        else cw_set_text(o, !kstrcmp(field, "body") ? it->body : !kstrcmp(field, "app") ? it->app_name : !kstrcmp(field, "when") ? it->when : it->title);
        break; }
    case N_PIP_MOOD: cw_set_text(o, pip_mood_label(pip_mood())); break;
    case N_PIP_REPLY: {
        const pip_msg_t *m = NULL;
        for (u32 i = pip_chat_count(); i-- && !m;) if (pip_chat_get(i) && pip_chat_get(i)->pip) m = pip_chat_get(i);
        cw_set_text(o, m ? m->text : ""); break; }
    case N_PIP_BUSY: cw_set_num(o, pip_chat_busy()); break;
    default: return false;
    }
    return true;
}

/* ---- Has it changed? --------------------------------------------------------------- */
static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }
static u32 mix_s(u32 h, const char *s) { while (*s) h = mix(h, (u8)*s++); return mix(h, 0); }

/* The bars follow what the speakers play now; once they have come down, there is nothing to do. */
static bool spectrum_look(u32 now) {
    static i16 pcm[SPECTRUM_N];
    static u32 last;
    u8 to[SPECTRUM_BANDS], was[SPECTRUM_BANDS];
    u32 dt = now - last; last = now;
    u64 t0 = perf_now_us();
    if (audio_tap(pcm, SPECTRUM_N)) spectrum_bands(pcm, to); else kmemset(to, 0, sizeof to);
    kmemcpy(was, s_spec, sizeof was);
    spectrum_smooth(s_spec, to, dt > 200 ? 33 : dt);
    s_fft_us = (u32)(perf_now_us() - t0);
    for (u32 i = 0; i < SPECTRUM_BANDS; i++) if (was[i] != s_spec[i]) return true;
    return false;
}
u32 wsource_fft_us(void) { return s_fft_us; }

u32 wsource_poll(u32 used, u32 now) {
    /* How long until each is looked at again, in ms. */
    static const u16 PACE[WS_COUNT] = { 100, 1000, 100, 200, 50, 32, 1000, 1000, 5000, 1000, 32, 250, 100, 0, 0 };    /* 32: every second beat */
    static bool timed; static u32 timed_at;
    u32 out = 0; timed = false;
    for (u32 i = 0; i < WS_COUNT; i++) {
        if (!(used >> i & 1) || i == WS_STATE) continue;
        if (s_src[i].seen && (i32)(now - s_src[i].next) < 0) continue;
        s_src[i].next = now + PACE[i];
        u32 h = 2166136261u;
        if (i == WS_SEC || i == WS_MIN) {
            if (!timed || timed_at != now) { clock_read_local(&s_t); timed = true; timed_at = now; }
            h = mix(mix(h, s_t.minute), (u32)s_t.hour << 16 | (u32)s_t.day << 8 | s_t.month);
            if (i == WS_SEC) h = mix(h, s_t.second);
            else { const careos_settings_t *cfg = settings_get(); h = mix(h, cfg ? cfg->clock_24h : 0); }
        }
        switch (i) {
        case WS_MEDIA: case WS_PLAYED:
            media_status(&s_media);
            h = i == WS_PLAYED ? mix(h, s_media.active ? s_media.pos_s + 1 : 0)
                               : mix_s(mix(mix(h, (u32)s_media.active | (u32)s_media.paused << 1 | (u32)s_media.loading << 2), s_media.len_s), s_media.title);
            break;
        case WS_VOLUME: h = mix(h, (u32)audio_master_get() | (u32)audio_master_muted() << 8); break;
        case WS_SPECTRUM: h = spectrum_look(now) ? s_src[i].sig + 1 : s_src[i].sig; break;
        case WS_CPU:    s_cpu = perf_cpu_busy_pct(); h = mix(mix(h, s_cpu), task_count_active()); break;
        case WS_RAM:    h = mix(mix(h, ram_pct()), kmem_used() >> 20); break;
        case WS_DISK:   { u32 p = 0; h = mix(mix(h, ext2_usage(&p)), p); } break;
        case WS_NET:    h = mix(mix(h, net_is_up()), net_get_ip()); break;
        case WS_FLOW:
            h = mix(mix(h, g_current_desktop), g_theme->is_dark);
            for (u32 d = 0; d < wm_desktop_count(); d++) h = mix_s(mix(h, wm_flow_accent(d)), wm_desktop_name(d));
            break;
        case WS_NOTES:
            s_notes = notify_items(s_note, NOTES_MAX);
            h = mix(mix(h, notify_count()), notify_unread_count());
            for (u32 k = 0; k < s_notes; k++) h = mix_s(mix(h, s_note[k].id << 1 | s_note[k].unread), s_note[k].when);
            break;
        case WS_PIP:    h = mix(mix(mix(h, pip_chat_serial()), pip_chat_busy()), (u32)pip_mood()); break;
        case WS_THEME:  h = mix(h, theme_generation()); break;
        default: break;
        }
        if (!s_src[i].seen || h != s_src[i].sig) out |= 1u << i;
        s_src[i].seen = true; s_src[i].sig = h;
    }
    return out;
}

u32  wsource_note_id(u32 i) { return i < s_notes ? s_note[i].id : 0; }
void wsource_forget(void) { kmemset(s_src, 0, sizeof s_src); }
