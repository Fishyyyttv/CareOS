#!/bin/bash
# apps/av_play.c + the vendored FFmpeg on the host, under AddressSanitizer
# (tests/host/test_av.c), playing the given files.
#   bash qa/next/av.sh [file...]          (default: the MDN flower clips)
# FFmpeg objects are kept in /mnt/d/careos_work/ffsrc/hostobj between runs.
set -u
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
OBJ=/mnt/d/careos_work/ffsrc/hostobj
MEDIA=/mnt/d/careos_work/ffsrc/media
mkdir -p "$OBJ"
FF=web/third_party/ffmpeg
CF="-O1 -g -fsanitize=address -fno-omit-frame-pointer -w -std=gnu17 -DHAVE_AV_CONFIG_H -I$FF"
PF="-O1 -g -fsanitize=address -fno-omit-frame-pointer -Wall -Wno-unused-function -std=gnu17 -I$FF"
build_one() {
    local s=$1 o=$OBJ/$(echo "$1" | tr / _ | sed 's/\.c$/.o/')
    if [ ! -f "$o" ] || [ "$FF/$s" -nt "$o" ] || [ "$FF/config.h" -nt "$o" ]; then
        gcc $CF -I"$(dirname "$FF/$s")/.." -c "$FF/$s" -o "$o" || { echo "FAIL $s"; return 1; }
    fi
}
export -f build_one; export OBJ FF CF
xargs -P 8 -I{} bash -c 'build_one {}' < $FF/careos_srcs.txt
gcc $PF -DHOST_TEST -Iapps -o "$OBJ/test_av" tests/host/test_av.c apps/av_play.c $(ls "$OBJ"/*.o | grep -v av_play_host) -lm -lpthread || exit 1
# the same with the real Media Source store (web/engine/mse.c)
gcc $PF -DHOST_TEST -DWITH_MSE -DLEXBOR_STATIC -Iapps -Iweb/third_party -o "$OBJ/test_av_mse" tests/host/test_av.c apps/av_play.c web/engine/mse.c $(ls "$OBJ"/*.o | grep -v av_play_host) -lm -lpthread || exit 1
files=("$@")
[ ${#files[@]} -eq 0 ] && files=("$MEDIA/flower.mp4" "$MEDIA/flower.webm")
rc=0
for f in "${files[@]}"; do
    AV_DUMP="${f%.*}-frame.ppm" ASAN_OPTIONS=detect_leaks=0 "$OBJ/test_av" "$f" 4 || rc=1
    AV_DUMP="${f%.*}-big.ppm" ASAN_OPTIONS=detect_leaks=0 "$OBJ/test_av" "$f" 3 --size 1240x700 || rc=1
    ASAN_OPTIONS=detect_leaks=0 "$OBJ/test_av" "$f" 4 --range --seek 3000 || rc=1
    case "$f" in *.webm) ASAN_OPTIONS=detect_leaks=0 "$OBJ/test_av_mse" "$f" 5 --mse --seek 2500 || rc=1;; esac
done
exit $rc
