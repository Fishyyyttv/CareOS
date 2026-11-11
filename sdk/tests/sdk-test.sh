#!/bin/sh
# sdk-test: copy ONLY the sdk/ directory to a scratch dir (no kernel sources
# reachable), build every example and the project template against it, and
# verify the resulting ELF files.  Usage: sh tests/sdk-test.sh [scratch-dir]
set -eu
src=$(cd "$(dirname "$0")/.." && pwd)
work=${1:-${SDK_TEST_DIR:-$src/../build/sdk-test}}
rm -rf "$work"; mkdir -p "$work"
cp -r "$src" "$work/sdk"; rm -rf "$work/sdk/build"
SDK=$work/sdk
fail=0
check() { # elf
  f=$1
  [ "$(od -An -tx1 -j0 -N4 "$f" | tr -d ' ')" = 7f454c46 ] || { echo "FAIL $f: not ELF"; fail=1; }
  [ "$(od -An -c -j8 -N5 "$f" | tr -d ' ')" = 'CARE001' ] || [ "$(od -An -tx1 -j8 -N5 "$f" | tr -d ' ')" = 4341524501 ] || { echo "FAIL $f: ident not CARE+ABI major"; fail=1; }
  [ "$(od -An -tx1 -j16 -N2 "$f" | tr -d ' ')" = 0200 ] || { echo "FAIL $f: not ET_EXEC"; fail=1; }
  entry=$(readelf -h "$f" | sed -n 's/.*Entry point address: *//p')
  case $entry in 0x80000000*) ;; *) echo "FAIL $f: entry $entry not at 0x8000000000"; fail=1;; esac
  if readelf -l "$f" | grep -q INTERP; then echo "FAIL $f: has interpreter"; fail=1; fi
  if nm -u "$f" | grep -q .; then echo "FAIL $f: undefined symbols"; nm -u "$f"; fail=1; fi
}
for e in hello wc fileio window; do
  "$SDK/bin/care-cc" -Werror -o "$work/$e.elf" "$SDK/examples/$e.c"
  check "$work/$e.elf"; echo "ok   $e.elf ($(wc -c < "$work/$e.elf") bytes)"
done
# Template project via the Makefile template, SDK located by variable.
cp -r "$SDK/template" "$work/proj"
make -s -C "$work/proj" SDK="$SDK" >/dev/null
check "$work/proj/build/myapp.elf"; echo "ok   template project"
# In-tree Makefile interface still works.
make -s -C "$SDK" APP=hello OUT="$work/intree" >/dev/null
check "$work/intree/hello.elf"; echo "ok   make -C sdk APP=hello"
# ABI header self-check (host compile, no kernel includes).
printf '#include "careos_abi.h"\nint main(void){return (SYS_COUNT==14&&CAREOS_ABI_VERSION==0x10001)?0:1;}\n' > "$work/abi.c"
cc -I"$SDK/include" "$work/abi.c" -o "$work/abi" && "$work/abi" && echo "ok   abi header constants"
[ $fail = 0 ] && echo "sdk-test: PASS" || { echo "sdk-test: FAIL"; exit 1; }
