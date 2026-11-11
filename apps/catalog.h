/* apps/catalog.h -- CareHub's catalog model and provider interface (pure; host-tested).
 *
 * CareHub lists packages of five kinds (apps, Pip extensions, widgets, themes,
 * dev tools) from one or more PROVIDERS. A provider knows where packages come
 * from; CareHub only asks it to list entries and to make one available as a
 * local .care file. The built-in "local" provider scans this computer; a
 * remote repository backend registers a second provider with the same two
 * callbacks and everything else (kinds, search, install, updates) just works.
 * There are no ratings: only name, version, description, author, category,
 * kind and tags. */
#ifndef CAREOS_CATALOG_H
#define CAREOS_CATALOG_H
#include "pure.h"

typedef enum { CK_APP = 0, CK_PIP, CK_WIDGET, CK_THEME, CK_DEVTOOL, CK_COUNT } catalog_kind_t;
#define CK_ANY (-1)

const char *catalog_kind_label(u32 kind);        /* "Apps", "Pip extensions", ... (plural, for tabs) */
const char *catalog_kind_id(u32 kind);           /* "app", "pip", "widget", "theme", "devtool" */
/* The kind a package declares (kind=... in its manifest); when absent it is
 * inferred from the category ("Themes", "Widgets", "Pip", "Developer"). */
u32  catalog_kind_of(const char *kind_str, const char *category);

typedef struct {
    char name[32];          /* package id, also the install name */
    char version[16];
    char description[96];
    char category[32];
    char author[32];
    char tags[48];          /* comma separated, lower case */
    u8   kind;              /* catalog_kind_t */
    u8   provider;          /* index into the provider table */
    char ref[160];          /* provider-private: local path, repo URL, ... */
} catalog_entry_t;

typedef struct catalog_provider {
    const char *name;                                         /* "local", "repo", ... */
    /* Refresh and return up to max entries (entry.provider is filled in by the catalog). */
    u32 (*list)(catalog_entry_t *out, u32 max);
    /* Make the package a local .care file and write its path into path.
     * 0 on success. The local provider just returns the file it found. */
    int (*fetch)(const catalog_entry_t *e, char *path, u32 cap);
} catalog_provider_t;

#define CATALOG_MAX_PROVIDERS 4
bool  catalog_register_provider(const catalog_provider_t *p);   /* false: table full; same pointer twice is a no-op true */
u32   catalog_provider_count(void);
const catalog_provider_t *catalog_provider_get(u32 i);
void  catalog_providers_reset(void);                            /* tests */

/* Ask every provider; entries that share a name collapse to the highest
 * version (first provider wins ties). Returns the number kept. */
u32   catalog_collect(catalog_entry_t *out, u32 max);
/* Make e available locally through its provider. */
int   catalog_fetch(const catalog_entry_t *e, char *path, u32 cap);

/* Kind filter (CK_ANY = all) and a case-insensitive query: every word must
 * appear in the name, description, category, tags or kind label. */
bool  catalog_matches(const char *name, const char *desc, const char *category, const char *tags,
                      u32 kind, int kind_filter, const char *query);

#endif
