#!/bin/bash
# Host tests for the Files / Monitor work: bash qa/next/host-files.sh
cd "$(dirname "$0")/../.."
rc=0
for t in fileops fpath monstat; do
    make -s build/host/test_$t 2>&1 | grep -E "error|warning" | head -20
    ./build/host/test_$t || rc=1
done
exit $rc
