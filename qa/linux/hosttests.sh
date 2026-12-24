#!/bin/bash
# Run every built host test in parallel (make -k host-test stops before running
# anything when one test fails to build, e.g. the pre-existing careui failure).
cd "$(dirname "$0")/../.."
make -k -j12 $(sed -n 's/^HOST_TESTS *[+:]= *//p' Makefile | tr ' ' '\n' | sed '/^$/d; s|^|build/host/test_|') >/tmp/ht-build.log 2>&1
ls build/host/test_* | xargs -P 8 -I{} sh -c 'timeout 180 ./{} >/dev/null 2>&1; r=$?; [ $r = 0 ] || { [ $r = 124 ] && echo "FAIL {} (took more than 180 s)" || echo "FAIL {}"; }' > /tmp/ht-fail.log
echo "ran $(ls build/host/test_* | wc -l) failed $(wc -l < /tmp/ht-fail.log)"
cat /tmp/ht-fail.log
grep -E "error:" /tmp/ht-build.log | head -5
