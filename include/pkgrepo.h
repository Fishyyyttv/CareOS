/* apps/pkgrepo.h -- remote package repository model (pure, host-tested).
 *
 * A repository is a static directory served over HTTP(S):
 *     <base>/index.txt            the index (this format)
 *     <base>/pkgs/<name>-<ver>.care
 * built by tools/careos-repo.py. The index lists each package with its
 * SHA-256 and size; an optional trailing "HMAC <hex>" line authenticates the
 * whole index with a shared repo key (HMAC-SHA256), so a plain-HTTP mirror
 * cannot swap hashes. No network or kernel code lives here: the caller feeds
 * bytes in and supplies the hash function. See docs/package-repository.md. */
#ifndef CAREOS_PKGREPO_H
#define CAREOS_PKGREPO_H
#include "pure.h"

#define PKGREPO_MAX 48

typedef void (*pkgrepo_hash_fn)(const u8 *data, u32 len, u8 *out32);

typedef struct {
    char name[32];
    char version[16];
    char description[96];
    char category[32];
    char file[96];          /* path relative to the repo base */
    char deps[96];          /* "a,b>=1.2" */
    u8   sha256[32];
    u32  size;
} repo_pkg_t;

typedef struct {
    char       title[48];
    char       updated[24];
    u32        count;
    bool       signed_ok;   /* a valid HMAC trailer was present and matched */
    bool       has_hmac;    /* a trailer was present */
    repo_pkg_t pkg[PKGREPO_MAX];
} repo_index_t;

/* Parse an index. False if the header is not "CAREREPO 1" or a record lacks
 * name/file/sha256. Entries beyond PKGREPO_MAX are ignored. If key is
 * non-NULL (klen>0) and hash is given, an HMAC trailer is verified and a
 * missing or wrong one makes the parse fail (err says why). */
bool repo_index_parse(const char *text, u32 len, repo_index_t *out,
                      const u8 *key, u32 klen, pkgrepo_hash_fn hash,
                      char *err, u32 errmax);

const repo_pkg_t *repo_find(const repo_index_t *ix, const char *name);

/* hex -> bytes (exactly n bytes, 2n digits). */
bool repo_hex_decode(const char *hex, u8 *out, u32 n);
void repo_hex_encode(const u8 *in, u32 n, char *out);   /* out needs 2n+1 */

/* HMAC-SHA256 built on the supplied SHA-256 (messages up to 64 KiB). */
void repo_hmac_sha256(pkgrepo_hash_fn hash, const u8 *key, u32 klen,
                      const u8 *msg, u32 mlen, u8 *out32);

/* Does a downloaded package match the index entry's size and SHA-256? */
bool repo_verify_package(const repo_pkg_t *p, const u8 *data, u32 len, pkgrepo_hash_fn hash);

/* Dependency "name>=1.2": split into name and optional minimum version. */
void repo_dep_split(const char *dep, u32 depn, char *name, u32 nmax, char *minver, u32 vmax);

/* Installed-version lookup: copy version into ver and return true if installed. */
typedef bool (*repo_installed_fn)(const char *name, char *ver, void *ctx);

/* Work out what to install for `name`, dependencies first, target last.
 * Dependencies already installed at a satisfying version are skipped; an
 * installed dependency that is too old is scheduled as an upgrade. order[]
 * gets index positions; returns the count, or -1 with err set (unknown
 * package, missing dependency, version unsatisfiable, cycle, too many). */
int repo_resolve(const repo_index_t *ix, const char *name, repo_installed_fn inst, void *ctx,
                 u32 *order, u32 max, char *err, u32 errmax);

/* Indexes of installed packages that have a newer version in the repo. */
u32 repo_upgrades(const repo_index_t *ix, repo_installed_fn inst, void *ctx, u32 *out, u32 max);

/* Indexes of packages (per the index) that depend on `name`; used to warn
 * before uninstall. */
u32 repo_dependents(const repo_index_t *ix, const char *name, u32 *out, u32 max);

#endif
