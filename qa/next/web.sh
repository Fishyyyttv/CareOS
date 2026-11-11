#!/bin/bash
# Build the host web renderer from this tree and render pages to PNG.
#   bash qa/next/web.sh <url> [<url> ...]      (W=1280 width, H=2400 max height)
cd "$(dirname "$0")/../.."
OUT=/mnt/d/careos_work/webhost
mkdir -p "$OUT/shots"
OUT=$OUT bash web/host/build.sh 2>&1 | grep -E " error|built" || true
for s in "$@"; do
  name=$(echo "$s" | sed 's|https\?://||; s|[^a-zA-Z0-9]|_|g' | cut -c1-40)
  echo "== $s -> $name.png"
  WEB_FONT_DIR=fonts timeout 120 "$OUT/webrender" "$s" "$OUT/shots/$name.png" ${W:-1280} 800 ${H:-2400} 2>&1 | grep -v "^  fetch" | tail -4
done
