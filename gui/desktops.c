/* gui/desktops.c -- virtual desktop list. */
#include "desktops.h"

static void default_name(char *out, u32 i) {
    out[0] = 'D'; out[1] = 'e'; out[2] = 's'; out[3] = 'k'; out[4] = 't'; out[5] = 'o'; out[6] = 'p'; out[7] = ' ';
    out[8] = (char)('1' + (i % 9));
    out[9] = 0;
}

void desks_init(desks_t *d) {
    kmemset(d, 0, sizeof *d);
    d->count = 1;
    default_name(d->names[0], 0);
}

int desks_add(desks_t *d) {
    if (d->count >= DESK_MAX) return -1;
    u32 i = d->count++;
    default_name(d->names[i], i);
    return (int)i;
}

bool desks_remove(desks_t *d, u32 i) {
    if (d->count <= 1 || i >= d->count) return false;
    for (u32 k = i; k + 1 < d->count; k++) kmemcpy(d->names[k], d->names[k + 1], DESK_NAME_MAX);
    d->count--;
    kmemset(d->names[d->count], 0, DESK_NAME_MAX);
    return true;
}

bool desks_rename(desks_t *d, u32 i, const char *s) {
    if (i >= d->count) return false;
    while (*s == ' ') s++;
    char tmp[DESK_NAME_MAX]; u32 n = 0;
    for (; *s && n < DESK_NAME_MAX - 1; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 32 || c == 127) continue;            /* no control characters or newlines */
        tmp[n++] = (char)c;
    }
    while (n && tmp[n - 1] == ' ') n--;
    tmp[n] = 0;
    if (n == 0) default_name(d->names[i], i);
    else kmemcpy(d->names[i], tmp, n + 1);
    return true;
}

const char *desks_name(const desks_t *d, u32 i) { return i < d->count ? d->names[i] : ""; }

u32 desks_step(const desks_t *d, u32 cur, int dir) {
    if (dir > 0) return cur + 1 < d->count ? cur + 1 : cur;
    if (dir < 0) return cur > 0 ? cur - 1 : cur;
    return cur;
}

u32 desks_hue(u32 i) { return (i * 47u) % 360u; }

u32 desks_serialize(const desks_t *d, char *out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < d->count; i++) {
        u32 l = (u32)kstrlen(d->names[i]);
        if (n + l + 2 > cap) break;
        kmemcpy(out + n, d->names[i], l); n += l;
        out[n++] = '\n';
    }
    if (n < cap) out[n] = 0;
    return n;
}

void desks_parse(desks_t *d, const char *text, u32 len) {
    desks_init(d);
    u32 i = 0; bool first = true;
    while (i < len) {
        char line[DESK_NAME_MAX * 2]; u32 n = 0;
        while (i < len && text[i] != '\n') { if (n < sizeof line - 1) line[n++] = text[i]; i++; }
        i++;
        line[n] = 0;
        while (n && line[n - 1] == '\r') line[--n] = 0;
        if (first) { desks_rename(d, 0, line); first = false; }
        else {
            if (d->count >= DESK_MAX) break;
            int k = desks_add(d);
            if (k >= 0) desks_rename(d, (u32)k, line);
        }
    }
}
