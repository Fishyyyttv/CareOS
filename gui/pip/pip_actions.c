/* gui/pip/pip_actions.c -- action registry, permission gate, confirmation, audit log. */
#include "pip_actions.h"

static pip_action_t g_acts[PIP_ACT_MAX];
static u32  g_nacts;
static u32  g_grants = PIP_PERM_DEFAULT;
static pip_audit_t g_log[PIP_AUDIT_MAX];
static u32  g_log_n, g_log_head, g_seq;
static u32  (*g_now)(void);
static void (*g_sink)(const char *);
static bool g_pending;
static char g_pend_name[PIP_ACT_NAME];
static char g_pend_args[PIP_ACT_ARGS];

static u32 slen(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static void scopy(char *d, const char *s, u32 cap) {
    u32 i = 0;
    if (!cap) return;
    for (; s && s[i] && i + 1 < cap; i++) d[i] = s[i];
    d[i] = '\0';
}
static bool seq(const char *a, const char *b) { u32 i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void scat(char *d, const char *s, u32 cap) { u32 n = slen(d); scopy(d + n, s, cap > n ? cap - n : 0); }
static void ucat(char *d, u32 v, u32 cap) {
    char t[12], r[12]; u32 n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (u32 i = 0; i < n; i++) r[i] = t[n - 1 - i];
    r[n] = 0; scat(d, r, cap);
}

void pip_actions_init(u32 (*now_ms)(void), void (*sink)(const char *)) { g_now = now_ms; g_sink = sink; }
void pip_actions_reset(void) {
    g_nacts = 0; g_log_n = 0; g_log_head = 0; g_seq = 0; g_pending = false; g_grants = PIP_PERM_DEFAULT;
}

static bool name_ok(const char *n) {
    u32 l = slen(n);
    if (!l || l >= PIP_ACT_NAME) return false;
    for (u32 i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

bool pip_register_action(const char *name, const char *desc, const char *schema, u32 perm, bool confirm, pip_action_fn fn) {
    if (!name || !name_ok(name) || !fn || !desc) return false;
    if (pip_action_find(name)) return false;                 /* first registration wins */
    if (g_nacts >= PIP_ACT_MAX) return false;
    pip_action_t *a = &g_acts[g_nacts++];
    scopy(a->name, name, PIP_ACT_NAME);
    a->desc = desc; a->schema = schema ? schema : ""; a->perm = perm; a->confirm = confirm; a->fn = fn;
    return true;
}
bool pip_unregister_action(const char *name) {
    for (u32 i = 0; i < g_nacts; i++) if (seq(g_acts[i].name, name)) {
        for (u32 j = i + 1; j < g_nacts; j++) g_acts[j - 1] = g_acts[j];
        g_nacts--;
        return true;
    }
    return false;
}
u32 pip_action_count(void) { return g_nacts; }
const pip_action_t *pip_action_at(u32 i) { return i < g_nacts ? &g_acts[i] : NULL; }
const pip_action_t *pip_action_find(const char *name) {
    for (u32 i = 0; i < g_nacts; i++) if (seq(g_acts[i].name, name)) return &g_acts[i];
    return NULL;
}

u32 pip_grants(void) { return g_grants; }
void pip_set_grants(u32 mask) { g_grants = mask & ~PIP_PERM_NEVER; }

const char *pip_ar_name(pip_ar_t r) {
    switch (r) {
    case PIP_AR_OK: return "ok";               case PIP_AR_UNKNOWN: return "unknown";
    case PIP_AR_DENIED: return "denied";       case PIP_AR_BADARGS: return "badargs";
    case PIP_AR_NEEDS_CONFIRM: return "asked"; case PIP_AR_DECLINED: return "declined";
    case PIP_AR_FAILED: return "failed";       default: return "busy";
    }
}

static void audit(const char *name, const char *args, u32 perm, pip_ar_t r) {
    u32 slot = (g_log_head + g_log_n) % PIP_AUDIT_MAX;
    if (g_log_n == PIP_AUDIT_MAX) g_log_head = (g_log_head + 1) % PIP_AUDIT_MAX;
    else g_log_n++;
    pip_audit_t *e = &g_log[slot];
    e->seq = ++g_seq; e->ms = g_now ? g_now() : 0;
    scopy(e->name, name, PIP_ACT_NAME); scopy(e->args, args ? args : "", sizeof e->args);
    for (u32 i = 0; e->args[i]; i++) if (e->args[i] == '\n') e->args[i] = ' ';
    e->perm = perm; e->result = (u8)r;
    if (g_sink) {
        char line[160]; line[0] = 0;
        ucat(line, e->ms, sizeof line); scat(line, " ", sizeof line);
        scat(line, e->name, sizeof line); scat(line, " perm=", sizeof line); ucat(line, perm, sizeof line);
        scat(line, " ", sizeof line); scat(line, pip_ar_name(r), sizeof line);
        scat(line, " [", sizeof line); scat(line, e->args, sizeof line); scat(line, "]\n", sizeof line);
        g_sink(line);
    }
}

bool pip_arg_get(const char *args, const char *key, char *out, u32 cap) {
    u32 kl = slen(key);
    if (!args || !kl) return false;
    const char *p = args;
    while (*p) {
        while (*p == ' ' || *p == ';') p++;
        const char *s = p;
        while (*p && *p != '=' && *p != ';') p++;
        if (*p != '=') continue;
        u32 nl = (u32)(p - s);
        while (nl && s[nl - 1] == ' ') nl--;
        p++;
        while (*p == ' ') p++;
        const char *v = p;
        while (*p && *p != ';') p++;
        u32 vl = (u32)(p - v);
        while (vl && v[vl - 1] == ' ') vl--;
        if (nl == kl) {
            u32 i = 0; while (i < kl && s[i] == key[i]) i++;
            if (i == kl) {
                if (out && cap) { u32 n = vl < cap - 1 ? vl : cap - 1; for (u32 j = 0; j < n; j++) out[j] = v[j]; out[n] = 0; }
                return true;
            }
        }
    }
    return false;
}

bool pip_args_valid(const char *schema, const char *args, char *why, u32 cap) {
    if (!schema) return true;
    const char *p = schema;
    while (*p) {
        const char *s = p;
        while (*p && *p != ',' && *p != ':') p++;
        char key[24]; u32 kl = (u32)(p - s); if (kl >= sizeof key) kl = sizeof key - 1;
        for (u32 i = 0; i < kl; i++) key[i] = s[i];
        key[kl] = 0;
        bool req = false;
        while (*p && *p != ',') { if (*p == '!') req = true; p++; }
        if (*p == ',') p++;
        if (req && kl && !pip_arg_get(args, key, NULL, 0)) {
            if (why) { scopy(why, "missing argument \"", cap); scat(why, key, cap); scat(why, "\"", cap); }
            return false;
        }
    }
    return true;
}

static pip_ar_t run(const pip_action_t *a, const char *args, char *out, u32 cap) {
    if (out && cap) out[0] = 0;
    bool ok = a->fn(args ? args : "", out, cap);
    audit(a->name, args, a->perm, ok ? PIP_AR_OK : PIP_AR_FAILED);
    return ok ? PIP_AR_OK : PIP_AR_FAILED;
}

pip_ar_t pip_action_invoke(const char *name, const char *args, char *out, u32 cap) {
    if (out && cap) out[0] = 0;
    if (g_pending) {                                           /* one question at a time */
        if (out) scopy(out, "I'm still waiting for an answer to my last question.", cap);
        return PIP_AR_BUSY;
    }
    const pip_action_t *a = name ? pip_action_find(name) : NULL;
    if (!a) {
        audit(name ? name : "?", args, 0, PIP_AR_UNKNOWN);
        if (out) scopy(out, "I don't have an action with that name.", cap);
        return PIP_AR_UNKNOWN;
    }
    if ((a->perm & PIP_PERM_NEVER) || (a->perm & ~g_grants)) {
        audit(a->name, args, a->perm, PIP_AR_DENIED);
        if (out) { scopy(out, "I'm not allowed to do that: ", cap); scat(out, a->name, cap); scat(out, " needs a permission I haven't been given.", cap); }
        return PIP_AR_DENIED;
    }
    char why[48];
    if (!pip_args_valid(a->schema, args, why, sizeof why)) {
        audit(a->name, args, a->perm, PIP_AR_BADARGS);
        if (out) { scopy(out, "I can't run ", cap); scat(out, a->name, cap); scat(out, ": ", cap); scat(out, why, cap); scat(out, ".", cap); }
        return PIP_AR_BADARGS;
    }
    if (a->confirm || (a->perm & PIP_PERM_CONSEQUENTIAL)) {
        g_pending = true;
        scopy(g_pend_name, a->name, sizeof g_pend_name);
        scopy(g_pend_args, args ? args : "", sizeof g_pend_args);
        if (out) {
            scopy(out, "I'd like to run \"", cap); scat(out, a->name, cap); scat(out, "\" (", cap);
            scat(out, a->desc, cap); scat(out, ")", cap);
            if (args && args[0]) { scat(out, " with ", cap); scat(out, args, cap); }
            scat(out, ". Say yes to allow it or no to cancel.", cap);
        }
        audit(a->name, args, a->perm, PIP_AR_NEEDS_CONFIRM);
        return PIP_AR_NEEDS_CONFIRM;
    }
    return run(a, args, out, cap);
}

bool pip_action_pending(char *name, u32 cap) { if (g_pending && name) scopy(name, g_pend_name, cap); return g_pending; }
void pip_action_cancel_pending(void) { g_pending = false; }

pip_ar_t pip_action_confirm(bool yes, char *out, u32 cap) {
    if (out && cap) out[0] = 0;
    if (!g_pending) return PIP_AR_UNKNOWN;
    g_pending = false;
    const pip_action_t *a = pip_action_find(g_pend_name);
    if (!yes || !a) {
        audit(g_pend_name, g_pend_args, a ? a->perm : 0, PIP_AR_DECLINED);
        if (out) scopy(out, "Okay, I won't. Nothing changed.", cap);
        return PIP_AR_DECLINED;
    }
    /* grants may have changed while the question was open: check again */
    if ((a->perm & PIP_PERM_NEVER) || (a->perm & ~g_grants)) {
        audit(a->name, g_pend_args, a->perm, PIP_AR_DENIED);
        if (out) scopy(out, "That permission was withdrawn, so I didn't do it.", cap);
        return PIP_AR_DENIED;
    }
    return run(a, g_pend_args, out, cap);
}

u32 pip_audit_count(void) { return g_log_n; }
const pip_audit_t *pip_audit_at(u32 i) { return i < g_log_n ? &g_log[(g_log_head + i) % PIP_AUDIT_MAX] : NULL; }

u32 pip_audit_format(char *out, u32 cap, u32 max_lines) {
    out[0] = 0;
    u32 first = g_log_n > max_lines ? g_log_n - max_lines : 0;
    for (u32 i = first; i < g_log_n; i++) {
        const pip_audit_t *e = pip_audit_at(i);
        if (i > first) scat(out, "\n", cap);
        scat(out, "#", cap); ucat(out, e->seq, cap); scat(out, " ", cap); scat(out, e->name, cap);
        scat(out, " - ", cap); scat(out, pip_ar_name((pip_ar_t)e->result), cap);
    }
    return slen(out);
}

u32 pip_actions_describe(char *out, u32 cap) {
    out[0] = 0;
    if (!g_nacts) { scopy(out, "No apps have registered any actions yet.", cap); return slen(out); }
    scopy(out, "Actions I can run (apps register them):", cap);
    for (u32 i = 0; i < g_nacts; i++) {
        const pip_action_t *a = &g_acts[i];
        scat(out, "\n- ", cap); scat(out, a->name, cap); scat(out, ": ", cap); scat(out, a->desc, cap);
        if (a->perm & ~g_grants) scat(out, " (not permitted)", cap);
        else if (a->confirm || (a->perm & PIP_PERM_CONSEQUENTIAL)) scat(out, " (asks first)", cap);
    }
    return slen(out);
}
