#!/bin/bash
# Turns the user's system sounds (AUDIOS/*.mp3, copied into assets/sounds) into
# raw PCM the kernel links in: 48 kHz, stereo, signed 16-bit little-endian, the
# mixer's native format, so nothing is resampled at play time.
#
# Each sound gets one fixed gain so they sit at a similar loudness (EBU R128)
# without any peak going above -6 dBFS, then a gentle limiter as a safety net
# and 4 ms / 12 ms edge fades so nothing clicks. Very short sounds (the tick)
# are matched by peak, since a loudness meter cannot judge a 30 ms click.
# The .pcm files are committed, so a normal build does not need ffmpeg; rerun
# this after replacing an .mp3.
#   usage (WSL): tools/gen-sounds.sh            convert
#                tools/gen-sounds.sh --measure  print loudness of each output
set -e
cd "$(dirname "$0")/../assets/sounds"
SOUNDS="startup:careos_startup notify:new_noti error:error_noti screenshot:careos_screenshot_sfx tick:tick battery:low_battery"
TARGET_I=-21     # LUFS: a comfortable system-cue level
PEAK_MAX=-6      # dBFS: headroom so two cues together never clip
TICK_PEAK=-11    # dBFS: the volume tick is a quiet click

measure() {      # $1 file, $2 filter -> "I PEAK DUR"
    ffmpeg -hide_banner -nostats -i "$1" -af "$2,ebur128=peak=sample" -f null - 2>&1 | awk '
        /^ +I:/    { i = $2 }
        /^ +Peak:/ { p = $2 }
        /time=/    { n = split($0, a, "time="); split(a[n], b, " "); t = b[1] }
        END { split(t, h, ":"); printf "%s %s %.3f\n", i, p, h[1]*3600 + h[2]*60 + h[3] }'
}

for f in $SOUNDS; do
    out=${f%%:*}; src=${f#*:}.mp3
    if [ "$1" = --measure ]; then
        printf '%-12s %s\n' "$out.pcm" "$(ffmpeg -hide_banner -nostats -f s16le -ar 48000 -ac 2 -i "$out.pcm" -af ebur128=peak=sample -f null - 2>&1 |
            grep -E '^ +(I|Peak):' | tr -s ' ' | tr '\n' ' ')"
        continue
    fi
    pre=anull
    # the volume tick must answer the slider at once: drop its leading silence
    [ "$out" = tick ] && pre="silenceremove=start_periods=1:start_threshold=-50dB"
    # the shutter must sound with the capture: drop its ~0.15 s near-silent lead-in
    [ "$out" = screenshot ] && pre="silenceremove=start_periods=1:start_threshold=-50dB"
    read -r I P D <<<"$(measure "$src" "$pre")"
    if [ "$out" = tick ]; then
        g=$(awk -v p="$P" -v t="$TICK_PEAK" 'BEGIN{printf "%.2f", t - p}')
    else
        g=$(awk -v i="$I" -v p="$P" -v ti="$TARGET_I" -v pm="$PEAK_MAX" 'BEGIN{a=ti-i; b=pm-p; printf "%.2f", (a<b?a:b)}')
    fi
    fo=$(awk -v d="$D" 'BEGIN{s=d-0.012; if (s<0) s=0; printf "%.3f", s}')
    ffmpeg -hide_banner -loglevel error -y -i "$src" \
        -af "$pre,aresample=48000,volume=${g}dB,alimiter=limit=0.5:attack=1:release=50:level=false,afade=t=in:d=0.004,afade=t=out:st=$fo:d=0.012" \
        -ar 48000 -ac 2 -f s16le -acodec pcm_s16le "$out.pcm"
    echo "  $src -> $out.pcm  gain ${g} dB (source I=$I LUFS, peak $P dBFS, ${D}s)"
done
