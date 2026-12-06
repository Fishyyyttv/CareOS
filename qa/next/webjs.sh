#!/bin/bash
# Script side of the web engine on the host: the fixture that exercises
# modules, scripts added by scripts, custom elements and MutationObserver, then
# any URLs given, with their script errors.
#   bash qa/next/webjs.sh [<url> ...]        (inside WSL; PNGs in $OUT/shots)
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
OUT=${OUT:-/mnt/d/careos_work/webhost}
mkdir -p "$OUT/shots"
OUT=$OUT bash web/host/build.sh 2>&1 | grep -E " error|built" || true
fix="$ROOT/web/host/fixtures/dyn/index.html"
res=$(WEB_ACTIONS=wait:1500 WEB_FONT_DIR="$ROOT/fonts" "$OUT/webrender" "$fix" "$OUT/shots/dyn.png" 900 700 1600 2>&1)
pass=$(echo "$res" | grep -c "js: PASS")
echo "fixture: $pass passed"
echo "$res" | grep -E "js: FAIL|js error" && fail=1
[ "$pass" -ge 31 ] || { echo "fixture: expected 31 passes"; fail=1; }
for u in "$@"; do
  name=$(echo "$u" | sed 's|https\?://||; s|[^a-zA-Z0-9]|_|g' | cut -c1-40)
  echo "== $u -> $name.png"
  WEB_FONT_DIR="$ROOT/fonts" timeout 240 "$OUT/webrender" "$u" "$OUT/shots/$name.png" ${W:-1280} 800 ${H:-2400} 2>&1 |
    grep -v "^  fetch" | grep -E "js error|js: |doc |budget" | cut -c1-${COLS:-300} | head -${LINES_MAX:-12}
done
exit ${fail:-0}
