#!/bin/bash
# Fetch Onest (SIL OFL 1.1) and generate the UI font tables. Run inside WSL.
set -e
cd "$(dirname "$0")/../.."
if [ ! -s fonts/Onest-VF.ttf ]; then
  curl -fsSL -o fonts/Onest-VF.ttf 'https://github.com/google/fonts/raw/main/ofl/onest/Onest%5Bwght%5D.ttf'
  curl -fsSL -o fonts/OFL-Onest.txt 'https://github.com/google/fonts/raw/main/ofl/onest/OFL.txt'
fi
ls -la fonts/Onest-VF.ttf fonts/OFL-Onest.txt
head -2 gui/fonts/font_figtree_bold.c | tail -1
grep -n "Source:" gui/fonts/font_figtree.c gui/fonts/font_figtree_bold.c
# Body text is Onest 500, strong text 600/700 (design language: Body 13.5 / 500, Strong / 600).
python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest_semibold --sizes 11,13,15,17,20 --axes wght=600 --license "Onest is licensed under the SIL Open Font License 1.1.|See fonts/OFL-Onest.txt." --out gui/fonts/font_onest_semibold.c
python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest --sizes 11,13,15,17,20 \
  --axes wght=500 --license "Onest is licensed under the SIL Open Font License 1.1.|See fonts/OFL-Onest.txt." \
  --out gui/fonts/font_onest.c
python3 tools/gen-font.py fonts/Onest-VF.ttf --name "Onest" --symbol onest_bold --sizes 11,13,15,17,20 \
  --axes wght=700 --license "Onest is licensed under the SIL Open Font License 1.1.|See fonts/OFL-Onest.txt." \
  --out gui/fonts/font_onest_bold.c
ls -la gui/fonts/font_onest*.c
head -6 gui/fonts/font_onest.c
