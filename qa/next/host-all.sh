#!/bin/bash
# Build every host test that builds (make -k), then run each binary and report.
#   bash qa/next/host-all.sh
cd "$(dirname "$0")/../.."
make -k -s host-test >/tmp/careos-host-all.log 2>&1
pass=0; fail=0
for t in build/host/test_*; do
    [ -x "$t" ] || continue
    if out=$(timeout 60 "$t" /tmp 2>&1); then pass=$((pass + 1))
    else fail=$((fail + 1)); echo "FAIL $t: $(echo "$out" | tail -2)"; fi
done
grep -E "Error [0-9]" /tmp/careos-host-all.log | sed 's/^/BUILD /'
echo "host tests: passed=$pass failed=$fail"
