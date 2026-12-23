#!/bin/bash
# How long Firefox takes from its start to a drawn page: ISO... are builds, compared in turns.
#   wsl -d Ubuntu -u root -- bash qa/linux/ffready.sh old.iso new.iso
cd "$(dirname "$0")/../.."; B=/root/cs/$(basename "$PWD"); Q=/tmp/wlq; export NO_BUILD=1 CPUS=4
cat $B/careos-linux.img > /dev/null; cp $B/careos.iso $B/careos.iso.was
for r in 1 2 3 4 5; do for k in "$@"; do cp "$k" $B/careos.iso; rm -f $Q/drawn $Q/ffready@*.log
  T=70 bash qa/linux/wl.sh ffready@1 ffready@2 ffready@3 > /dev/null 2>&1 & p=$!
  s=; while kill -0 $p 2>/dev/null; do grep -aqs 'wl-qa\] start' $Q/ffready@1.log && { s=$(date +%s%3N); break; }; sleep 0.05; done; wait $p
  echo "$k: page drawn after $(sort -n $Q/drawn 2>/dev/null | awk -v s=$s '{printf "%d ", $1-s}') ms"; done; done
mv $B/careos.iso.was $B/careos.iso
