#!/bin/bash
# Boot the Linux selftest and judge it: every test in expect.txt exits as
# listed, no FAIL / unimplemented lines, frames return within 16, "done" seen.
# Host unit tests for the layer run at the same time.
set -u
D=$(cd "$(dirname "$0")" && pwd); R=$(cd "$D/../.." && pwd)
# An earlier run's logs are never judged.
rm -f "$D/last-serial.log"
: > /tmp/lxcheck-host.log && : > /tmp/lxcheck-run.log || { echo "check: cannot write its logs (they belong to another user), NOT RUN"; exit 2; }
( cd "$R" && for t in lx_elf lx_stack lx_mm pageref ext2v; do make -s build/host/test_$t >/dev/null 2>&1 && ./build/host/test_$t || echo "HOSTFAIL $t"; done ) > /tmp/lxcheck-host.log 2>&1 &
HP=$!
bash "$D/run.sh" "${1:-180}" "${@:2}" > /tmp/lxcheck-run.log 2>&1
wait $HP
L="$D/last-serial.log"; bad=0
if grep -a "error:\|Error [0-9]" /tmp/lxcheck-run.log; then echo "check: BUILD FAILED"; exit 2; fi
while read -r name want; do
  [ -z "$name" ] || [ "${name#\#}" != "$name" ] && continue
  [ "$name" = fixed_test ] && [ "${CPUS:-6}" = 1 ] && want=-1004          # needs a second processor (include/lowmap.h)
  got=$(grep -a "^\[linux-test\] $name: exit " "$L" | tail -1 | sed 's/.*: exit //' | tr -d '\r')
  [ "$got" = "$want" ] || { echo "MISMATCH $name: got '${got:-none}' want $want"; bad=1; }
done < "$D/expect.txt"
# A real site by name, judged only when this machine can reach it itself.
if curl -sS -m 10 -o /dev/null https://example.com 2>/dev/null; then
  grep -aA1 "^\[linux-test\] curl-dns: exit 0" "$L" | grep -q "  200" || { echo "MISMATCH curl-dns"; grep -aA2 "^\[linux-test\] curl-dns" "$L"; bad=1; }
else echo "check: this machine is offline, curl-dns not judged"; fi
# Programs get every processor but the first, which is the kernel's, and the last (kernel/smp.c).
n=${CPUS:-6}; [ $n -gt 2 ] && n=$((n - 2)) || n=1
grep -aq "^\[linux-test\]   $n processors" "$L" || { echo "MISMATCH processors: want $n"; grep -a " processors; the work" "$L"; bad=1; }
grep -a "^\[linux-test\]   FAIL\|unimplemented syscall" "$L" && bad=1
lk=$(grep -a "^\[linux-test\] leak: " "$L" | tail -1 | tr -d '\r')
set -- $lk; if [ -z "${3:-}" ] || [ $(( $3 > $4 ? $3 - $4 : $4 - $3 )) -gt 16 ]; then echo "LEAK? '$lk'"; bad=1; fi
grep -aq "^\[linux-test\] LEAK" "$L" && { echo "LEAK (frames or kernel heap)"; bad=1; }
grep -aq "^\[linux-test\] done" "$L" || { echo "no done line"; bad=1; }
grep "HOSTFAIL\|FAIL" /tmp/lxcheck-host.log && bad=1
grep -a "^\[qa\]" /tmp/lxcheck-run.log
[ $bad = 0 ] && echo "check: all expected results" || echo "check: FAILED"
exit $bad
