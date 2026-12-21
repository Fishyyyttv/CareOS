#!/bin/bash
# Build every tests/linux/<name>.c into tests/linux/bin/<name> (static-pie).
# Files whose first line is "// nostdlib" use raw syscalls, no libc; files whose
# first line is "// dynamic" link against glibc's shared libraries, which are
# copied from this system into bin/lib/ (loaded from /System/linux/lib).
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
  else
    flags="-static-pie -O2"
  fi
  if [ ! -e "bin/$name" ] || [ "$src" -nt "bin/$name" ] || [ lxt.h -nt "bin/$name" ]; then
    gcc $flags -o "bin/$name" "$src" ${libs:-}
    echo "  LXT   $name"
  fi
done
mkdir -p bin/lib
for lib in /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/libc.so.6 /lib/x86_64-linux-gnu/libm.so.6; do
  dst="bin/lib/$(basename "$lib")"
  if [ ! -e "$dst" ] || [ "$(readlink -f "$lib")" -nt "$dst" ]; then cp -L "$lib" "$dst"; echo "  LXT   lib/$(basename "$lib")"; fi
done
# busybox (Task 7): built once by get_busybox.sh, then copied from its cache.
if [ ! -e bin/busybox ]; then
  bash ./get_busybox.sh >/dev/null 2>&1 && echo "  LXT   busybox" || echo "  LXT   busybox unavailable (run tests/linux/get_busybox.sh)"
fi
