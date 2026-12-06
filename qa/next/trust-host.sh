#!/bin/bash
# Host tests for the trust work (settings files, update history, panic note,
# text size, drafts). Run inside WSL: bash qa/next/trust-host.sh
cd "$(dirname "$0")/../.."
set -e
T="prefs_codec trust_codec font_roles draft_codec motion"
for t in $T; do make -s build/host/test_$t; done
for t in $T; do ./build/host/test_$t; done
