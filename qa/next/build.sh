#!/bin/bash
# Build the CareOS ISO inside WSL and print only what matters.
#   bash qa/next/build.sh [extra make args]
cd "$(dirname "$0")/../.."
log=/tmp/careos-next-build.log
make -j6 careos.iso "$@" > "$log" 2>&1
rc=$?
grep -E ": error|*** .*Error [0-9]|undefined reference|multiple definition" "$log" | head -60
grep -E "warning" "$log" | grep -E "gui/(taskbar|launcher|wm|ui|theme|notify|gui|flows|care_wallpaper|motion)\.c|apps/app_settings.c" | head -40
echo "make exit=$rc"
ls -la careos.iso 2>/dev/null
exit $rc
