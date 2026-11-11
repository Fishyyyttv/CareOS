#!/bin/bash
# Build and run the CareUI / manifest / lifecycle host tests (host gcc).
set -e
cd "$(dirname "$0")"
mkdir -p build/host
F="-O1 -g -Wall -Wextra -Iinclude -Igui -Iapps -Icareui -Ikernel -DHOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
for t in "$@"; do
  case $t in
    careui) src=careui/careui.c;;
    *) src=apps/$t.c;;
  esac
  gcc $F -o build/host/test_$t tests/host/test_$t.c $src
  ./build/host/test_$t
done
