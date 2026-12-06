#!/bin/bash
# v0.10 host tests: damage collector plus the gfx-adjacent pure modules.
cd "$(dirname "$0")/../.."
make -s build/host/test_damage build/host/test_aa build/host/test_nightlight build/host/test_cal_model build/host/test_blit build/host/test_wcache build/host/test_perf_stats >/tmp/v010-host.log 2>&1 || { cat /tmp/v010-host.log | tail -20; exit 1; }
for t in damage aa nightlight cal_model blit wcache perf_stats; do ./build/host/test_$t || exit 1; done
