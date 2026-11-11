/* kernel/pkgrepo_net.c -- remote package repository client.
 *
 * Config  /var/pkg/repo.conf   url=<http(s)://host[:port]/path/>   key=<secret>
 * Index   /var/pkg/repo-index.txt  (cached copy of <url>/index.txt)
 *
 * Trust model: CareOS's TLS does not validate certificates yet, so HTTPS here
 * gives confidentiality only. Integrity comes from the index: every package
 * has a SHA-256 in the index and is rejected on mismatch, and when a `key=` is
 * configured the index itself must carry a valid HMAC-SHA256 trailer. Without
 * a key the index is only as trustworthy as the transport. */
#include "kernel.h"
#include "pkgrepo_net.h"
#include "../apps/http_parse.h"
#include "../apps/store_model.h"

#define DEFAULT_URL "http://10.0.2.2:8080/careos-repo/"   /* QEMU user-net host */
#define CONF_PATH   "/var/pkg/repo.conf"
#define IDX_PATH    "/var/pkg/repo-index.txt"
#define INDEX_MAX   (64u * 1024u)
#define PKG_MAX     (4u * 1024u * 1024u)

static char g_err[96];
static repo_index_t *g_idx;          /* cached parse */
static bool g_idx_tried;

const char *pkgrepo_last_error(void) { return g_err; }
static void seterr(const char *a, const char *b) {
    kstrcpy(g_err, a);
    if (b) { u32 l = kstrlen(g_err); kstrncpy(g_err + l, b, sizeof g_err - l - 1); g_err[sizeof g_err - 1] = '\0'; }
}

static void sha_fn(const u8 *d, u32 n, u8 *out) { sha256(d, n, out); }

/* -- config ------------------------------------------------------------- */
typedef struct { char url[160]; u8 key[64]; u32 klen; } conf_t;

static void conf_load(conf_t *c) {
    kmemset(c, 0, sizeof *c);
    kstrcpy(c->url, DEFAULT_URL);
    fs_node_t *f = vfs_resolve_path(CONF_PATH);
    if (!f || f->type != FS_FILE) return;
    const char *t = vfs_file_str(f);
    while (*t) {
        const char *e = t; while (*e && *e != '\n') e++;
        u32 n = (u32)(e - t);
        while (n && (t[n - 1] == '\r' || t[n - 1] == ' ')) n--;
        if (n > 4 && !kstrncmp(t, "url=", 4) && n - 4 < sizeof c->url) { kmemcpy(c->url, t + 4, n - 4); c->url[n - 4] = '\0'; }
        else if (n > 4 && !kstrncmp(t, "key=", 4)) {
            u32 kn = n - 4; if (kn > sizeof c->key) kn = sizeof c->key;
            kmemcpy(c->key, t + 4, kn); c->klen = kn;
        }
        t = *e ? e + 1 : e;
    }
}

static void conf_save(const conf_t *c) {
    fs_node_t *var = vfs_find(vfs_root(), "var");
    if (!var) var = vfs_mkdir(vfs_root(), "var");
    fs_node_t *pk = var ? vfs_find(var, "pkg") : NULL;
    if (!pk && var) pk = vfs_mkdir(var, "pkg");
    if (!pk) return;
    fs_node_t *f = vfs_find(pk, "repo.conf");
    if (!f) f = vfs_mkfile(pk, "repo.conf");
    if (!f) return;
    char b[300 + 64 + 16]; kstrcpy(b, "url="); kstrcat(b, c->url); kstrcat(b, "\n");
    if (c->klen) { u32 l = kstrlen(b); kstrcpy(b + l, "key="); l += 4; kmemcpy(b + l, c->key, c->klen); b[l + c->klen] = '\0'; kstrcat(b, "\n"); }
    vfs_write(f, b, kstrlen(b));
}

/* "https://host:port/base/" -> pieces. Base path always starts and ends with '/'. */
static bool url_split(const char *url, bool *tls, char *host, u32 hmax, u16 *port, char *base, u32 bmax) {
    const char *p = url;
    if (!kstrncmp(p, "https://", 8)) { *tls = true; p += 8; *port = 443; }
    else if (!kstrncmp(p, "http://", 7)) { *tls = false; p += 7; *port = 80; }
    else return false;
    u32 h = 0;
    while (*p && *p != '/' && *p != ':' && h + 1 < hmax) host[h++] = *p++;
    host[h] = '\0';
    if (!h) return false;
    if (*p == ':') { p++; u32 pt = 0; while (*p >= '0' && *p <= '9') pt = pt * 10 + (u32)(*p++ - '0'); if (pt && pt < 65536) *port = (u16)pt; }
    if (*p != '/') { kstrcpy(base, "/"); return true; }
    u32 b = 0;
    while (*p && b + 2 < bmax) base[b++] = *p++;
    if (b && base[b - 1] != '/') base[b++] = '/';
    base[b] = '\0';
    return true;
}

/* GET <base><rel>; returns kmalloc'd body (NUL-terminated) and length, or NULL. */
static u8 *fetch(const conf_t *c, const char *rel, u32 max_body, u32 *len_out) {
    bool tls; char host[64], base[128]; u16 port;
    if (!url_split(c->url, &tls, host, sizeof host, &port, base, sizeof base)) { seterr("bad repository url", 0); return NULL; }
    char path[256];
    kstrcpy(path, base); kstrcat(path, rel);
    u32 cap = max_body + 4096;
    char *resp = (char *)kmalloc(cap);
    if (!resp) { seterr("out of memory", 0); return NULL; }
    int n = tls ? https_get(host, path, resp, cap) : http_get(host, port, path, resp, cap);
    if (n <= 0) { seterr("download failed: ", net_last_error()); kfree(resp); return NULL; }
    int st = http_status_code(resp, (u32)n);
    if (st != 200) {
        char s[12]; kutoa((u32)st, s, 10);
        seterr("server replied HTTP ", s); kfree(resp); return NULL;
    }
    u32 off = http_body_offset(resp, (u32)n);
    u32 bl = (u32)n - off;
    if (http_is_chunked(resp, (u32)n)) { bl = http_dechunk(resp + off, bl); }
    if (bl > max_body) { seterr("response too large", 0); kfree(resp); return NULL; }
    for (u32 q = 0; q < bl; q++) resp[q] = resp[off + q];   /* dest < src: forward copy is safe */
    resp[bl] = '\0';
    *len_out = bl;
    return (u8 *)resp;
}

/* -- index cache --------------------------------------------------------- */
static bool write_var(const char *name, const void *data, u32 len) {
    fs_node_t *var = vfs_find(vfs_root(), "var");
    if (!var) var = vfs_mkdir(vfs_root(), "var");
    fs_node_t *pk = var ? vfs_find(var, "pkg") : NULL;
    if (!pk && var) pk = vfs_mkdir(var, "pkg");
    if (!pk) return false;
    fs_node_t *f = vfs_find(pk, name);
    if (!f) f = vfs_mkfile(pk, name);
    return f && vfs_write(f, (const char *)data, len) >= 0;
}

static void idx_free(void) { if (g_idx) { kfree(g_idx); g_idx = NULL; } }

static bool idx_parse_into(const u8 *text, u32 len, const conf_t *c) {
    repo_index_t *ix = (repo_index_t *)kmalloc(sizeof *ix);
    if (!ix) { seterr("out of memory", 0); return false; }
    char err[96];
    if (!repo_index_parse((const char *)text, len, ix, c->klen ? c->key : NULL, c->klen, sha_fn, err, sizeof err)) {
        seterr("index rejected: ", err); kfree(ix); return false;
    }
    idx_free();
    g_idx = ix;
    return true;
}

const repo_index_t *pkgrepo_cached(void) {
    if (g_idx) return g_idx;
    if (g_idx_tried) return NULL;
    g_idx_tried = true;
    fs_node_t *f = vfs_resolve_path(IDX_PATH);
    if (!f || f->type != FS_FILE || !f->size) return NULL;
    conf_t c; conf_load(&c);
    return idx_parse_into((const u8 *)vfs_file_str(f), f->size, &c) ? g_idx : NULL;
}

int pkgrepo_sync(void) {
    conf_t c; conf_load(&c);
    u32 len = 0;
    u8 *body = fetch(&c, "index.txt", INDEX_MAX, &len);
    if (!body) return -1;
    bool ok = idx_parse_into(body, len, &c);
    if (ok) { write_var("repo-index.txt", body, len); g_idx_tried = true; }
    kfree(body);
    return ok ? 0 : -1;
}

/* -- installed lookup ----------------------------------------------------- */
static bool inst_cb(const char *name, char *ver, void *ctx) {
    (void)ctx;
    for (u32 i = 0; i < carepkg_count(); i++) {
        char n[32], v[16], d[128], c[32]; bool inst;
        if (carepkg_get_info(i, n, v, d, c, &inst) && inst && !kstrcmp(n, name)) { kstrcpy(ver, v); return true; }
    }
    return false;
}

/* -- install --------------------------------------------------------------- */
#define PLAN_MAX 16
static void tmp_name(char *out, const char *name) {
    kstrcpy(out, "pkgrepo-"); kstrcat(out, name); kstrcat(out, ".care");
}
static fs_node_t *tmp_dir(void) {
    fs_node_t *t = vfs_find(vfs_root(), "tmp");
    return t ? t : vfs_mkdir(vfs_root(), "tmp");
}

int pkgrepo_install(const char *name) {
    g_err[0] = '\0';
    const repo_index_t *ix = pkgrepo_cached();
    if (!ix) { terminal_writeln("pkg: no repository index; fetching..."); if (pkgrepo_sync() < 0) { terminal_write("pkg: "); terminal_writeln(g_err); return -1; } ix = g_idx; }
    u32 order[PLAN_MAX]; char err[96];
    int n = repo_resolve(ix, name, inst_cb, NULL, order, PLAN_MAX, err, sizeof err);
    if (n < 0) { seterr(err, 0); terminal_write("pkg: "); terminal_writeln(err); return -1; }
    if (n == 0) { terminal_writeln("pkg: nothing to do"); return 0; }

    conf_t c; conf_load(&c);
    fs_node_t *td = tmp_dir();
    if (!td) { seterr("no /tmp", 0); return -1; }
    terminal_write("pkg: will install:");
    for (int i = 0; i < n; i++) { terminal_write(" "); terminal_write(ix->pkg[order[i]].name); terminal_write("-"); terminal_write(ix->pkg[order[i]].version); }
    terminal_writeln("");

    /* Phase 1: download and verify everything before touching the system. */
    int got = 0, rc = 0;
    for (int i = 0; i < n; i++) {
        const repo_pkg_t *p = &ix->pkg[order[i]];
        if (p->size > PKG_MAX) { seterr("package too large: ", p->name); rc = -1; break; }
        terminal_write("pkg: fetching "); terminal_writeln(p->name);
        u32 len = 0;
        u8 *body = fetch(&c, p->file, p->size ? p->size : PKG_MAX, &len);
        if (!body) { rc = -1; break; }
        if (!repo_verify_package(p, body, len, sha_fn)) {
            seterr("integrity check FAILED (sha256/size mismatch) for ", p->name);
            kfree(body); rc = -1; break;
        }
        char fn[64]; tmp_name(fn, p->name);
        fs_node_t *f = vfs_find(td, fn);
        if (!f) f = vfs_mkfile(td, fn);
        if (!f || vfs_write(f, (const char *)body, len) < 0) { seterr("cannot stage ", p->name); kfree(body); rc = -1; break; }
        kfree(body);
        got++;
    }
    /* Phase 2: install in dependency order (replace in place when upgrading). */
    for (int i = 0; rc == 0 && i < n; i++) {
        const repo_pkg_t *p = &ix->pkg[order[i]];
        char fn[64], path[96], iv[16];
        tmp_name(fn, p->name);
        kstrcpy(path, "/tmp/"); kstrcat(path, fn);
        if (inst_cb(p->name, iv, NULL)) carepkg_remove(p->name);
        if (carepkg_install(path) != 0) { seterr("install failed for ", p->name); rc = -1; }
    }
    for (int i = 0; i < got; i++) {
        char fn[64]; tmp_name(fn, ix->pkg[order[i]].name);
        fs_node_t *f = vfs_find(td, fn);
        if (f) vfs_delete(f);
    }
    if (rc) { terminal_write("pkg: "); terminal_writeln(g_err); }
    return rc;
}

/* -- terminal ----------------------------------------------------------------- */
static void show_row(const repo_pkg_t *p, const char *state) {
    char b[160]; kstrcpy(b, p->name);
    u32 l = kstrlen(b); while (l < 18) b[l++] = ' '; b[l] = '\0';
    kstrcat(b, p->version);
    l = kstrlen(b); while (l < 28) b[l++] = ' '; b[l] = '\0';
    kstrcat(b, state);
    l = kstrlen(b); while (l < 40) b[l++] = ' '; b[l] = '\0';
    kstrcat(b, p->description);
    terminal_writeln(b);
}

static bool contains_ci(const char *h, const char *needle) {
    if (!needle[0]) return true;
    for (; *h; h++) {
        u32 i = 0;
        while (needle[i] && h[i]) {
            char a = h[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            i++;
        }
        if (!needle[i]) return true;
    }
    return false;
}

static const repo_index_t *need_index(void) {
    const repo_index_t *ix = pkgrepo_cached();
    if (!ix) terminal_writeln("pkg: no repository index yet. Run: carepkg update");
    return ix;
}

bool pkgrepo_run(const char *cmd, const char *arg) {
    if (!arg) arg = "";
    if (!kstrcmp(cmd, "update")) {
        conf_t c; conf_load(&c);
        terminal_write("pkg: fetching index from "); terminal_writeln(c.url);
        if (pkgrepo_sync() < 0) { terminal_write("pkg: "); terminal_writeln(g_err); return true; }
        const repo_index_t *ix = g_idx;
        char n[12]; kutoa(ix->count, n, 10);
        terminal_write("pkg: "); terminal_write(n); terminal_write(" packages");
        terminal_writeln(ix->signed_ok ? " (index signature OK)" : ix->has_hmac ? " (index has a signature but no repo key is set)" : " (index unsigned; per-package SHA-256 only)");
        u32 up[PKGREPO_MAX]; u32 nu = repo_upgrades(ix, inst_cb, NULL, up, PKGREPO_MAX);
        if (nu) { kutoa(nu, n, 10); terminal_write("pkg: "); terminal_write(n); terminal_writeln(" upgrade(s) available; run: carepkg upgrade"); }
        else terminal_writeln("pkg: everything is up to date");
        return true;
    }
    if (!kstrcmp(cmd, "upgrade")) {
        const repo_index_t *ix = need_index();
        if (!ix) return true;
        u32 up[PKGREPO_MAX]; u32 nu = repo_upgrades(ix, inst_cb, NULL, up, PKGREPO_MAX);
        if (!nu) { terminal_writeln("pkg: nothing to upgrade"); return true; }
        char names[PKGREPO_MAX][32];
        for (u32 i = 0; i < nu; i++) kstrcpy(names[i], ix->pkg[up[i]].name);
        for (u32 i = 0; i < nu; i++) {
            if (arg[0] && kstrcmp(arg, names[i])) continue;
            pkgrepo_install(names[i]);
            ix = g_idx ? g_idx : ix;
        }
        return true;
    }
    if (!kstrcmp(cmd, "search") || !kstrcmp(cmd, "available") || !kstrcmp(cmd, "avail")) {
        const repo_index_t *ix = need_index();
        if (!ix) return true;
        terminal_writeln("NAME              VERSION     STATE         DESCRIPTION");
        for (u32 i = 0; i < ix->count; i++) {
            const repo_pkg_t *p = &ix->pkg[i];
            if (!contains_ci(p->name, arg) && !contains_ci(p->description, arg)) continue;
            char iv[16]; const char *st = "available";
            if (inst_cb(p->name, iv, NULL)) st = care_version_cmp(p->version, iv) > 0 ? "upgradable" : "installed";
            show_row(p, st);
        }
        return true;
    }
    if (!kstrcmp(cmd, "repo")) {
        conf_t c; conf_load(&c);
        if (arg[0]) {
            if (kstrncmp(arg, "http://", 7) && kstrncmp(arg, "https://", 8)) { terminal_writeln("usage: carepkg repo <http(s)://host/path/>"); return true; }
            kstrncpy(c.url, arg, sizeof c.url - 1); c.url[sizeof c.url - 1] = '\0';
            conf_save(&c); idx_free(); g_idx_tried = false;
            terminal_writeln("pkg: repository url saved; run: carepkg update");
        } else {
            terminal_write("repository: "); terminal_writeln(c.url);
            terminal_writeln(c.klen ? "index key:  configured (index must be signed)" : "index key:  none (set key= in /var/pkg/repo.conf)");
        }
        return true;
    }
    if (!kstrcmp(cmd, "install")) {
        /* carepkg install <name> from the repository (paths are handled by carepkg). */
        pkgrepo_install(arg);
        return true;
    }
    return false;
}

/* Before `carepkg remove`: name installed packages that depend on it (per the
 * cached index; local-only packages are not covered). Returns the count. */
u32 pkgrepo_warn_dependents(const char *name) {
    const repo_index_t *ix = pkgrepo_cached();
    if (!ix) return 0;
    u32 d[PKGREPO_MAX], n = repo_dependents(ix, name, d, PKGREPO_MAX), shown = 0;
    for (u32 i = 0; i < n; i++) {
        char iv[16];
        if (!inst_cb(ix->pkg[d[i]].name, iv, NULL)) continue;
        if (!shown) terminal_write("pkg: warning: still needed by:");
        terminal_write(" "); terminal_write(ix->pkg[d[i]].name);
        shown++;
    }
    if (shown) terminal_writeln("");
    return shown;
}
