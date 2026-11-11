/* gui/pip/pip_diag.c -- crash-report parsing and plain-language diagnosis. */
#include "pip_diag.h"

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, u32 n, u32 cap) {
    u32 i = 0;
    if (!cap) return;
    for (; i < n && s[i] && i + 1 < cap; i++) d[i] = s[i];
    d[i] = 0;
}
static void scat(char *d, const char *s, u32 cap) { u32 n = slen(d); scopy(d + n, s, 0xffffffffu, cap > n ? cap - n : 0); }
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool has(const char *h, const char *needle) {
    u32 nl = slen(needle);
    for (u32 i = 0; h[i]; i++) {
        u32 k = 0;
        while (k < nl && h[i + k] && lc(h[i + k]) == lc(needle[k])) k++;
        if (k == nl) return true;
    }
    return false;
}
static bool key_is(const char *k, u32 kl, const char *alts) {
    /* alts: "a|b|c" */
    const char *p = alts;
    while (*p) {
        const char *s = p;
        while (*p && *p != '|') p++;
        u32 l = (u32)(p - s);
        if (l == kl) { u32 i = 0; while (i < l && lc(k[i]) == s[i]) i++; if (i == l) return true; }
        if (*p == '|') p++;
    }
    return false;
}

void pip_diag_parse(const char *text, pip_crash_t *o) {
    o->proc[0] = o->reason[0] = o->rip[0] = o->addr[0] = o->frame[0] = 0;
    o->nframes = 0; o->kind = PD_UNKNOWN;
    const char *p = text ? text : "";
    while (*p) {
        const char *ls = p;
        while (*p && *p != '\n') p++;
        const char *le = p;
        if (*p == '\n') p++;
        while (ls < le && (*ls == ' ' || *ls == '\t' || *ls == '\r')) ls++;
        while (le > ls && (le[-1] == '\r' || le[-1] == ' ')) le--;
        if (ls >= le) continue;
        u32 ll = (u32)(le - ls);
        if (*ls == '#' || (ll > 3 && lc(ls[0]) == 'a' && lc(ls[1]) == 't' && ls[2] == ' ') ||
            (ll > 3 && lc(ls[0]) == 'b' && lc(ls[1]) == 't' && ls[2] == ':')) {
            if (!o->nframes) {
                const char *f = ls;
                if (*f == '#') { f++; while (*f >= '0' && *f <= '9') f++; while (f < le && (*f == ' ' || *f == ':')) f++; }
                else if (f[0] == 'a' || f[0] == 'A') f += 3; else f += 3;
                while (f < le && *f == ' ') f++;
                scopy(o->frame, f, (u32)(le - f), sizeof o->frame);
            }
            o->nframes++;
            continue;
        }
        const char *c = ls;
        while (c < le && *c != ':' && *c != '=') c++;
        if (c >= le) continue;
        u32 kl = (u32)(c - ls);
        while (kl && ls[kl - 1] == ' ') kl--;
        const char *v = c + 1;
        while (v < le && *v == ' ') v++;
        u32 vl = (u32)(le - v);
        if (key_is(ls, kl, "process|app|name|program")) scopy(o->proc, v, vl, sizeof o->proc);
        else if (key_is(ls, kl, "signal|reason|fault|exception|error|message|cause")) { if (!o->reason[0]) scopy(o->reason, v, vl, sizeof o->reason); }
        else if (key_is(ls, kl, "rip|ip|pc")) scopy(o->rip, v, vl, sizeof o->rip);
        else if (key_is(ls, kl, "address|cr2|fault address|fault_addr|addr")) scopy(o->addr, v, vl, sizeof o->addr);
    }
    /* classify */
    const char *r = o->reason;
    bool addr_small = false;
    if (o->addr[0]) {
        const char *a = o->addr;
        if (a[0] == '0' && (a[1] == 'x' || a[1] == 'X')) a += 2;
        while (*a == '0') a++;
        u32 digs = 0; while ((a[digs] >= '0' && a[digs] <= '9') || (lc(a[digs]) >= 'a' && lc(a[digs]) <= 'f')) digs++;
        addr_small = digs <= 3;               /* below 0x1000 */
    }
    if (has(r, "stack overflow") || has(r, "stack guard") || has(r, "double fault")) o->kind = PD_STACK_OVERFLOW;
    else if (has(r, "out of memory") || has(r, "oom") || has(r, "alloc") || has(r, "heap exhaust")) o->kind = PD_OOM;
    else if (has(r, "divide") || has(r, "div by zero") || has(r, "sigfpe") || has(r, "#de")) o->kind = PD_DIV_ZERO;
    else if (has(r, "invalid opcode") || has(r, "illegal instruction") || has(r, "sigill") || has(r, "#ud")) o->kind = PD_BAD_OPCODE;
    else if (has(r, "general protection") || has(r, "protection") || has(r, "#gp")) o->kind = PD_PROTECTION;
    else if (has(r, "abort") || has(r, "assert") || has(r, "panic")) o->kind = PD_ABORT;
    else if (has(r, "hang") || has(r, "watchdog") || has(r, "not responding")) o->kind = PD_HANG;
    else if (has(r, "page fault") || has(r, "segv") || has(r, "segmentation") || o->addr[0]) o->kind = addr_small ? PD_NULL_DEREF : PD_BAD_POINTER;
}

u32 pip_diag_explain(const pip_crash_t *c, char *out, u32 cap) {
    out[0] = 0;
    scat(out, c->proc[0] ? c->proc : "The program", cap);
    scat(out, " stopped because ", cap);
    switch (c->kind) {
    case PD_NULL_DEREF:     scat(out, "it tried to use an empty (null) pointer -- a bug in the program, not something you did.", cap); break;
    case PD_BAD_POINTER:    scat(out, "it touched memory it doesn't own. That is a bug in the program, often triggered by unusual input.", cap); break;
    case PD_STACK_OVERFLOW: scat(out, "it ran out of stack space, usually from endless recursion or a very deeply nested page or file.", cap); break;
    case PD_OOM:            scat(out, "the system ran out of memory. Closing other windows before reopening it may help.", cap); break;
    case PD_DIV_ZERO:       scat(out, "it divided by zero.", cap); break;
    case PD_BAD_OPCODE:     scat(out, "it tried to run something that isn't valid code, which points to memory corruption.", cap); break;
    case PD_PROTECTION:     scat(out, "it broke a CPU protection rule (a general protection fault).", cap); break;
    case PD_ABORT:          scat(out, "it hit an internal check that failed and shut itself down on purpose.", cap); break;
    case PD_HANG:           scat(out, "it stopped responding and was ended.", cap); break;
    default:                scat(out, "of an error I can't classify from this report.", cap); break;
    }
    if (c->reason[0]) { scat(out, "\nReported: ", cap); scat(out, c->reason, cap); }
    if (c->addr[0]) { scat(out, "\nAddress: ", cap); scat(out, c->addr, cap); }
    if (c->rip[0]) { scat(out, "\nAt: ", cap); scat(out, c->rip, cap); }
    if (c->frame[0]) { scat(out, "\nTop of the trace: ", cap); scat(out, c->frame, cap); }
    scat(out, "\nI can only read the report; I can't fix the program. If it happens again, keep the report file.", cap);
    return slen(out);
}

bool pip_diag_name_split(const char *file, char *proc, u32 pcap, char *stamp, u32 scap) {
    u32 n = slen(file);
    if (n < 7 || file[n - 4] != '.' || lc(file[n - 3]) != 't' || lc(file[n - 2]) != 'x' || lc(file[n - 1]) != 't') return false;
    u32 dash = 0; bool found = false;
    for (u32 i = n - 4; i-- > 0;) if (file[i] == '-') { dash = i; found = true; break; }
    if (!found || dash == 0 || dash + 1 >= n - 4) return false;
    scopy(proc, file, dash, pcap);
    scopy(stamp, file + dash + 1, n - 4 - dash - 1, scap);
    return true;
}

bool pip_diag_proc_matches(const char *proc, const char *want) {
    if (!want[0]) return true;
    return has(proc, want);
}

bool pip_diag_newer(const char *a, const char *b) {
    u32 i = 0;
    while (a[i] && a[i] == b[i]) i++;
    return (unsigned char)a[i] > (unsigned char)b[i];
}
