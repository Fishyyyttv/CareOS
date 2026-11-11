# CareOS package repository

A repository is a plain static directory served over HTTP or HTTPS. The device
fetches `index.txt`, resolves dependencies, downloads `.care` packages,
verifies their SHA-256 and hands them to the existing installer (`carepkg`).
The Store app (Packages) shows what the repository offers and which installed
packages have updates.

```
repo/
  index.txt                      CAREREPO 1 index (optional trailing HMAC)
  pkgs/textutil-1.1.0.care
  pkgs/hello-pkg-1.0.0.care
```

## Publishing a repository (host side)

Needs only Python 3 (Windows, WSL or Linux).

1. Make a source directory per package with a `package.ini` and the files to
   ship (see `sdk/packages/` for three samples):

   ```ini
   name=hello-pkg
   version=1.0.0
   description=Sample app that depends on textutil
   author=You
   category=Utilities
   permissions=fs.read
   deps=textutil>=1.0.0
   ```

   `exec` and `icon` are inferred from a `main`/`run`/`start` file and an
   `icon.*` file, exactly as `tools/care-pack.py` does. Prebuilt `.care` files
   can be passed instead of directories.

2. Build the repo:

   ```
   python3 tools/careos-repo.py build --out repo/ --key MY_SECRET \
       --title "My repo" sdk/packages/textutil sdk/packages/hello-pkg
   python3 tools/careos-repo.py verify repo/ --key MY_SECRET
   python3 tools/careos-repo.py list repo/
   ```

   `--key` is optional (see Trust model). Keep keys at 64 bytes or fewer.
   Only the newest version of each name is published; stale files in
   `repo/pkgs/` are removed.

3. Host `repo/` anywhere that serves static files:

   ```
   cd repo/.. && python3 -m http.server 8080      # then use http://<host>:8080/repo/
   ```

   Under QEMU user networking the host is `10.0.2.2`, which is the default
   repository URL baked into the client (`http://10.0.2.2:8080/careos-repo/`).

To release an update, bump `version` in `package.ini` and rebuild. Versions
are dotted numbers (`1.10.0` > `1.9.2`).

## Using it on the device

Terminal (`carepkg` or the shorter alias `pkg`):

| Command | What it does |
| --- | --- |
| `pkg repo [url]` | show or set the repository URL (saved in `/var/pkg/repo.conf`) |
| `pkg update` | download and verify the index, report available upgrades |
| `pkg search [text]` | list repository packages with state (available / installed / upgradable) |
| `pkg install <name>` | resolve dependencies, download everything, verify, then install in order |
| `pkg upgrade [name]` | upgrade installed packages that have a newer version in the index |
| `pkg remove <name>` | uninstall (warns if an installed package depends on it, per the index) |

`pkg install foo` with a bare name that is not a file here installs from the
repository; `pkg install /path/foo.care` still installs a local file.

All downloads are verified before anything on the system is touched; if any
package fails its hash/size check, nothing is installed. Upgrades replace the
old version in place (remove, then install); there is no rollback of the old
files if the new install itself fails after verification.

Store app: Discover has a **Check repository** button that fetches the index.
Repository packages appear alongside local `.care` files; a newer version of
something installed produces the **Updates** sidebar badge, the "updates
ready" banner and an **Update** button on the card. Fetching blocks the UI
until the server answers (the same constraint as the terminal commands).

## Index format

```
CAREREPO 1
title=My repo
updated=2026-11-08
---PACKAGES---
PKG
name=hello-pkg
version=1.0.0
description=Sample app that depends on textutil
category=Utilities
file=pkgs/hello-pkg-1.0.0.care      # relative; no "..", "/" prefix, spaces, ? or #
size=274                            # bytes of the .care file
sha256=<64 hex>                     # of the .care file
deps=textutil>=1.0.0,other          # optional; ">=" gives a minimum version

PKG
...
---END---
HMAC <64 hex>                       # optional signature line
```

The parser rejects entries without `name`, `file` or a valid `sha256`.
Limits: 48 packages, 64 KiB index, 4 MiB per package.

### Dependencies

Resolution is depth-first: dependencies are installed before the package that
needs them. A dependency that is already installed at a satisfying version is
skipped; one that is installed but too old is upgraded; one that is neither in
the repository nor installed is an error (`missing dependency`), as are
version constraints no repository version satisfies and dependency cycles.
The packed `.care` carries plain dependency names (constraints are stripped by
`careos-repo.py`) because the on-device installer only checks that each named
package is installed.

## Trust model (read this)

* CareOS's TLS client does **not** validate server certificates yet, so
  HTTPS protects against passive eavesdropping only, not against an active
  man-in-the-middle.
* Package integrity therefore rests on the index: each package is rejected
  unless its SHA-256 and size match the index entry.
* The index itself is only authentic if you configure a key. Put the same
  secret you passed to `--key` in `/var/pkg/repo.conf` as `key=<secret>`:

  ```
  url=https://example.org/careos-repo/
  key=MY_SECRET
  ```

  With a key set, an index with no `HMAC` line or a wrong HMAC (HMAC-SHA256
  over every byte before the `HMAC ` line) is rejected. This is a shared
  secret (symmetric), not a public-key signature: anyone who holds the key can
  forge an index. Without a key the index is trusted as delivered.
* Fetched packages run with the privileges any installed package has; only
  point the device at repositories you control.

## Code map

| Path | Role |
| --- | --- |
| `include/pkgrepo.h`, `apps/pkgrepo.c` | pure model: index parser, HMAC-SHA256, hash verification, dependency resolver, upgrade and dependents queries (host-tested) |
| `include/pkgrepo_net.h`, `kernel/pkgrepo_net.c` | HTTP/HTTPS fetch (`http_get` / `https_get`), config, index cache (`/var/pkg/repo-index.txt`), install/upgrade driver, terminal commands |
| `kernel/carepkg.c` | dispatches `update/upgrade/search/repo`, name-based `install`, dependents warning on `remove` |
| `apps/app_pkgmgr.c` | Store UI: repository entries, update badge, Check repository |
| `tools/careos-repo.py` | host tool: build / verify / list |
| `tests/host/test_pkgrepo.c` | `make host-test` unit tests (includes a Python-generated signed index) |
| `sdk/packages/` | sample packages: `textutil`, `hello-pkg`, `quote-of-day` |
