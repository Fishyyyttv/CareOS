#!/bin/bash
# Build a static-pie busybox for the Linux-layer tests into tests/linux/bin/busybox.
# Source: Ubuntu's busybox source package (the archive WSL already trusts),
# fetched with a private apt state so the system's apt configuration is untouched.
# Cache: /mnt/d/careos_work/linux-root/cache/busybox-src
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
C=${BB_CACHE:-/mnt/d/careos_work/linux-root/cache/busybox-src}
W=${BB_WORK:-$HOME/bb-build}
mkdir -p "$C/lists/partial" "$C/etc" "$W"
. /etc/os-release
echo "deb-src http://archive.ubuntu.com/ubuntu ${VERSION_CODENAME} main universe" > "$C/etc/sources.list"
echo "deb-src http://archive.ubuntu.com/ubuntu ${VERSION_CODENAME}-updates main universe" >> "$C/etc/sources.list"
APT="-o Dir::Etc::SourceList=$C/etc/sources.list -o Dir::Etc::SourceParts=/nonexistent -o Dir::State::Lists=$C/lists -o Debug::NoLocking=1"
if ! ls "$C"/busybox_*.dsc >/dev/null 2>&1; then
  apt-get $APT update >/dev/null
  (cd "$C" && apt-get $APT source --download-only busybox)
fi
dsc=$(ls "$C"/busybox_*.dsc | head -1)
if [ -f "$C/busybox.built" ] && [ -z "$BB_REBUILD" ]; then mkdir -p "$HERE/bin"; cp "$C/busybox.built" "$HERE/bin/busybox"; echo "busybox: cached build"; exit 0; fi
rm -rf "$W/src"; mkdir -p "$W/src"
dpkg-source -x "$dsc" "$W/src/bb" >/dev/null
cd "$W/src/bb"
make defconfig >/dev/null
# busybox's PIE option excludes STATIC, so build PIE objects and link static-pie through CFLAGS_busybox (final link only).
sed -i -e 's/^CONFIG_EXTRA_CFLAGS=.*/CONFIG_EXTRA_CFLAGS="-fPIE"/' \
       -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' \
       -e 's/^# CONFIG_FEATURE_PREFER_APPLETS is not set/CONFIG_FEATURE_PREFER_APPLETS=y/' \
       -e 's/^# CONFIG_FEATURE_SH_STANDALONE is not set/CONFIG_FEATURE_SH_STANDALONE=y/' .config
yes "" | make oldconfig >/dev/null
make -j8 busybox CFLAGS_busybox=-static-pie >"$W/build.log" 2>&1 || { tail -30 "$W/build.log"; exit 1; }
mkdir -p "$HERE/bin"
cp busybox "$HERE/bin/busybox"
info=$(file "$HERE/bin/busybox"); echo "$info"
case "$info" in *static-pie*) ;; *) echo "busybox is not static-pie"; exit 1;; esac
grep -q '^CONFIG_FEATURE_SH_STANDALONE=y' .config || { echo "SH_STANDALONE not enabled"; exit 1; }
cp busybox "$C/busybox.built"
{ echo "source: $(basename "$dsc")"; sha256sum "$C"/busybox_*.orig.tar.* | sed 's|/.*/||'; echo "config: defconfig - TC + PREFER_APPLETS + SH_STANDALONE, -fPIE, linked -static-pie"; } > "$HERE/busybox.lock"
cat "$HERE/busybox.lock"
