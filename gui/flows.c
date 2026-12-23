/* gui/flows.c -- the Flow list: names, accents, Focus. */
#include "flows.h"

static const u8 DEFAULT_ACCENT[FLOW_MAX] = {
    TK_AC_DEVELOP, TK_AC_STUDY, TK_AC_CREATE, TK_AC_FRESH, TK_AC_CARE, TK_AC_DEVELOP
};

u32 flows_default_accent(u32 i) { return DEFAULT_ACCENT[i % FLOW_MAX]; }

void flows_init(flows_t *f) {
    kmemset(f, 0, sizeof *f);
    desks_init(&f->desks);
    desks_add(&f->desks);
    desks_add(&f->desks);
    desks_rename(&f->desks, 0, "Development");
    desks_rename(&f->desks, 1, "Study");
    desks_rename(&f->desks, 2, "Personal");
    for (u32 i = 0; i < 3; i++) f->accent[i] = DEFAULT_ACCENT[i];
    f->follow = true;
    f->ui_sounds = true;
    f->ver = 2;
}

bool flows_upgrade(flows_t *f) {
    static const char *const WAS[3] = { "Develop", "Study", "Create" }, *const IS[3] = { "Development", "Study", "Personal" };
    if (f->ver >= 2) return false;
    f->ver = 2;
    for (u32 i = 0; i < 3 && i < f->desks.count; i++)
        if (!kstrncmp(f->desks.names[i], WAS[i], DESK_NAME_MAX)) desks_rename(&f->desks, i, IS[i]);
    return true;
}

int flows_add(flows_t *f) {
    if (f->desks.count >= FLOW_MAX) return -1;
    int i = desks_add(&f->desks);
    if (i < 0) return -1;
    char name[8] = { 'F', 'l', 'o', 'w', ' ', (char)('1' + i), 0 };
    for (int k = 0; k < i; k++)                       /* that name is taken: the next one */
        if (!kstrncmp(f->desks.names[k], name, DESK_NAME_MAX)) { name[5]++; k = -1; }
    desks_rename(&f->desks, (u32)i, name);
    /* Prefer an accent no other Flow is using yet. */
    u32 pick = DEFAULT_ACCENT[i % FLOW_MAX];
    for (u32 a = 0; a < TK_AC_COUNT; a++) {
        u32 cand = (pick + a) % TK_AC_COUNT;
        bool used = false;
        for (int k = 0; k < i; k++) if (f->accent[k] == cand) used = true;
        if (!used) { pick = cand; break; }
    }
    f->accent[i] = (u8)pick;
    f->focus[i] = 0;
    return i;
}

bool flows_remove(flows_t *f, u32 i) {
    u32 n = f->desks.count;
    if (!desks_remove(&f->desks, i)) return false;
    for (u32 k = i; k + 1 < n; k++) { f->accent[k] = f->accent[k + 1]; f->focus[k] = f->focus[k + 1]; }
    f->accent[n - 1] = 0; f->focus[n - 1] = 0;
    return true;
}

u32 flows_serialize(const flows_t *f, char *out, u32 cap) {
    u32 n = 0;
    const char *head[5] = { "ver=2\n", f->follow ? "follow=1\n" : "follow=0\n", f->reduce_motion ? "motion=1\n" : "motion=0\n",
                            f->ui_sounds ? "sounds=1\n" : "sounds=0\n", f->care_key ? "carekey=1\n" : "carekey=0\n" };
    for (u32 h = 0; h < 5; h++)
        for (const char *p = head[h]; *p && n + 1 < cap; p++) out[n++] = *p;
    for (u32 i = 0; i < f->desks.count; i++) {
        u32 l = (u32)kstrlen(f->desks.names[i]);
        if (n + l + 6 > cap) break;
        out[n++] = (char)('0' + (f->accent[i] % 10));
        out[n++] = ' ';
        out[n++] = f->focus[i] ? '1' : '0';
        out[n++] = ' ';
        kmemcpy(out + n, f->desks.names[i], l); n += l;
        out[n++] = '\n';
    }
    if (n < cap) out[n] = 0;
    return n;
}

void flows_parse(flows_t *f, const char *text, u32 len) {
    flows_t def; flows_init(&def);
    flows_t got; kmemset(&got, 0, sizeof got);
    got.follow = true;
    got.ui_sounds = true;
    got.ver = 1;
    u32 i = 0, count = 0;
    while (i < len && count < FLOW_MAX) {
        char line[DESK_NAME_MAX * 2]; u32 n = 0;
        while (i < len && text[i] != '\n') { if (n < sizeof line - 1) line[n++] = text[i]; i++; }
        i++;
        line[n] = 0;
        while (n && line[n - 1] == '\r') line[--n] = 0;
        if (n == 0) continue;
        if (n == 5 && !kstrncmp(line, "ver=", 4)) { got.ver = line[4] > '1' && line[4] <= '9' ? 2 : 1; continue; }
        if (n == 8 && !kstrncmp(line, "follow=", 7)) { got.follow = line[7] != '0'; continue; }
        if (n == 8 && !kstrncmp(line, "motion=", 7)) { got.reduce_motion = line[7] == '1'; continue; }
        if (n == 8 && !kstrncmp(line, "sounds=", 7)) { got.ui_sounds = line[7] != '0'; continue; }
        if (n == 9 && !kstrncmp(line, "carekey=", 8)) { got.care_key = line[8] == '1'; continue; }
        /* "<accent digit> <focus digit> <name>" */
        if (n < 5 || line[0] < '0' || line[0] > '9' || line[1] != ' ' ||
            (line[2] != '0' && line[2] != '1') || line[3] != ' ') continue;
        if (count == 0) desks_init(&got.desks); else if (desks_add(&got.desks) < 0) break;
        desks_rename(&got.desks, count, line + 4);
        u32 a = (u32)(line[0] - '0');
        got.accent[count] = (u8)(a < TK_AC_COUNT ? a : flows_default_accent(count));
        got.focus[count] = line[2] == '1';
        count++;
    }
    if (!count) {
        def.follow = got.follow; def.reduce_motion = got.reduce_motion;
        def.ui_sounds = got.ui_sounds; def.care_key = got.care_key;
    }
    *f = count ? got : def;
}
