#!/bin/bash
# Real Wayland programs against CareOS's compositor core on this PC, inside the
# built Linux disk's tree (nothing is installed here). As root:
#   bash qa/linux/wlhost.sh SCRIPT PROGRAM [ARGS]     script: see tests/host/wl_host.c
#   bash qa/linux/wlhost.sh                           every script in qa/linux/wl/, all at once
set -u
cd "$(dirname "$0")/../.."; HERE=$PWD; T=${LXROOT_TREE:-/root/cs/linux-root/tree}; OUT=${OUT:-$HERE/shots}; mkdir -p "$OUT" /tmp/wlh
if [ -z "${WLH_BUILT:-}" ]; then
  gcc -g -O1 -fsanitize=address,undefined -DHOST_TEST -Iinclude -Igui/wl -Wall -Wextra -o /tmp/wlh/wl_host tests/host/wl_host.c gui/wl/wl_{core,surface,xdg,seat,keymap}.c || exit 1
fi
if [ $# = 0 ]; then
  export WLH_BUILT=1; pids=()
  for s in qa/linux/wl/*.txt; do n=$(basename "$s" .txt); bash "$0" "$s" $(sed -n '1s/^# run //p' "$s" | tr -d '\r') > "/tmp/wlh/$n.log" 2>&1 & pids+=("$!:$n"); done
  bad=0; for p in "${pids[@]}"; do if wait "${p%%:*}"; then echo "ok    ${p#*:}"; else echo "FAIL  ${p#*:}"; grep -vE '^(ok:|window asks)' "/tmp/wlh/${p#*:}.log" | tail -25; bad=1; fi; done
  exit $bad
fi
S=$(realpath "$1"); shift; R=$(mktemp -d /tmp/wlh/run.XXXX)
export HERE T OUT S R
unshare -m bash -c '
mount --bind "$T" "$R"; M=$R; mount -t tmpfs t $M/tmp; mount -t tmpfs t $M/run; mount --bind /dev $M/dev; mount --bind /proc $M/proc
mkdir -p $M/run/wl $M/tmp/h; chmod 700 $M/run/wl
cd "$OUT"; /tmp/wlh/wl_host $M/run/wl/wayland-0 < "$S" & H=$!
for i in $(seq 100); do [ -S $M/run/wl/wayland-0 ] && break; sleep 0.02; done
env -i PATH=/usr/bin:/opt/careos-test HOME=/tmp/h XDG_RUNTIME_DIR=/run/wl WAYLAND_DISPLAY=wayland-0 GDK_BACKEND=wayland NO_AT_BRIDGE=1 LC_ALL=C.UTF-8 ${WLDEBUG:+WAYLAND_DEBUG=1} /usr/bin/timeout 100 /usr/sbin/chroot $M "$@" & P=$!
wait $H; r=$?; kill $P 2>/dev/null; wait $P 2>/dev/null; exit $r' wlhost "$@"
r=$?; rmdir "$R"; exit $r
