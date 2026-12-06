#!/bin/bash
# Build and run the named host tests: bash qa/next/ht.sh prefs_codec trust_codec
cd "$(dirname "$0")/../.."
rc=0
for t in "$@"; do
  make -s build/host/test_$t || { echo "BUILD FAIL $t"; rc=1; continue; }
  ./build/host/test_$t || { echo "FAIL $t"; rc=1; }
done
exit $rc
