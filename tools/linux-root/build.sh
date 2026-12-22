#!/bin/bash
# Build careos-linux.img: the Linux guest root (Debian trixie amd64 packages)
# on a 4 KiB-block ext2 disk labelled CareOS-Linux.
#
# Usage (as root in WSL, so extracted files are owned by root):
#   bash tools/linux-root/build.sh [--update]
# --update re-resolves the package closure and rewrites packages.lock;
# without it the lock is used as is (reproducible).
# Downloads and the image live on D: (/mnt/d/careos_work/linux-root);
# the tree is unpacked on the WSL disk, which is much faster than D:.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CACHE=${LXROOT_CACHE:-/mnt/d/careos_work/linux-root}
WORK=${LXROOT_WORK:-/root/cs/linux-root}
LOCK=$HERE/packages.lock
IMG_SIZE=${LXROOT_SIZE:-6G}
MIRROR=https://deb.debian.org/debian

[ "$(id -u)" = 0 ] || { echo "linux-root: run as root (wsl -u root), files must be owned by root" >&2; exit 1; }
mkdir -p "$CACHE/debs" "$WORK"

if [ "${1:-}" = --update ] || [ ! -f "$LOCK" ]; then
  rm -f "$CACHE"/Packages-*.xz
  python3 "$HERE/resolve.py" --roots "$HERE/packages.txt" --cache "$CACHE" --lock "$LOCK"
fi

echo "  LXROOT download"
debs=()
tests=()
while read -r name ver sha file only; do
  case $name in ''|\#*) continue ;; esac
  out=$CACHE/debs/$(basename "$file")
  if [ ! -f "$out" ] || [ "$(sha256sum "$out" | cut -d' ' -f1)" != "$sha" ]; then
    curl -fsSL -o "$out.part" "$MIRROR/$file" || { echo "linux-root: $file is gone from the mirror; run with --update" >&2; exit 1; }
    [ "$(sha256sum "$out.part" | cut -d' ' -f1)" = "$sha" ] || { echo "linux-root: sha256 mismatch for $name" >&2; exit 1; }
    mv "$out.part" "$out"
  fi
  if [ -n "$only" ]; then tests+=("$out $only"); else debs+=("$out"); fi
done < "$LOCK"

echo "  LXROOT extract ${#debs[@]} packages"
T=$WORK/tree
rm -rf "$T"; mkdir -p "$T"
mkdir -p "$T/usr/share/careos"
for d in "${debs[@]}"; do
  dpkg-deb -x "$d" "$T"
  dpkg-deb -W --showformat='${Package}\t${Version}\t${Provides}\n' "$d"          # for the app installer
done > "$T/usr/share/careos/base"

# usr-merge: /bin /sbin /lib /lib64 are links into /usr (trixie layout);
# anything a package still put in the old place moves under /usr.
mkdir -p "$T/usr/bin" "$T/usr/sbin" "$T/usr/lib" "$T/usr/lib64"
for d in bin sbin lib lib64; do
  if [ -d "$T/$d" ] && [ ! -L "$T/$d" ]; then cp -a "$T/$d/." "$T/usr/$d/"; rm -rf "${T:?}/$d"; fi
  [ -e "$T/$d" ] || ln -s "usr/$d" "$T/$d"
done
[ -e "$T/usr/lib64/ld-linux-x86-64.so.2" ] || ln -s ../lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 "$T/usr/lib64/ld-linux-x86-64.so.2"

# python3.13: Debian's executable is not position-independent; CareOS runs the
# same interpreter from Debian's libpython3.13 through a PIE launcher (pylaunch.c).
if [ -f "$T/usr/lib/x86_64-linux-gnu/libpython3.13.so.1.0" ]; then
  [ -f "$T/usr/bin/python3.13" ] && rm -f "$T/usr/bin/python3.13"
  gcc -O2 -fPIE -pie -s -o "$T/usr/bin/python3.13" "$HERE/pylaunch.c"
fi

# Read-only from here on: Python's own modules are compiled now, or every start would do it again.
chroot "$T" /usr/bin/python3 -m compileall -q -j 0 /usr/lib/python3.13 /usr/lib/python3 || true

# The CareOS overlay, mount points, and test fixtures.
cp -a --no-preserve=ownership "$HERE/overlay/." "$T/"
chmod -R u=rwX,go=rX "$T/usr/lib/careos" "$T/usr/local"; chmod 755 "$T/usr/lib/careos/care-apps" "$T/usr/local/bin/"*
[ -e "$T/usr/bin/sh" ] || ln -s bash "$T/usr/bin/sh"
mkdir -p "$T/proc" "$T/dev" "$T/sys" "$T/tmp" "$T/run" "$T/home" "$T/root" "$T/apps"
chmod 1777 "$T/tmp"; chmod 700 "$T/root"
F=$T/opt/careos-test
mkdir -p "$F/many"
printf 'hello from the linux disk\n' > "$F/hello.txt"
ln -s chain2 "$F/chain1"; ln -s hello.txt "$F/chain2"
ln -s /opt/careos-test/hello.txt "$F/abs"
ln -s loop2 "$F/loop1"; ln -s loop1 "$F/loop2"
ln -s ../careos-test/./../careos-test/hello.txt.but-this-target-is-longer-than-sixty-bytes "$F/longlink"
ln -s /usr/share "$F/dirlink"
truncate -s 5G "$F/big"
printf FAR | dd of="$F/big" bs=1 seek=$((4 * 1024 * 1024 * 1024 + 4096)) conv=notrunc status=none
for t in "${tests[@]}"; do                       # single programs for the tests
  read -r deb only <<< "$t"
  for f in ${only//,/ }; do dpkg-deb --fsys-tarfile "$deb" | tar -xO "./$f" > "$F/$(basename "$f")"; chmod 755 "$F/$(basename "$f")"; done
done
(cd "$F/many" && for i in $(seq -f %04g 0 2999); do : > "f$i"; done)

# The certificates programs trust: what ca-certificates' postinst makes.
(cd "$T/usr/share/ca-certificates" && find . -name '*.crt' | sed 's|^\./||' | LC_ALL=C sort) > "$T/etc/ca-certificates.conf"
mkdir -p "$T/etc/ssl/certs"
while read -r c; do
  p=$(basename "$c" .crt | tr ' ()' '_==').pem
  ln -sf "/usr/share/ca-certificates/$c" "$T/etc/ssl/certs/$p"
  h=$(openssl x509 -noout -subject_hash -in "$T/usr/share/ca-certificates/$c")
  n=0; while [ -L "$T/etc/ssl/certs/$h.$n" ]; do n=$((n + 1)); done
  ln -s "$p" "$T/etc/ssl/certs/$h.$n"
  sed -e '$a\' "$T/usr/share/ca-certificates/$c"
done < "$T/etc/ca-certificates.conf" > "$T/etc/ssl/certs/ca-certificates.crt"
[ "$(grep -c BEGIN "$T/etc/ssl/certs/ca-certificates.crt")" -gt 100 ] || { echo "linux-root: the CA bundle is too small" >&2; exit 1; }

ldconfig -r "$T"

# What the packages' own scripts would generate: font links and cache,
# settings schemas, picture loaders, file types, icon cache.
L=/usr/lib/x86_64-linux-gnu
mkdir -p "$T/etc/fonts/conf.d"
[ -n "$(ls -A "$T/etc/fonts/conf.d")" ] || for c in 10-hinting-slight 10-yes-antialias 11-lcdfilter-default 20-unhint-small-dejavu-sans 30-metric-aliases 40-nonlatin 45-generic 45-latin 49-sansserif 50-user 51-local 57-dejavu-sans 57-dejavu-sans-mono 57-dejavu-serif 58-dejavu-lgc-sans 60-generic 60-latin 65-fonts-persian 65-nonlatin 69-unifont 80-delicious 90-synthetic; do
  [ -f "$T/usr/share/fontconfig/conf.avail/$c.conf" ] && ln -s "/usr/share/fontconfig/conf.avail/$c.conf" "$T/etc/fonts/conf.d/$c.conf"
done
chroot "$T" /usr/bin/fc-cache -s
chroot "$T" $L/glib-2.0/glib-compile-schemas /usr/share/glib-2.0/schemas
chroot "$T" $L/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders --update-cache
chroot "$T" $L/libgtk-3-0t64/gtk-query-immodules-3.0 --update-cache
chroot "$T" /usr/bin/update-mime-database /usr/share/mime >/dev/null
for i in Adwaita hicolor; do chroot "$T" /usr/bin/gtk-update-icon-cache -q -f /usr/share/icons/$i; done
# Documentation goes, except what the licences ask to be kept.
find "$T/usr/share/doc" -mindepth 1 \( -type f -o -type l \) ! -name copyright -delete
find "$T/usr/share/doc" -mindepth 1 -type d -empty -delete
rm -rf "$T/usr/share/man"

echo "  LXROOT image $IMG_SIZE"
# Where the kernel writes down a change before making it (kernel/fs/ext2w.c);
# not zeroes, or mke2fs would give it no blocks.
head -c 8M /dev/zero | tr '\0' '\377' > "$T/.careos-journal"; chmod 600 "$T/.careos-journal"
rm -f "$WORK/careos-linux.img"
mke2fs -q -t ext2 -b 4096 -i 8192 -L CareOS-Linux -d "$T" -E root_owner=0:0 "$WORK/careos-linux.img" "$IMG_SIZE"
# mke2fs -d writes linear directories; -D indexes the big ones (htree), as a
# long-lived ext2 would have them. Exit 1 = "changed something", expected.
e2fsck -fyD "$WORK/careos-linux.img" >/dev/null || [ $? -eq 1 ]
cp --sparse=always "$WORK/careos-linux.img" "$CACHE/careos-linux.img.part"
mv "$CACHE/careos-linux.img.part" "$CACHE/careos-linux.img"
echo "  LXROOT $CACHE/careos-linux.img ($(du -h --apparent-size "$WORK/careos-linux.img" | cut -f1), $(du -sh "$T" | cut -f1) used)"
