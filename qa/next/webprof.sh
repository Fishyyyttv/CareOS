#!/bin/bash
# Timing lines for one page from the host renderer.
cd "$(dirname "$0")/../.."
OUT=/mnt/d/careos_work/webhost
OUT=$OUT bash web/host/build.sh 2>&1 | grep -E " error" || true
for s in "$@"; do
  echo "== $s"
  WEB_FONT_DIR=fonts timeout 120 "$OUT/webrender" "$s" "$OUT/shots/prof.png" 1280 800 2400 2>&1 | grep -E "css:|\[web\] load|^doc|js:|script" | cut -c1-220 | tail -8
done
