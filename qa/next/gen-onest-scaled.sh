#!/bin/bash
# Onest UI faces for Settings > Accessibility > Text size (115 % and 130 %).
# The five UI slots are 11 13 15 17 20 px at 100 %. Run inside WSL.
set -e
cd "$(dirname "$0")/../.."
LIC="Onest is licensed under the SIL Open Font License 1.1.|See fonts/OFL-Onest.txt."
gen() {   # scale sizes
  python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest_s$1 --sizes $2 --axes wght=500 --license "$LIC" --out gui/fonts/font_onest_s$1.c
  python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest_semibold_s$1 --sizes $2 --axes wght=600 --license "$LIC" --out gui/fonts/font_onest_semibold_s$1.c
  python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest_bold_s$1 --sizes $2 --axes wght=700 --license "$LIC" --out gui/fonts/font_onest_bold_s$1.c
}
gen 115 13,15,17,20,23
gen 130 14,17,20,22,26
ls -la gui/fonts/font_onest*_s1*.c
