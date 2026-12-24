#!/bin/bash
# Build every tests/linux/<name>.c into tests/linux/bin/<name> (static-pie).
# Files whose first line is "// nostdlib" use raw syscalls, no libc; files whose
# first line is "// dynamic" link against glibc's shared libraries, which come
# from the CareOS-Linux disk (Debian's glibc, newer than the one built against).
set -e
cd "$(dirname "$0")"
mkdir -p bin
for src in *.c; do
  libs=""
  name="${src%.c}"
  if head -1 "$src" | grep -q '^// nostdlib'; then
    flags="-nostdlib -static-pie -fno-stack-protector -fno-builtin -O2"
  elif head -1 "$src" | grep -q '^// dynamic'; then
    flags="-O2 -pthread"; libs="-lm"
  elif head -1 "$src" | grep -q '^// fixed'; then
    flags="-static -no-pie -fno-pie -O2 -pthread"          # for one address, 0x400000
  else
    flags="-static-pie -O2"
  fi
  if [ ! -e "bin/$name" ] || [ "$src" -nt "bin/$name" ] || [ lxt.h -nt "bin/$name" ]; then
    gcc $flags -o "bin/$name" "$src" ${libs:-}
    echo "  LXT   $name"
  fi
done
rm -rf bin/lib     # dynamic tests use the Linux disk's own ld-linux and libc (phase 3)
# busybox (Task 7): built once by get_busybox.sh, then copied from its cache.
if [ ! -e bin/busybox ]; then
  bash ./get_busybox.sh >/dev/null 2>&1 && echo "  LXT   busybox" || echo "  LXT   busybox unavailable (run tests/linux/get_busybox.sh)"
fi
