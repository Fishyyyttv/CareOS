#!/bin/bash
# Build every tests/linux/<name>.c into tests/linux/bin/<name> (static-pie).
# Files whose first line is "// nostdlib" use raw syscalls, no libc.
set -e
cd "$(dirname "$0")"
mkdir -p bin
for src in *.c; do
  name="${src%.c}"
  if head -1 "$src" | grep -q '^// nostdlib'; then
    flags="-nostdlib -static-pie -fno-stack-protector -fno-builtin -O2"
  else
    flags="-static-pie -O2"
  fi
  if [ ! -e "bin/$name" ] || [ "$src" -nt "bin/$name" ] || [ lxt.h -nt "bin/$name" ]; then
    gcc $flags -o "bin/$name" "$src"
    echo "  LXT   $name"
  fi
done
