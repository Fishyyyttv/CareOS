#!/bin/bash
# Check a built Linux guest disk (careos-linux.img). Usage: check-root.sh [image]
# Exit 0 = every check passed; prints one FAIL line per failed check.
IMG=${1:-/mnt/d/careos_work/linux-root/careos-linux.img}
fails=0
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
[ -f "$IMG" ] || { echo "FAIL: no image at $IMG"; exit 1; }

hdr=$(dumpe2fs -h "$IMG" 2>/dev/null)
grep -q "^Filesystem volume name:   CareOS-Linux$" <<<"$hdr" || fail "label is not CareOS-Linux"
grep -q "^Block size:               4096$" <<<"$hdr" || fail "block size is not 4096"
feat=$(sed -n 's/^Filesystem features:\s*//p' <<<"$hdr")
for f in $feat; do
  case $f in ext_attr|resize_inode|dir_index|filetype|sparse_super|large_file) ;;
    *) fail "unexpected feature $f" ;;
  esac
done

dfs() { debugfs -R "$1" "$IMG" 2>/dev/null; }
exists() { dfs "stat $1" | grep -q "^Inode:" || fail "missing $1"; }
# follow a path through symlinks the way the kernel will (debugfs does not)
resolve() {
  local p=$1 n=0 t
  while [ $n -lt 20 ]; do
    t=$(dfs "stat $p" | sed -n 's/^Fast link dest: "\(.*\)"$/\1/p')
    [ -z "$t" ] && t=$(dfs "stat $p" | grep -q "Type: symlink" && dfs "cat $p")
    [ -z "$t" ] && { echo "$p"; return; }
    case $t in /*) p=$t ;; *) p=$(dirname "$p")/$t ;; esac
    n=$((n + 1))
  done
  echo "$p"
}
for p in /usr/bin/python3 /usr/bin/ls /usr/bin/bash /etc/ld.so.cache \
         /opt/careos-test/big /opt/careos-test/hello.txt /opt/careos-test/chain1 /opt/careos-test/chain2 \
         /opt/careos-test/abs /opt/careos-test/loop1 /opt/careos-test/loop2 /opt/careos-test/longlink \
         /opt/careos-test/dirlink /opt/careos-test/many/f2999 /proc /dev /sys /tmp /run /home; do
  exists "$p"
done
# /lib64/ld-linux-x86-64.so.2 must end at a regular file (usr-merge + Debian's symlink)
ld=$(dfs "stat /usr/lib64/ld-linux-x86-64.so.2" | grep -q "^Inode:" && resolve /usr/lib64/ld-linux-x86-64.so.2)
[ -n "$ld" ] && dfs "stat $ld" | grep -q "Type: regular" || fail "ld-linux does not resolve to a file"
dfs "stat /lib64" | grep -q "Type: symlink" || fail "/lib64 is not the usr-merge link"
dfs "stat /opt/careos-test/many" | grep -q "Flags: 0x1000" || fail "many/ is not htree-indexed"
dfs "stat /opt/careos-test/big" | grep -q "Size: 5368709120" || fail "big is not 5 GiB"
[ "$(dfs "cat /opt/careos-test/hello.txt")" = "hello from the linux disk" ] || fail "hello.txt content"
# every package keeps its copyright file
LOCK=$(dirname "$0")/../../tools/linux-root/packages.lock
if [ -f "$LOCK" ]; then
  while read -r name ver sha; do
    case $name in ''|\#*) continue ;; esac
    dfs "stat /usr/share/doc/$name/copyright" | grep -q "^Inode:" || \
      dfs "stat /usr/share/doc/$name" | grep -q "Type: symlink" || fail "no copyright for $name"
  done < "$LOCK"
else fail "no packages.lock"; fi
[ $fails -eq 0 ] && echo "check-root: ok" || { echo "check-root: $fails failed"; exit 1; }
