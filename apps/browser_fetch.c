/* apps/browser_fetch.c -- background page loading for the browser.
 *
 * One kernel task does all network work so the GUI loop never blocks: it
 * fetches the document (following redirects), builds the page with the
 * native engine (stylesheets are fetched here too), hands the finished
 * web_page_t to the GUI, and then keeps loading that page's images.
 *
 * Ownership:
 *  - A built page belongs to the worker until browser_fetch_take() returns
 *    it; an untaken (superseded) page is freed by the worker.
 *  - After the take, the GUI owns the page, but the worker may still be
 *    decoding one of its images. The GUI therefore never frees a page itself:
 *    browser_fetch_release_page() frees it now, or -- if an image load is in
 *    flight -- lets the worker free it when that load finishes.
 *  - Shared state changes happen with interrupts off (single CPU) and those
 *    sections are short. The raw-response buffer (browser_fetch_buffer) is
 *    kept for the legacy text renderer and the source view. */
#include "apps_common.h"
#include "browser_fetch.h"
#include "fetch_token.h"
#include "http_parse.h"
#include "../web/engine/web.h"
#include "media_play.h"

#define BF_RESP_SZ 131072u
#define BF_URL_MAX 1024u
#define BF_DOC_MAX (4u << 20)     /* main document cap */
#define BF_SUB_MAX (4u << 20)     /* scripts / stylesheets / images, as sent */
#define BF_PLAIN_MAX (32u << 20)  /* a compressed answer, opened up (app bundles of ~10 MB) */
#define BF_TIMESLICE_MS 5u        /* short slices: frames keep flowing during a load */

static char s_resp[BF_RESP_SZ];
static char s_req_url[BF_URL_MAX], s_run_url[BF_URL_MAX];
static volatile bool s_pending, s_running, s_done;
static fetch_token_t s_req, s_run, s_cur;      /* requested / being serviced / wanted */
static volatile int s_n;
static volatile u32 s_t0;
static int  s_task = -1;
static volatile int s_vw = 1024, s_vh = 700;

/* A file that is not a page: handed to the GUI to save in Downloads. */
static u8 *volatile s_dl_data;
static volatile u32 s_dl_len;

/* A POST form: its urlencoded body and the page it was on, handed over with the request. */
static char *s_req_post, *s_run_post;
static char  s_req_ref[BF_URL_MAX], s_run_ref[BF_URL_MAX];
void free(void *p);                            /* the engine's allocator (kernel/libc_shim.c) */

static web_page_t *volatile s_page;            /* built, not yet taken */
static web_page_t *volatile s_img_page;        /* taken page whose images we load */
static volatile bool s_img_busy;               /* worker is inside an image load */
static web_page_t *volatile s_img_cur;         /* ... of this page (s_img_page may move on meanwhile) */
static web_page_t *volatile s_free_after;      /* released while busy: worker frees */
static web_page_t *volatile s_update;          /* scripted rebuild of the taken page */
static fetch_token_t s_update_tok;

static inline u64 irq_off(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f;
}
static inline void irq_on(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

/* ── Engine platform ─────────────────────────────────────────────── */

static void split_host(const char *h, char *host, u32 host_max, const char **path) {
    const char *sl = kstrchr(h, '/');
    u32 hl = sl ? (u32)(sl - h) : (u32)kstrlen(h);
    if (hl > host_max - 1) hl = host_max - 1;
    kmemcpy(host, h, hl); host[hl] = '\0';
    *path = sl ? sl : "/";
}

static char s_ctype[96];               /* Content-Type of the last document or script request */

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool has_word(const char *s, const char *w) {      /* case-insensitive substring */
    u32 wl = (u32)kstrlen(w);
    for (; *s; s++) { u32 i = 0; while (i < wl && s[i] && lower(s[i]) == w[i]) i++; if (i == wl) return true; }
    return false;
}
static bool ieq_n(const char *a, const char *b, u32 n) {
    for (u32 i = 0; i < n; i++) if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

/* ── Cookies ─────────────────────────────────────────────────────────
 * One jar per signed-in user. Set-Cookie is honoured on every response
 * (redirects included) and the matching cookies go out with every request,
 * which is what signing in to a site needs. A cookie may only name its own
 * host or a parent of it that has a dot; Secure cookies only travel over
 * HTTPS; HttpOnly ones are kept from scripts; Max-Age and Expires are kept and
 * obeyed. The jar is written to ~/.cookies a moment after it changes, read
 * back at sign-in and emptied at sign-out, so a site stays signed in across a
 * restart and the next person to sign in to CareOS does not inherit it.
 * Cookies without an expiry (session cookies) come back too, as the windows
 * do, but not from a file more than a week old. */
#define CK_MAX     192
#define CK_VAL_MAX 3072
#define CK_MAGIC   "CareOS cookies 1"
#define CK_SESSION_KEEP_S (7u * 86400u)
typedef struct { char domain[72], path[64], name[64]; char *value; u64 expires; bool host_only, secure, http_only; } cookie_t;
static cookie_t s_ck[CK_MAX];
static u32 s_nck;
static volatile bool s_ck_dirty;
static volatile u32  s_ck_changed;

/* "Wed, 21 Oct 2026 07:28:00 GMT" (or 21-Oct-26) -> seconds since 1970, 0 if unreadable. */
static u64 cookie_date(const char *a, u32 al) {
    static const char MON[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    u32 day = 0, mon = 0, year = 0, hh = 0, mm = 0, ss = 0;
    bool have_time = false, have_year = false;
    for (u32 i = 0; i < al; ) {
        while (i < al && !((a[i] >= '0' && a[i] <= '9') || (lower(a[i]) >= 'a' && lower(a[i]) <= 'z'))) i++;
        u32 s = i;
        while (i < al && ((a[i] >= '0' && a[i] <= '9') || (lower(a[i]) >= 'a' && lower(a[i]) <= 'z') || a[i] == ':')) i++;
        u32 l = i - s;
        if (!l) break;
        if (a[s] >= '0' && a[s] <= '9') {
            u32 v[3] = {0, 0, 0}, part = 0; bool colon = false;
            for (u32 k = s; k < i; k++) {
                if (a[k] == ':') { colon = true; if (++part > 2) break; }
                else if (a[k] >= '0' && a[k] <= '9') v[part] = v[part] * 10 + (u32)(a[k] - '0');
            }
            if (colon) { hh = v[0]; mm = v[1]; ss = v[2]; have_time = true; }
            else if (l == 4) { year = v[0]; have_year = true; }
            else if (!day) day = v[0];
            else if (!have_year) { year = v[0] + (v[0] < 70 ? 2000 : 1900); have_year = true; }
        } else if (l >= 3 && !mon) {
            for (u32 m = 0; m < 12; m++)
                if (lower(a[s]) == MON[m * 3] && lower(a[s + 1]) == MON[m * 3 + 1] && lower(a[s + 2]) == MON[m * 3 + 2]) mon = m + 1;
        }
    }
    if (!day || !mon || !have_year || !have_time || year < 1970 || year > 9999) return 0;
    return net_unix_from_civil(year, mon, day, hh, mm, ss);
}

static bool ck_host_ok(const char *host, const cookie_t *c) {
    if (!kstrcmp(host, c->domain)) return true;
    if (c->host_only) return false;
    u32 hl = (u32)kstrlen(host), dl = (u32)kstrlen(c->domain);
    return hl > dl && host[hl - dl - 1] == '.' && !kstrcmp(host + hl - dl, c->domain);
}
static bool ck_path_ok(const char *path, const char *cpath) {
    u32 cl = (u32)kstrlen(cpath);
    if (!cl || kstrncmp(path, cpath, cl)) return false;
    return cpath[cl - 1] == '/' || path[cl] == '\0' || path[cl] == '/' || path[cl] == '?';
}

static void cookie_store(const char *host, const char *line, u32 len, bool from_script) {
    u32 i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    u32 ns = i;
    while (i < len && line[i] != '=' && line[i] != ';') i++;
    if (i >= len || line[i] != '=') return;
    u32 ne = i;
    while (ne > ns && line[ne - 1] == ' ') ne--;
    u32 vs = ++i;
    while (i < len && line[i] != ';') i++;
    u32 ve = i;
    while (ve > vs && line[ve - 1] == ' ') ve--;
    if (ne == ns || ne - ns >= 64 || ve - vs >= CK_VAL_MAX) return;
    cookie_t nc;
    kmemset(&nc, 0, sizeof nc);
    kmemcpy(nc.name, line + ns, ne - ns);
    kstrncpy(nc.domain, host, sizeof nc.domain - 1);
    nc.host_only = true;
    kstrcpy(nc.path, "/");
    bool del = false, maxage = false;
    u64 now = net_unix_time();
    while (i < len) {
        i++;
        while (i < len && line[i] == ' ') i++;
        u32 as = i;
        while (i < len && line[i] != ';') i++;
        u32 al = i - as;
        const char *a = line + as;
        if (al > 7 && ieq_n(a, "domain=", 7)) {
            const char *d = a + 7; u32 dl = al - 7;
            if (*d == '.') { d++; dl--; }
            if (!dl || dl >= sizeof nc.domain) return;
            char dom[72]; bool dot = false;
            for (u32 k = 0; k < dl; k++) { dom[k] = lower(d[k]); if (dom[k] == '.') dot = true; }
            dom[dl] = '\0';
            cookie_t probe; kmemset(&probe, 0, sizeof probe); kstrcpy(probe.domain, dom);
            if (!dot || !ck_host_ok(host, &probe)) return;          /* somebody else's domain: refused */
            kstrcpy(nc.domain, dom); nc.host_only = false;
        } else if (al > 5 && ieq_n(a, "path=", 5)) {
            if (a[5] == '/' && al - 5 < sizeof nc.path) { kmemcpy(nc.path, a + 5, al - 5); nc.path[al - 5] = '\0'; }
        } else if (al == 6 && ieq_n(a, "secure", 6)) nc.secure = true;
        else if (al == 8 && ieq_n(a, "httponly", 8)) nc.http_only = !from_script;
        else if (al > 8 && ieq_n(a, "max-age=", 8)) {
            maxage = true; del = false;
            if (a[8] == '-' || (a[8] == '0' && al == 9)) del = true;
            else {
                u64 s = 0;
                for (u32 k = 8; k < al && a[k] >= '0' && a[k] <= '9' && s < 4000000000ull; k++) s = s * 10 + (u64)(a[k] - '0');
                if (s > 400ull * 86400) s = 400ull * 86400;          /* no cookie outlives 400 days */
                nc.expires = now ? now + s : 0;
            }
        } else if (al > 8 && ieq_n(a, "expires=", 8) && !maxage) {
            u64 t = cookie_date(a + 8, al - 8);
            if (t && now && t <= now) del = true;
            else if (t) nc.expires = t > now + 400ull * 86400 && now ? now + 400ull * 86400 : t;
        }
    }
    char *val = NULL;
    if (!del) {
        val = (char *)kmalloc(ve - vs + 1);
        if (!val) return;
        kmemcpy(val, line + vs, ve - vs); val[ve - vs] = '\0';
        nc.value = val;
    }
    char *old = NULL;
    u64 f = irq_off();
    u32 at = s_nck;
    for (u32 k = 0; k < s_nck; k++)
        if (!kstrcmp(s_ck[k].name, nc.name) && !kstrcmp(s_ck[k].domain, nc.domain) && !kstrcmp(s_ck[k].path, nc.path)) { at = k; break; }
    if (at < s_nck && from_script && s_ck[at].http_only) { irq_on(f); if (val) kfree(val); return; }   /* scripts cannot touch these */
    if (at < s_nck) {
        old = s_ck[at].value;
        if (del) { for (u32 k = at + 1; k < s_nck; k++) s_ck[k - 1] = s_ck[k]; s_nck--; }
        else s_ck[at] = nc;
    } else if (!del) {
        if (s_nck == CK_MAX) { old = s_ck[0].value; for (u32 k = 1; k < s_nck; k++) s_ck[k - 1] = s_ck[k]; s_nck--; }
        s_ck[s_nck++] = nc;
    }
    irq_on(f);
    if (old) kfree(old);
    s_ck_dirty = true; s_ck_changed = timer_ms();
}

/* ── The jar on disk (GUI task only) ─────────────────────────────── */

static void cookies_drop_all(void) {
    char *vals[CK_MAX]; u32 n;
    u64 f = irq_off();
    n = s_nck;
    for (u32 k = 0; k < n; k++) vals[k] = s_ck[k].value;
    s_nck = 0;
    irq_on(f);
    for (u32 k = 0; k < n; k++) if (vals[k]) kfree(vals[k]);
}

static bool ck_plain(const char *s) { for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') return false; return true; }

/* Write the jar to ~/.cookies if it changed. Guests have no home: nothing is kept. */
void browser_cookies_save(void) {
    if (!s_ck_dirty) return;
    s_ck_dirty = false;
    fs_node_t *file = carehub_home_file(".cookies", true);
    if (!file) return;
    u64 now = net_unix_time();
    u32 cap = 96;
    u64 f = irq_off();
    for (u32 k = 0; k < s_nck; k++) cap += (u32)kstrlen(s_ck[k].value) + 72 + 64 + 64 + 40;
    irq_on(f);
    char *buf = (char *)kmalloc(cap);
    if (!buf) return;
    ksprintf(buf, "%s %u\n", CK_MAGIC, (u32)now);
    u32 n = (u32)kstrlen(buf);
    f = irq_off();
    for (u32 k = 0; k < s_nck; k++) {
        const cookie_t *c = &s_ck[k];
        if (c->expires && now && c->expires <= now) continue;
        if (!ck_plain(c->name) || !ck_plain(c->value) || !ck_plain(c->path)) continue;
        if (n + kstrlen(c->value) + 72 + 64 + 64 + 40 > cap) break;         /* grew since it was measured */
        ksprintf(buf + n, "%s\t%u\t%u\t%s\t%s\t", c->domain,
                 (u32)((c->host_only ? 1 : 0) | (c->secure ? 2 : 0) | (c->http_only ? 4 : 0)), (u32)c->expires, c->path, c->name);
        n += (u32)kstrlen(buf + n);
        u32 vl = (u32)kstrlen(c->value);
        kmemcpy(buf + n, c->value, vl); n += vl;
        buf[n++] = '\n';
    }
    irq_on(f);
    vfs_write(file, buf, n);
    kfree(buf);
}

/* The signed-in user's jar replaces whatever is in memory. */
void browser_cookies_load(void) {
    cookies_drop_all();
    s_ck_dirty = false;
    fs_node_t *file = carehub_home_file(".cookies", false);
    if (!file || !file->size || file->size > (4u << 20)) return;
    u32 size = file->size, ml = (u32)kstrlen(CK_MAGIC);
    char *buf = (char *)kmalloc(size + 1);
    if (!buf) return;
    kmemcpy(buf, vfs_file_str(file), size);
    buf[size] = '\0';
    if (kstrncmp(buf, CK_MAGIC, ml) != 0 || buf[ml] != ' ') { kfree(buf); return; }
    u64 now = net_unix_time(), saved = 0;
    char *p = buf + ml + 1;
    while (*p >= '0' && *p <= '9') saved = saved * 10 + (u64)(*p++ - '0');
    bool keep_session = !now || !saved || (now >= saved && now - saved < CK_SESSION_KEEP_S);
    while (*p && *p != '\n') p++;
    while (*p) {
        p++;                                             /* past the newline */
        char *field[6]; u32 nf = 0;
        char *line = p;
        while (*p && *p != '\n') p++;
        char *end = p;
        field[nf++] = line;
        for (char *q = line; q < end && nf < 6; q++) if (*q == '\t') { *q = '\0'; field[nf++] = q + 1; }
        if (nf < 6 || end == line) continue;
        char saved_end = *end; *end = '\0';
        cookie_t c;
        kmemset(&c, 0, sizeof c);
        u32 flags = 0, exp = 0;
        for (const char *d = field[1]; *d >= '0' && *d <= '9'; d++) flags = flags * 10 + (u32)(*d - '0');
        for (const char *d = field[2]; *d >= '0' && *d <= '9'; d++) exp = exp * 10 + (u32)(*d - '0');
        u32 vl = (u32)kstrlen(field[5]);
        bool ok = kstrlen(field[0]) < sizeof c.domain && kstrlen(field[3]) < sizeof c.path && kstrlen(field[4]) < sizeof c.name &&
                  field[0][0] && field[4][0] && vl < CK_VAL_MAX && s_nck < CK_MAX &&
                  (exp ? (!now || exp > now) : keep_session);
        if (ok && (c.value = (char *)kmalloc(vl + 1)) != NULL) {
            kstrcpy(c.domain, field[0]); kstrcpy(c.path, field[3]); kstrcpy(c.name, field[4]);
            kmemcpy(c.value, field[5], vl + 1);
            c.expires = exp;
            c.host_only = flags & 1; c.secure = (flags & 2) != 0; c.http_only = (flags & 4) != 0;
            u64 f = irq_off();
            s_ck[s_nck++] = c;
            irq_on(f);
        }
        *end = saved_end;
    }
    kfree(buf);
}

/* Called every GUI loop: write the jar a couple of seconds after its last change. */
void browser_cookies_tick(void) {
    if (s_ck_dirty && timer_ms() - s_ck_changed > 2000u) browser_cookies_save();
}

/* "a=1; b=2" for a request to host/path into out; returns its length. */
static u32 cookie_line(const char *host, const char *path, bool tls, bool for_script, char *out, u32 cap) {
    u32 n = 0;
    out[0] = '\0';
    u64 now = net_unix_time();
    u64 f = irq_off();
    for (u32 k = 0; k < s_nck; k++) {
        const cookie_t *c = &s_ck[k];
        if (c->expires && now && c->expires <= now) continue;       /* expired: never sent again */
        if ((c->secure && !tls) || (for_script && c->http_only) || !ck_host_ok(host, c) || !ck_path_ok(path, c->path)) continue;
        u32 nl = (u32)kstrlen(c->name), vl = (u32)kstrlen(c->value);
        if (n + nl + vl + 4 >= cap) break;
        if (n) { out[n++] = ';'; out[n++] = ' '; }
        kmemcpy(out + n, c->name, nl); n += nl;
        out[n++] = '=';
        kmemcpy(out + n, c->value, vl); n += vl;
        out[n] = '\0';
    }
    irq_on(f);
    return n;
}

static void cookies_from_response(const char *host, const char *raw, u32 n) {
    u32 end = http_body_offset(raw, n);
    if (!end || end > n) end = n;
    u32 i = 0;
    while (i < end) {
        u32 ls = i;
        while (i < end && raw[i] != '\n') i++;
        u32 le = i;
        if (i < end) i++;
        if (le > ls && raw[le - 1] == '\r') le--;
        if (le - ls > 11 && ieq_n(raw + ls, "set-cookie:", 11)) cookie_store(host, raw + ls + 11, le - ls - 11, false);
    }
}

/* ── Resource cache ──────────────────────────────────────────────────
 * Stylesheets, scripts and images by URL, for ten minutes, 24 MB in all. A
 * page is built twice (without scripts, then with), and pages of one site
 * share most of their files: without this every one was fetched again over a
 * fresh TLS connection. Documents themselves are never cached. */
#define RC_N       192
#define RC_BUDGET  (24u << 20)
#define RC_ONE_MAX (2u << 20)
#define RC_TTL_MS  (10u * 60u * 1000u)
typedef struct { char *url; u8 *data; u32 len, born, used; u32 pins; } rc_t;
static rc_t s_rc[RC_N];
static u32 s_rc_bytes, s_rc_tick;

static u8 *rc_get(const char *url, u32 *len) {
    u64 f = irq_off();
    rc_t *hit = NULL;
    for (u32 i = 0; i < RC_N; i++)
        if (s_rc[i].url && !kstrcmp(s_rc[i].url, url)) { hit = &s_rc[i]; break; }
    if (hit && timer_ms() - hit->born > RC_TTL_MS) hit = NULL;
    if (hit) { hit->pins++; hit->used = ++s_rc_tick; }
    irq_on(f);
    if (!hit) return NULL;
    u8 *copy = (u8 *)kmalloc(hit->len + 1);                 /* pinned: not evicted while we copy */
    if (copy) { kmemcpy(copy, hit->data, hit->len); copy[hit->len] = '\0'; *len = hit->len; }
    f = irq_off();
    hit->pins--;
    irq_on(f);
    return copy;
}

static void rc_put(const char *url, const u8 *data, u32 len) {
    if (!len || len > RC_ONE_MAX) return;
    u32 ul = (u32)kstrlen(url);
    char *u = (char *)kmalloc(ul + 1);
    u8 *d = (u8 *)kmalloc(len);
    if (!u || !d) { if (u) kfree(u); if (d) kfree(d); return; }
    kmemcpy(u, url, ul + 1);
    kmemcpy(d, data, len);
    for (;;) {                                             /* make room: stale first, then least recently used */
        char *fu = NULL; u8 *fd = NULL;
        bool placed = false, full = false;
        u64 f = irq_off();
        int slot = -1, victim = -1;
        for (int i = 0; i < RC_N; i++) {
            if (!s_rc[i].url) { if (slot < 0) slot = i; continue; }
            if (s_rc[i].pins) continue;
            if (!kstrcmp(s_rc[i].url, url)) { victim = i; break; }             /* replace the old copy */
            if (victim < 0 || s_rc[i].used < s_rc[victim].used) victim = i;
        }
        bool same = victim >= 0 && !kstrcmp(s_rc[victim].url, url);
        if (!same && slot >= 0 && s_rc_bytes + len <= RC_BUDGET) {
            s_rc[slot].url = u; s_rc[slot].data = d; s_rc[slot].len = len;
            s_rc[slot].born = timer_ms(); s_rc[slot].used = ++s_rc_tick; s_rc[slot].pins = 0;
            s_rc_bytes += len;
            placed = true;
        } else if (victim >= 0) {
            fu = s_rc[victim].url; fd = s_rc[victim].data;
            s_rc_bytes -= s_rc[victim].len;
            kmemset(&s_rc[victim], 0, sizeof s_rc[victim]);
        } else full = true;
        irq_on(f);
        if (fu) kfree(fu);
        if (fd) kfree(fd);
        if (placed) return;
        if (full) { kfree(u); kfree(d); return; }
    }
}

/* Sign-out: this user's cookies go to their file and out of memory, with the
 * cached files, the open connections and the certificate exceptions, so none
 * of it reaches the next person to sign in. */
void browser_session_end(void) {
    media_stop();                                         /* nobody else's music plays on */
    browser_cookies_save();
    cookies_drop_all();
    s_ck_dirty = false;
    for (u32 i = 0; i < RC_N; i++) {
        u64 f = irq_off();
        char *u = NULL; u8 *d = NULL;
        if (s_rc[i].url && !s_rc[i].pins) { u = s_rc[i].url; d = s_rc[i].data; s_rc_bytes -= s_rc[i].len; kmemset(&s_rc[i], 0, sizeof s_rc[i]); }
        irq_on(f);
        if (u) kfree(u);
        if (d) kfree(d);
    }
    http_close_idle();
    tls_forget_allowed();
}

/* One request into a fresh kmalloc buffer (cap bytes): follows redirects,
 * carries cookies both ways, removes headers and chunked framing. body may be
 * NULL (a GET). cacheable is for stylesheets, scripts and images. Returns the
 * body or NULL. */
/* A ranged request (media streaming): extra request headers in, what the
 * server said about the answer out. Such requests skip the cache and gzip. */
typedef struct {
    const char *headers;        /* "Name: value\r\n" lines */
    int  status;                /* HTTP status of the final answer */
    char content_range[96];     /* lowercased Content-Range, "" if none */
    char content_type[96];
    char *hdr_out; u32 hdr_cap; /* the answer's headers ("name: value\r\n"), Set-Cookie left out; may be NULL */
} fetch_extra_t;

static unsigned char *fetch_core_ex(const char *method, const char *url, const char *ctype,
                                 const u8 *body, u32 body_len, const char *referer, u32 cap, bool cacheable,
                                 size_t *len, char *final_url, size_t final_cap, fetch_extra_t *ex) {
    if (len) *len = 0;
    if (final_url && final_cap) final_url[0] = '\0';
    char cur[BF_URL_MAX + 512], frag[160];
    kstrncpy(cur, url ? url : "", sizeof cur - 1); cur[sizeof cur - 1] = '\0';
    /* The #fragment stays here and is put back on the final URL, so the page can jump to it. */
    frag[0] = '\0';
    { const char *fh = kstrchr(cur, '#'); if (fh && kstrlen(fh) < sizeof frag) kstrcpy(frag, fh); }
    if (!cacheable) s_ctype[0] = '\0';
    bool get = !kstrcmp(method, "GET");
    for (int hop = 0; hop < 8; hop++) {
        char *hash = kstrchr(cur, '#');                    /* the fragment never goes to the server */
        if (hash) *hash = '\0';
        char host[160]; const char *path;
        const char *p = cur;
        bool tls = !kstrncmp(p, "https://", 8);
        if (tls) p += 8;
        else if (!kstrncmp(p, "http://", 7)) p += 7;
        else return NULL;
        split_host(p, host, sizeof host, &path);
        for (char *h = host; *h; h++) *h = lower(*h);
        u16 port = 80;
        char *colon = kstrchr(host, ':');
        if (colon && !tls) {
            *colon = '\0'; port = 0;
            for (char *d = colon + 1; *d >= '0' && *d <= '9'; d++) port = (u16)(port * 10 + (*d - '0'));
            if (!port) port = 80;
        }
        if (get && cacheable && !ex) {
            u32 cl = 0;
            u8 *hit = rc_get(cur, &cl);
            if (hit) {
                if (len) *len = cl;
                if (final_url && final_cap) { kstrncpy(final_url, cur, final_cap - 1); final_url[final_cap - 1] = '\0'; }
                return hit;
            }
        }
        /* Request headers: cookies, and for a body its type and where it came from. */
        char *hdr = (char *)kmalloc(8192 + 4800);
        char *raw = (char *)kmalloc(cap);
        if (!hdr || !raw) { if (hdr) kfree(hdr); if (raw) kfree(raw); return NULL; }
        hdr[0] = '\0';
        {
            kstrcpy(hdr, "Cookie: ");
            u32 cn = cookie_line(host, path, tls, false, hdr + 8, 8000);
            if (cn) kstrcat(hdr, "\r\n"); else hdr[0] = '\0';
        }
        if (ex && ex->headers) { if (kstrlen(ex->headers) < 4000) kstrcat(hdr, ex->headers); }
        else kstrcat(hdr, "Accept-Encoding: gzip\r\n");
        if (body && !get) {
            ksprintf(hdr + kstrlen(hdr), "Content-Type: %s\r\nOrigin: %s://%s\r\n",
                     ctype && ctype[0] ? ctype : "application/x-www-form-urlencoded", tls ? "https" : "http", host);
        }
        if (referer && referer[0] && kstrlen(referer) < 1000) {
            char ref[1024]; kstrcpy(ref, referer);
            char *rh = kstrchr(ref, '#'); if (rh) *rh = '\0';
            ksprintf(hdr + kstrlen(hdr), "Referer: %s\r\n", ref);
        }
        int n = tls ? https_request(host, method, path, hdr, get ? NULL : body, get ? 0 : body_len, raw, cap - 1)
                    : http_request(host, port, method, path, hdr, get ? NULL : body, get ? 0 : body_len, raw, cap - 1);
        kfree(hdr);
        if (n <= 0) { kfree(raw); return NULL; }
        raw[n] = '\0';
        cookies_from_response(host, raw, (u32)n);
        int code = http_status_code(raw, (u32)n);
        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            char loc[768], next[BF_URL_MAX + 512];
            if (http_header(raw, (u32)n, "Location", loc, sizeof loc)) {
                http_url_resolve(cur, loc, next, sizeof next);
                kstrncpy(cur, next, sizeof cur - 1);
                kfree(raw);
                if (code != 307 && code != 308 && !get) { method = "GET"; get = true; }   /* a POST is answered with a page to GET */
                continue;
            }
        }
        if (!cacheable) {                                  /* what a document turned out to be */
            char cd[96];
            if (!http_header(raw, (u32)n, "Content-Type", s_ctype, sizeof s_ctype)) s_ctype[0] = '\0';
            if (http_header(raw, (u32)n, "Content-Disposition", cd, sizeof cd) && has_word(cd, "attachment")) kstrcpy(s_ctype, "application/x-download");
        }
        if (ex) {
            ex->status = code;
            if (!http_header(raw, (u32)n, "Content-Range", ex->content_range, sizeof ex->content_range)) ex->content_range[0] = 0;
            for (char *c = ex->content_range; *c; c++) *c = lower(*c);
            if (!http_header(raw, (u32)n, "Content-Type", ex->content_type, sizeof ex->content_type)) ex->content_type[0] = 0;
            if (ex->hdr_out && ex->hdr_cap) {
                /* the header lines after the status line, up to the blank line */
                u32 end = http_body_offset(raw, (u32)n), o = 0, i = 0;
                if (end > (u32)n) end = (u32)n;
                while (i < end && raw[i] != '\n') i++;
                i++;
                while (i < end) {
                    u32 j = i;
                    while (j < end && raw[j] != '\n') j++;
                    u32 len = j - i;
                    if (len && raw[i + len - 1] == '\r') len--;
                    bool skip = !len || (len >= 11 && !kstrncmp(raw + i, "Set-Cookie:", 11)) || (len >= 11 && !kstrncmp(raw + i, "set-cookie:", 11));
                    if (!skip && o + len + 3 < ex->hdr_cap) { kmemcpy(ex->hdr_out + o, raw + i, len); o += len; ex->hdr_out[o++] = '\r'; ex->hdr_out[o++] = '\n'; }
                    i = j + 1;
                }
                ex->hdr_out[o] = 0;
            }
        }
        char cc[96];
        bool gz = http_header(raw, (u32)n, "Content-Encoding", cc, sizeof cc) && has_word(cc, "gzip");
        bool store = get && cacheable && !ex && code == 200 &&
                     !(http_header(raw, (u32)n, "Cache-Control", cc, sizeof cc) && (has_word(cc, "no-store") || has_word(cc, "private"))) &&
                     !http_header(raw, (u32)n, "Set-Cookie", cc, sizeof cc);
        u32 off = http_body_offset(raw, (u32)n);
        if (off > (u32)n) off = (u32)n;
        u32 blen = (u32)n - off;
        if (http_is_chunked(raw, (u32)n)) blen = http_dechunk(raw + off, blen);
        for (u32 i = 0; i < blen; i++) raw[i] = raw[off + i];   /* dst < src: forward copy */
        raw[blen] = '\0';
        if (gz && blen) {                                  /* sent compressed: open it up */
            /* room for what the gzip trailer says it holds: a big script (YouTube's
             * app is 9.7 MB, 2.4 MB sent) opens up well past the wire cap */
            u32 pcap = cap;
            if (blen >= 18) {
                const u8 *t = (const u8 *)raw + blen - 4;
                u32 isize = (u32)t[0] | (u32)t[1] << 8 | (u32)t[2] << 16 | (u32)t[3] << 24;
                if (isize >= cap && isize < BF_PLAIN_MAX) pcap = isize + 1;
            }
            char *plain = (char *)kmalloc(pcap);
            int pn = plain ? web_gunzip((const unsigned char *)raw, blen, (unsigned char *)plain, pcap - 1) : -1;
            kfree(raw);
            if (pn < 0) { if (plain) kfree(plain); return NULL; }
            raw = plain; blen = (u32)pn;
            raw[blen] = '\0';
        }
        if (store) rc_put(cur, (const u8 *)raw, blen);
        if (len) *len = blen;
        if (final_url && final_cap) {
            kstrncpy(final_url, cur, final_cap - 1); final_url[final_cap - 1] = '\0';
            if (frag[0] && kstrlen(final_url) + kstrlen(frag) < final_cap) kstrcat(final_url, frag);
        }
        return (unsigned char *)raw;
    }
    return NULL;
}

#define fetch_core(...) fetch_core_ex(__VA_ARGS__, NULL)

/* Bytes [start, start+want) of url. *total gets the whole file's size (0 if
 * the server did not say). A server that ignores ranges sends the whole file:
 * then *whole is true and the answer starts at byte 0 (cut at cap). */
unsigned char *browser_fetch_range(const char *url, u32 start, u32 want, u32 cap, size_t *len, u32 *total,
                                   bool *whole, char *final_url, size_t final_cap) {
    fetch_extra_t ex; kmemset(&ex, 0, sizeof ex);
    char h[96];
    ksprintf(h, "Range: bytes=%u-%u\r\nAccept-Encoding: identity\r\n", start, start + want - 1);
    ex.headers = h;
    *total = 0; *whole = false;
    if (len) *len = 0;
    unsigned char *d = fetch_core_ex("GET", url, NULL, NULL, 0, NULL, cap, true, len, final_url, final_cap, &ex);
    if (!d) return NULL;
    if (ex.status == 206) {
        const char *sl = kstrchr(ex.content_range, '/');
        if (sl) for (const char *c = sl + 1; *c >= '0' && *c <= '9'; c++) *total = *total * 10 + (u32)(*c - '0');
        u32 got_start = 0;
        const char *c = ex.content_range;
        while (*c && (*c < '0' || *c > '9')) c++;
        while (*c >= '0' && *c <= '9') got_start = got_start * 10 + (u32)(*c++ - '0');
        if (got_start != start) { kfree(d); return NULL; }
    } else if (ex.status == 200) { *whole = true; *total = (u32)*len; }
    else { kfree(d); if (len) *len = 0; return NULL; }
    return d;
}

unsigned char *browser_fetch_get(const char *url, u32 cap, size_t *len) {
    return fetch_core("GET", url, NULL, NULL, 0, NULL, cap, true, len, NULL, 0);
}

/* A video a page's script started: the browser window claims it (and finds
 * its element with web_page_media_el()) on its next paint. */
static volatile u32 s_vid_req_token;

u32 browser_fetch_take_video_request(void) {
    u64 f = irq_off();
    u32 t = s_vid_req_token;
    s_vid_req_token = 0;
    irq_on(f);
    return t;
}

/* The page's <audio>/<video>.play() / pause(). play: 1 audio, 2 video, 3 muted video. */
static bool web_media_cb(void *ctx, const char *url, int play) {
    (void)ctx;
    if (!play || !url) { media_stop(); return false; }
    char t[96];
    media_title_from_url(url, t, sizeof t);
    if (play >= 2) {
        media_status_t ms; media_status(&ms);
        if ((ms.active || ms.loading) && ms.video && ms.paused) { media_toggle_pause(); return true; }   /* play() after pause() */
        u32 tok = media_play_video(url, t, play == 3);
        u64 f = irq_off(); s_vid_req_token = tok; irq_on(f);
        return tok != 0;
    }
    media_play_url(url, t);
    return true;
}

static bool web_media_state_cb(void *ctx, double *pos, double *dur, int *paused) {
    (void)ctx;
    media_status_t ms; media_status(&ms);
    if (!ms.active && !ms.loading) return false;
    *pos = ms.pos_ms / 1000.0; *dur = ms.len_ms / 1000.0; *paused = ms.paused;
    return true;
}

/* ── Requests from scripts (fetch / XMLHttpRequest), in the background ──
 * A few worker tasks take requests from a table; the page's timer step polls
 * for answers (web_platform_t.net_start / net_poll). The GUI never waits on
 * the network for a script, and a page's player can have its next pieces of
 * video coming while the desktop keeps running. */
#define NET_SLOTS   24
#define NET_WORKERS 3
#define NET_MAX     (8u << 20)          /* largest answer handed to a script */
typedef struct {
    volatile int state;                 /* 0 free, 1 queued, 2 running, 3 done, 4 dropped while running */
    int handle;
    bool cacheable;                     /* a subresource fetched ahead (fetch_start): as web_fetch_cb would */
    char method[12];
    char *url, *headers, *ctype, *referer;
    u8 *body; u32 body_len;
    web_resp_t resp;
} net_slot_t;
static net_slot_t s_net[NET_SLOTS];
static int s_net_task[NET_WORKERS] = { -1, -1, -1 };
static int s_net_next = 1;
static volatile bool s_net_wake;

static char *net_dup(const char *s) { if (!s) return NULL; u32 n = (u32)kstrlen(s); char *d = (char *)kmalloc(n + 1); if (d) kmemcpy(d, s, n + 1); return d; }
static void net_free_req(net_slot_t *q) {
    if (q->url) kfree(q->url);
    if (q->headers) kfree(q->headers);
    if (q->ctype) kfree(q->ctype);
    if (q->referer) kfree(q->referer);
    if (q->body) kfree(q->body);
    q->url = q->headers = q->ctype = q->referer = NULL; q->body = NULL;
}
static void net_free_resp(net_slot_t *q) {
    if (q->resp.body) kfree(q->resp.body);
    if (q->resp.headers) kfree(q->resp.headers);
    kmemset(&q->resp, 0, sizeof q->resp);
}

static void net_worker(void) {
    char *hdrs = (char *)kmalloc(16384);
    for (;;) {
        u64 f = irq_off();
        net_slot_t *q = NULL;
        for (int i = 0; i < NET_SLOTS; i++) if (s_net[i].state == 1) { q = &s_net[i]; break; }
        if (q) q->state = 2;
        else s_net_wake = false;
        irq_on(f);
        if (!q) { task_block_unless(&s_net_wake); continue; }
        fetch_extra_t ex; kmemset(&ex, 0, sizeof ex);
        ex.headers = q->headers ? q->headers : "";
        ex.hdr_out = hdrs; ex.hdr_cap = hdrs ? 16384 : 0;
        if (hdrs) hdrs[0] = 0;
        size_t len = 0;
        char final_url[BF_URL_MAX];
        unsigned char *body = fetch_core_ex(q->method, q->url, q->ctype, q->body, q->body_len, q->referer,
                                            q->cacheable ? BF_SUB_MAX : NET_MAX, false,   /* the response cache belongs to the page task */
                                            &len, final_url, sizeof final_url, &ex);
        if (!body || ex.status >= 400) {   /* a script request that failed: what, and how (serial) */
            char lg[200]; char u[120]; kstrncpy(u, q->url, sizeof u - 1); u[sizeof u - 1] = 0;
            ksprintf(lg, "[net] %s %s -> %d, %u bytes\n", q->method, u, body ? (ex.status ? ex.status : 200) : 0, (u32)len);
            serial_write(lg);
        }
        f = irq_off();
        bool dropped = q->state == 4;
        if (!dropped) {
            q->resp.status = body ? (ex.status ? ex.status : 200) : 0;
            q->resp.body = body; q->resp.len = len;
            kstrncpy(q->resp.final_url, body ? final_url : "", sizeof q->resp.final_url - 1);
            kstrncpy(q->resp.content_type, ex.content_type, sizeof q->resp.content_type - 1);
            q->resp.headers = NULL;
            q->state = 3;
        } else q->state = 0;
        irq_on(f);
        if (dropped) { if (body) kfree(body); net_free_req(q); continue; }
        /* the headers go with the answer (copied outside the lock) */
        char *h = hdrs && hdrs[0] ? net_dup(hdrs) : NULL;
        f = irq_off();
        if (q->state == 3) { q->resp.headers = h; h = NULL; }
        irq_on(f);
        if (h) kfree(h);
        net_free_req(q);
    }
}

/* The script's headers, less Content-Type (fetch_core_ex sends that from ctype). */
static void split_ctype(const char *in, char **headers, char **ctype) {
    *headers = NULL; *ctype = NULL;
    if (!in || !in[0]) { *headers = net_dup("Accept: */*\r\nAccept-Encoding: gzip\r\n"); return; }
    u32 n = (u32)kstrlen(in);
    char *h = (char *)kmalloc(n + 64);
    if (!h) return;
    u32 o = 0;
    for (const char *p = in; *p; ) {
        const char *e = p; while (*e && *e != '\n') e++;
        u32 len = (u32)(e - p) + (*e ? 1 : 0);
        bool is_ct = len > 13 && (p[0] == 'c' || p[0] == 'C') && !kstrncmp(p + 1, "ontent-", 7) && (p[8] == 't' || p[8] == 'T') && !kstrncmp(p + 9, "ype:", 4);
        bool is_range = len > 6 && (p[0] == 'r' || p[0] == 'R') && !kstrncmp(p + 1, "ange:", 5);
        if (is_ct) {
            const char *v = p + 13; while (*v == ' ') v++;
            u32 vl = (u32)(e - v); while (vl && (v[vl - 1] == '\r' || v[vl - 1] == ' ')) vl--;
            char *c = (char *)kmalloc(vl + 1);
            if (c) { kmemcpy(c, v, vl); c[vl] = 0; if (*ctype) kfree(*ctype); *ctype = c; }
        } else { kmemcpy(h + o, p, len); o += len; }
        (void)is_range;
        p += len;
    }
    h[o] = 0;
    /* a ranged request gets the bytes as they are; anything else may come compressed */
    bool ranged = false;
    for (const char *p = h; *p; p++) if ((p == h || p[-1] == '\n') && (p[0] == 'R' || p[0] == 'r') && !kstrncmp(p + 1, "ange:", 5)) ranged = true;
    bool accept = false;   /* fetch() and XHR send "Accept: any type" unless the script set one, as browsers do */
    for (const char *p = h; *p; p++) if ((p == h || p[-1] == '\n') && (p[0] == 'A' || p[0] == 'a') && !kstrncmp(p + 1, "ccept:", 6)) accept = true;
    if (!accept) kstrcat(h, "Accept: */*\r\n");
    if (!ranged) kstrcat(h, "Accept-Encoding: gzip\r\n");
    *headers = h;
}

static int web_net_start_cb(void *ctx, const web_req_t *rq) {
    (void)ctx;
    if (!rq || !rq->url || kstrlen(rq->url) >= BF_URL_MAX) return 0;
    for (int w = 0; w < NET_WORKERS; w++) if (s_net_task[w] < 0) s_net_task[w] = task_create("web-net", net_worker);
    if (s_net_task[0] < 0) return 0;
    char *url = net_dup(rq->url), *ref = net_dup(rq->referer), *headers = NULL, *ctype = NULL;
    split_ctype(rq->headers, &headers, &ctype);
    u8 *body = NULL;
    if (rq->body && rq->body_len) { body = (u8 *)kmalloc(rq->body_len); if (body) kmemcpy(body, rq->body, rq->body_len); }
    if (!url || (rq->body_len && !body)) { if (url) kfree(url); if (ref) kfree(ref); if (headers) kfree(headers); if (ctype) kfree(ctype); if (body) kfree(body); return 0; }
    u64 f = irq_off();
    net_slot_t *q = NULL;
    for (int i = 0; i < NET_SLOTS; i++) if (!s_net[i].state) { q = &s_net[i]; break; }
    int h = 0;
    if (q) {
        q->state = 1; h = q->handle = s_net_next++; q->cacheable = false;
        if (s_net_next > 0x3FFFFFFF) s_net_next = 1;
        kstrncpy(q->method, rq->method && rq->method[0] ? rq->method : "GET", sizeof q->method - 1);
        q->url = url; q->referer = ref; q->headers = headers; q->ctype = ctype;
        q->body = body; q->body_len = body ? (u32)rq->body_len : 0;
        kmemset(&q->resp, 0, sizeof q->resp);
        s_net_wake = true;
    }
    irq_on(f);
    if (!q) { kfree(url); if (ref) kfree(ref); if (headers) kfree(headers); if (ctype) kfree(ctype); if (body) kfree(body); return 0; }
    for (int w = 0; w < NET_WORKERS; w++) if (s_net_task[w] >= 0) task_wake(s_net_task[w]);
    return h;
}

/* A module (or other subresource) fetched ahead: a cacheable GET, like web_fetch_cb, in the background. */
static int web_fetch_start_cb(void *ctx, const char *url) {
    web_req_t rq; kmemset(&rq, 0, sizeof rq);
    rq.method = "GET"; rq.url = url;           /* no headers: "Accept: any type" and gzip, as split_ctype gives */
    int h = web_net_start_cb(ctx, &rq);
    if (h <= 0) return h;
    u64 f = irq_off();
    for (int i = 0; i < NET_SLOTS; i++) if (s_net[i].state && s_net[i].handle == h) { s_net[i].cacheable = true; break; }
    irq_on(f);
    return h;
}
static void web_wait_cb(void *ctx) { (void)ctx; task_block_timed((u32)timer_ms() + 2); }

static int web_net_poll_cb(void *ctx, int h, web_resp_t *out) {
    (void)ctx;
    u64 f = irq_off();
    int r = -1;
    for (int i = 0; i < NET_SLOTS; i++) {
        net_slot_t *q = &s_net[i];
        if (!q->state || q->state == 4 || q->handle != h) continue;
        if (q->state != 3) { r = 0; break; }
        *out = q->resp;                                 /* the engine frees body and headers */
        kmemset(&q->resp, 0, sizeof q->resp);
        q->state = 0;
        r = 1;
        break;
    }
    irq_on(f);
    return r;
}

static void web_net_cancel_cb(void *ctx, int h) {
    (void)ctx;
    u64 f = irq_off();
    net_slot_t *q = NULL; int st = 0;
    for (int i = 0; i < NET_SLOTS; i++) if (s_net[i].state && s_net[i].handle == h) { q = &s_net[i]; st = q->state; break; }
    if (q) { if (st == 2) q->state = 4; else q->state = 0; }
    irq_on(f);
    if (!q) return;
    if (st == 1) net_free_req(q);                        /* never started */
    else if (st == 3) net_free_resp(q);                  /* answered, never taken */
}

/* Media Source and the player, for pages' own players. */
static uint64_t web_lock_cb(void *ctx) { (void)ctx; return irq_off(); }
static void web_unlock_cb(void *ctx, uint64_t t) { (void)ctx; irq_on(t); }

static bool web_mse_play_cb(void *ctx, int session, int kind, double start) {
    (void)ctx;
    u32 tok = media_play_mse(session, "Video", kind == 3, start > 0 ? (u32)(start * 1000.0) : 0);
    u64 f = irq_off(); s_vid_req_token = tok; irq_on(f);
    return tok != 0;
}

static void web_media_ctl_cb(void *ctx, int op, double v) {
    (void)ctx;
    switch (op) {
    case WEB_MEDIA_PAUSE:  media_set_paused(v != 0); break;
    case WEB_MEDIA_SEEK:   media_seek_ms(v > 0 ? (u32)(v * 1000.0) : 0); break;
    case WEB_MEDIA_VOLUME: media_set_volume((u8)(v <= 0 ? 0 : v >= 1 ? 100 : v * 100.0 + 0.5)); break;
    case WEB_MEDIA_MUTE:   media_set_muted(v != 0); break;
    case WEB_MEDIA_STOP:   media_stop(); break;
    default: break;
    }
}

static bool web_media_info_cb(void *ctx, web_media_info_t *o) {
    (void)ctx;
    media_status_t ms; media_status(&ms);
    if (!ms.active && !ms.loading && !ms.ended) return false;
    o->pos = ms.pos_ms / 1000.0; o->dur = ms.len_ms / 1000.0;
    o->paused = ms.paused; o->buffering = ms.buffering || ms.loading; o->ended = ms.ended && !ms.active;
    o->active = ms.active || ms.loading;
    o->vw = (int)ms.vw; o->vh = (int)ms.vh;
    o->volume = ms.volume / 100.0; o->muted = ms.muted;
    u32 shown = 0, dropped = 0; media_counts(&shown, &dropped);
    o->shown = shown; o->dropped = dropped;
    return true;
}

/* The playing video's picture, for the engine to paint in the page's <video> box. */
static const uint32_t *web_video_frame_cb(void *ctx, int want_w, int want_h, int *w, int *h) {
    (void)ctx;
    media_status_t ms; media_status(&ms);
    if (!ms.video && !ms.loading) return NULL;
    media_video_target(want_w, want_h);
    u32 fw = 0, fh = 0;
    const u32 *px = media_video_frame(&fw, &fh);
    *w = (int)fw; *h = (int)fh;
    return px;
}

static unsigned char *web_fetch_cb(void *ctx, const char *url, size_t *len, char *final_url, size_t final_cap) {
    (void)ctx;
    return fetch_core("GET", url, NULL, NULL, 0, NULL, BF_SUB_MAX, true, len, final_url, final_cap);
}

/* fetch() / XMLHttpRequest with a method and a body. */
static unsigned char *web_request_cb(void *ctx, const char *method, const char *url, const char *ctype,
                                     const unsigned char *body, size_t body_len, const char *referer,
                                     size_t *len, char *final_url, size_t final_cap) {
    (void)ctx;
    return fetch_core(method && method[0] ? method : "GET", url, ctype, body, (u32)body_len, referer, BF_SUB_MAX, false,
                      len, final_url, final_cap);
}

/* document.cookie. */
static bool url_parts(const char *url, char *host, u32 host_max, const char **path, bool *tls) {
    const char *p = url;
    *tls = !kstrncmp(p, "https://", 8);
    if (*tls) p += 8;
    else if (!kstrncmp(p, "http://", 7)) p += 7;
    else return false;
    split_host(p, host, host_max, path);
    for (char *h = host; *h; h++) *h = lower(*h);
    char *colon = kstrchr(host, ':');
    if (colon) *colon = '\0';
    return host[0] != '\0';
}
static void web_cookie_get_cb(void *ctx, const char *url, char *out, size_t cap) {
    (void)ctx;
    char host[160]; const char *path; bool tls;
    if (cap) out[0] = '\0';
    if (cap > 8 && url_parts(url, host, sizeof host, &path, &tls)) cookie_line(host, path, tls, true, out, (u32)cap);
}
static void web_cookie_set_cb(void *ctx, const char *url, const char *text) {
    (void)ctx;
    char host[160]; const char *path; bool tls;
    if (text && url_parts(url, host, sizeof host, &path, &tls)) cookie_store(host, text, (u32)kstrlen(text), true);
}

extern const unsigned char web_font_sans_start[], web_font_sans_end[];
extern const unsigned char web_font_sans_bold_start[], web_font_sans_bold_end[];
extern const unsigned char web_font_mono_start[], web_font_mono_end[];
extern const unsigned char web_font_mono_bold_start[], web_font_mono_bold_end[];
extern const unsigned char web_font_fallback_start[], web_font_fallback_end[];

static const unsigned char *web_font_cb(void *ctx, int face, size_t *len) {
    (void)ctx;
    const unsigned char *a = NULL, *b = NULL;
    switch (face) {
    case WEB_FONT_SANS:      a = web_font_sans_start;      b = web_font_sans_end;      break;
    case WEB_FONT_SANS_BOLD: a = web_font_sans_bold_start; b = web_font_sans_bold_end; break;
    case WEB_FONT_MONO:      a = web_font_mono_start;      b = web_font_mono_end;      break;
    case WEB_FONT_MONO_BOLD: a = web_font_mono_bold_start; b = web_font_mono_bold_end; break;
    case WEB_FONT_FALLBACK:  a = web_font_fallback_start;  b = web_font_fallback_end;  break;
    default: break;
    }
    if (len) *len = (a && b && b >= a) ? (size_t)(b - a) : 0;
    return a;
}

static void web_random_cb(void *ctx, unsigned char *out, size_t n) { (void)ctx; net_random(out, (u32)n); }
static uint64_t web_now_cb(void *ctx) { (void)ctx; return (uint64_t)timer_ms(); }
static void web_log_cb(void *ctx, const char *msg) { (void)ctx; serial_write("[web] "); serial_write(msg); serial_write("\n"); }

void browser_engine_init(void) {
    static bool done;
    if (done) return;
    web_platform_t p = {0};
    p.fetch = web_fetch_cb;
    p.request = web_request_cb;
    p.cookie_get = web_cookie_get_cb;
    p.cookie_set = web_cookie_set_cb;
    p.random = web_random_cb;
    p.media = web_media_cb;
    p.media_state = web_media_state_cb;
    p.lock = web_lock_cb;
    p.unlock = web_unlock_cb;
    p.mse_play = web_mse_play_cb;
    p.media_ctl = web_media_ctl_cb;
    p.media_info = web_media_info_cb;
    p.net_start = web_net_start_cb;
    p.net_poll = web_net_poll_cb;
    /* p.fetch_start (module prefetch) stays off: several requests at once stalled the network stack
       (shared state across net_wait_relax); p.wait is harmless */
    p.wait = web_wait_cb;
    (void)web_fetch_start_cb;
    p.net_cancel = web_net_cancel_cb;
    p.video_frame = web_video_frame_cb;
    p.font_data = web_font_cb;
    p.now_ms = web_now_cb;
    p.log = web_log_cb;
    web_init(&p);
    done = true;
}

/* Images a page's scripts added after load (the loader stops once a page has
 * none left): hand the page back to the worker. GUI task. */
void browser_fetch_more_images(web_page_t *pg) {
    if (!pg || s_task < 0) return;
    u64 f = irq_off();
    bool idle = !s_img_page && !s_pending;
    if (idle) s_img_page = pg;
    /* Queued for this page but the worker is not at it: a wake that came before it went to sleep
       is lost (it sleeps on s_pending only), and the page's later images never came. Wake it again. */
    bool stuck = !idle && s_img_page == pg && !s_img_busy && !s_pending;
    irq_on(f);
    if (idle || stuck) task_wake(s_task);
}

/* ── Worker ──────────────────────────────────────────────────────── */

/* Load images of the page the GUI is showing, one at a time, until done or
 * a new request arrives. */
static void load_images(void) {
    for (;;) {
        u64 f = irq_off();
        web_page_t *pg = s_img_page;
        if (!pg || s_pending) { irq_on(f); return; }
        s_img_busy = true; s_img_cur = pg;
        irq_on(f);
        int left = web_page_load_images(pg, 1);
        f = irq_off();
        s_img_busy = false; s_img_cur = NULL;
        web_page_t *dead = s_free_after;
        s_free_after = NULL;
        if (left == 0 && s_img_page == pg) s_img_page = NULL;
        irq_on(f);
        if (dead) web_page_free(dead);
        if (left == 0) return;
    }
}

static void worker(void) {
    for (;;) {
        if (!s_pending) load_images();
        task_block_unless(&s_pending);          /* sleep until a request arrives */
        if (!s_pending) continue;
        u64 f = irq_off();
        kmemcpy(s_run_url, s_req_url, BF_URL_MAX);
        kmemcpy(s_run_ref, s_req_ref, BF_URL_MAX);
        s_run_post = s_req_post; s_req_post = NULL;
        s_run = s_req;
        s_pending = false; s_done = false; s_running = true;
        web_page_t *stale = s_page, *stale_up = s_update;   /* superseded, never taken */
        s_page = NULL; s_update = NULL;
        int vw = s_vw, vh = s_vh;
        irq_on(f);
        if (stale) web_page_free(stale);
        if (stale_up) web_page_free(stale_up);
        s_t0 = timer_ms();

        size_t len = 0;
        char final_url[BF_URL_MAX];
        unsigned char *body = fetch_core(s_run_post ? "POST" : "GET", s_run_url, "application/x-www-form-urlencoded",
                                         (const u8 *)s_run_post, s_run_post ? (u32)kstrlen(s_run_post) : 0,
                                         s_run_post ? s_run_ref : NULL, BF_DOC_MAX, false, &len, final_url, sizeof final_url);
        if (s_run_post) { kfree(s_run_post); s_run_post = NULL; }
        web_page_t *pg = NULL;
        int n = -1;
        /* Not every address is a page. A picture is shown on a plain page; anything
         * that is not text (archives, PDFs, programs, or a file the server marks as an
         * attachment) is a download. */
        if (body && s_ctype[0]) {
            bool text = has_word(s_ctype, "text/") || has_word(s_ctype, "html") || has_word(s_ctype, "xml") ||
                        has_word(s_ctype, "json") || has_word(s_ctype, "javascript");
            if (has_word(s_ctype, "image/") && !has_word(s_ctype, "svg")) {
                kfree(body);
                body = (unsigned char *)kmalloc(BF_URL_MAX + 256);
                if (body) {
                    ksprintf((char *)body, "<html><head><title>Picture</title></head><body style=\"margin:0;background:#16181d;text-align:center\">"
                                           "<img src=\"%s\" style=\"max-width:100%%\"></body></html>", final_url[0] ? final_url : s_run_url);
                    len = kstrlen((char *)body);
                }
            } else if (!text) {
                f = irq_off();
                u8 *old = s_dl_data;
                s_dl_data = body; s_dl_len = (u32)len;
                irq_on(f);
                if (old) kfree(old);
                body = NULL;
                n = -2;                                    /* tells the GUI: take the download */
                if (final_url[0]) kstrncpy(s_run_url, final_url, BF_URL_MAX - 1);
            }
        }
        if (body) {
            n = (int)len;
            /* keep a copy for the source view / legacy renderer */
            u32 keep = len < BF_RESP_SZ - 1 ? (u32)len : BF_RESP_SZ - 1;
            kmemcpy(s_resp, body, keep); s_resp[keep] = '\0';
            if (final_url[0]) kstrncpy(s_run_url, final_url, BF_URL_MAX - 1);
            /* Progressive load, step 1: the page without scripts, shown at once. */
            if (!s_pending) pg = web_page_load_ex(s_run_url, (const char *)body, len, vw, vh, WEB_LOAD_NO_SCRIPTS);
        }

        int plain_h = pg ? web_page_height(pg) : 0;        /* measured before the GUI can take the page */
        f = irq_off();
        bool wanted = fetch_token_matches(&s_run, &s_cur) && !s_pending;
        if (wanted) s_page = pg;
        s_n = n; s_running = false; s_done = true;
        irq_on(f);
        if (!wanted && pg) web_page_free(pg);

        /* Step 2: run the scripts in a second build of the same document and
         * hand it over as an update. Separate page objects mean the GUI
         * never paints a page whose DOM a script is mutating. */
        if (wanted && pg && body && web_page_has_scripts(pg)) {
            web_page_t *full = web_page_load_ex(s_run_url, (const char *)body, len, vw, vh, 0);
            /* Scripts that ran out of time can leave less than they found (a page
             * emptied for a redraw that never came). If the scripted page is a
             * fraction of the plain one, the plain one stays. */
            if (full && plain_h > vh && web_page_height(full) * 3 < plain_h) { web_page_free(full); full = NULL; }
            web_page_t *drop = full;
            f = irq_off();
            if (full && s_cur.gen == s_run.gen && !s_pending) {   /* nothing newer requested */
                if (s_page) { drop = s_page; s_page = full; }     /* preview untaken: replace */
                else { drop = s_update; s_update = full; s_update_tok = s_run; }
            }
            irq_on(f);
            if (drop) web_page_free(drop);
        }
        if (body) kfree(body);
    }
}

/* Run fn(arg) on a dedicated 2 MB stack. The GUI task lives on the 64 KB
 * boot stack, too small for QuickJS (scripts recurse deeply; the engine's
 * stack limit is 1 MB). Never re-entered: only the GUI task calls it. */
#define BF_JS_STACK (2u << 20)
static u8 *s_js_stack;

void browser_js_call(void (*fn)(void *), void *arg) {
    if (!s_js_stack) s_js_stack = (u8 *)kmalloc(BF_JS_STACK);
    if (!s_js_stack) { fn(arg); return; }
    u64 top = ((u64)(uintptr_t)(s_js_stack + BF_JS_STACK)) & ~(u64)15;
    __asm__ volatile(
        "mov %%rsp, %%rbx\n\t"
        "mov %0, %%rsp\n\t"
        "call *%1\n\t"
        "mov %%rbx, %%rsp\n\t"
        :
        : "r"(top), "r"(fn), "D"(arg)
        : "rbx", "rax", "rcx", "rdx", "rsi", "r8", "r9", "r10", "r11", "memory", "cc",
          "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
          "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}

static void free_page_cb(void *p) { web_page_free((web_page_t *)p); }

void browser_fetch_set_viewport(int w, int h) {
    if (w > 64) s_vw = w;
    if (h > 64) s_vh = h;
}

void browser_fetch_submit(u32 owner, u32 tab, const char *url) {
    browser_engine_init();
    if (s_task < 0) {
        s_task = task_create("browser-fetch", worker);
        if (s_task >= 0) task_set_timeslice(s_task, BF_TIMESLICE_MS * PIT_HZ / 1000);
    }
    /* A POST form was just submitted in the engine: its body rides with this request. */
    char ref[BF_URL_MAX]; ref[0] = '\0';
    char *eb = web_take_post_body(ref, sizeof ref), *pb = NULL;
    if (eb) {
        u32 bl = (u32)kstrlen(eb);
        pb = (char *)kmalloc(bl + 1);
        if (pb) kmemcpy(pb, eb, bl + 1);
        free(eb);
    }
    u64 f = irq_off();
    char *stale_post = s_req_post;
    s_req_post = pb;
    kmemcpy(s_req_ref, ref, BF_URL_MAX);
    s_cur.gen++; s_cur.owner = owner; s_cur.tab = tab;
    s_req = s_cur;
    kstrncpy(s_req_url, url, BF_URL_MAX - 1); s_req_url[BF_URL_MAX - 1] = '\0';
    s_pending = true;
    irq_on(f);
    if (stale_post) kfree(stale_post);
    task_wake(s_task);
}

void browser_fetch_cancel(u32 owner) {
    u64 f = irq_off();
    if (s_cur.owner == owner) { s_cur.owner = 0; s_cur.gen++; }
    irq_on(f);
}

bool browser_fetch_take(u32 owner, u32 tab, char *url_out, u32 url_max, int *n_out, web_page_t **page_out) {
    u64 f = irq_off();
    bool mine = s_done && s_cur.owner == owner && s_cur.tab == tab &&
                fetch_token_matches(&s_run, &s_cur);
    if (mine) {
        kstrncpy(url_out, s_run_url, url_max - 1); url_out[url_max - 1] = '\0';
        *n_out = s_n;
        if (page_out) *page_out = s_page;
        if (s_page) s_img_page = s_page;        /* keep loading its images */
        s_page = NULL;
        s_done = false;
        s_cur.owner = 0;                        /* consumed */
    }
    irq_on(f);
    if (mine && page_out && *page_out && s_task >= 0) task_wake(s_task);
    return mine;
}

bool browser_fetch_take_update(u32 owner, u32 tab, web_page_t **page_out) {
    u64 f = irq_off();
    bool mine = s_update && s_update_tok.owner == owner && s_update_tok.tab == tab &&
                s_update_tok.gen == s_cur.gen;
    if (mine) {
        *page_out = s_update;
        s_update = NULL;
        s_img_page = *page_out;                 /* images now load for this one */
    }
    irq_on(f);
    if (mine && s_task >= 0) task_wake(s_task);
    return mine;
}

void browser_fetch_release_page(web_page_t *pg) {
    if (!pg) return;
    u64 f = irq_off();
    bool defer = false;
    if (s_img_page == pg) s_img_page = NULL;
    /* The worker may be loading this page's images although s_img_page already
     * points at its successor (browser_fetch_take_update): it frees it after. */
    if (s_img_busy && s_img_cur == pg) { s_free_after = pg; defer = true; }
    irq_on(f);
    if (!defer) browser_js_call(free_page_cb, pg);   /* frees a JS runtime: big stack */
}

/* The file the last request turned out to be (n == -2 from browser_fetch_take).
 * The caller kfree()s it. */
bool browser_fetch_take_download(u8 **data, u32 *len) {
    u64 f = irq_off();
    u8 *d = s_dl_data;
    *len = s_dl_len;
    s_dl_data = NULL;
    irq_on(f);
    *data = d;
    return d != NULL;
}

bool  browser_fetch_busy(u32 owner, u32 tab) { return s_cur.owner == owner && s_cur.tab == tab; }
char *browser_fetch_buffer(void)      { return s_resp; }
u32   browser_fetch_buffer_size(void) { return BF_RESP_SZ; }
u32   browser_fetch_elapsed_ms(void)  { return s_running ? timer_ms() - s_t0 : 0; }
