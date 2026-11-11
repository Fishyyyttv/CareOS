#!/bin/bash
# Host tests touched by the CareOS Next redesign. Run inside WSL:
#   bash qa/next/host.sh
cd "$(dirname "$0")/../.."
out=/tmp/careos-next-host
mkdir -p "$out"
F="-O1 -g -Wall -Wextra -Iinclude -Igui -Iapps -Ikernel -DHOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=undefined"
fail=0
run() {   # name, sources...
    local name=$1; shift
    if gcc $F -o "$out/$name" "tests/host/test_$name.c" "$@" -lm && "$out/$name" "$out"; then :; else echo "FAIL $name"; fail=1; fi
}
run window_chrome
run motion gui/motion.c gui/spring.c
run spring gui/spring.c
run care_wallpaper gui/care_wallpaper.c
run ui_glyph gui/ui_glyph_raster.c
run ui_icons gui/ui_icons.c
run desktops gui/desktops.c
run flows gui/flows.c gui/desktops.c
exit $fail
