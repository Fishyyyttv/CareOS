/* include/version.h -- the one place the CareOS version is written.
 *
 * Every user-visible version (boot log, About, Settings, Terminal banner,
 * uname, Pip, the ISO label) comes from here so the strings cannot drift.
 * The build checks that no stale "CareOS 10" / "v9.0" strings remain
 * (make version-check). */
#ifndef CAREOS_VERSION_H
#define CAREOS_VERSION_H

#define CAREOS_VERSION_MAJOR 0
#define CAREOS_VERSION_MINOR 10
#define CAREOS_VERSION_PATCH 0

#define CAREOS_VERSION       "0.10.0"
#define CAREOS_VERSION_SHORT "v0.10"
#define CAREOS_CODENAME      "Next"
#define CAREOS_ARCH          "x86-64"
#define CAREOS_ISO_LABEL     "CAREOS_0_10"

/* "CareOS v0.10" -- the product name as people read it. */
#define CAREOS_NAME          "CareOS " CAREOS_VERSION_SHORT

#endif
