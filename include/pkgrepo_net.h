/* apps/pkgrepo_net.h -- network side of the package repository client.
 * Model/parsing lives in pkgrepo.c (pure, host-tested); this file fetches
 * over HTTP(S), caches the index in /var/pkg/ and drives carepkg. */
#ifndef CAREOS_PKGREPO_NET_H
#define CAREOS_PKGREPO_NET_H
#include "pkgrepo.h"

/* Terminal entry: `carepkg update|upgrade|search|available|repo|install <name>`.
 * Returns true if cmd was handled here. */
bool pkgrepo_run(const char *cmd, const char *arg);

/* Download and verify the index, cache it. 0 on success. Blocks on the network. */
int  pkgrepo_sync(void);
/* The cached, verified index (loaded from /var/pkg/repo-index.txt), or NULL. */
const repo_index_t *pkgrepo_cached(void);
/* Install (or upgrade) a repo package and its dependencies. 0 on success. */
int  pkgrepo_install(const char *name);
/* Last error text (for UI notifications). */
const char *pkgrepo_last_error(void);
/* Print installed packages that depend on name (cached index); returns count. */
u32 pkgrepo_warn_dependents(const char *name);

#endif
