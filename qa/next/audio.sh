#!/bin/bash
# Host test of the audio decoders (apps/audio_dec.c). ffmpeg makes the test
# files and the reference decodes; ours has to match them.
#   bash qa/next/audio.sh        (inside WSL; needs ffmpeg)
cd "$(dirname "$0")/../.."
export ASAN_OPTIONS=detect_leaks=0
T=/tmp/careos-audio-test
rm -rf "$T"; mkdir -p "$T"
gcc -O1 -g -DADEC_HOST -fsanitize=address,undefined -Wall -Wextra -o "$T/dec" tests/host/test_audio_dec.c apps/audio_dec.c || exit 1
FF="ffmpeg -hide_banner -loglevel error -y"
# a signal with tone, noise and silence, so every kind of FLAC subframe turns up
SRC="-f lavfi -i sine=frequency=440:sample_rate=44100:duration=3 -f lavfi -i anoisesrc=color=pink:sample_rate=44100:duration=3:amplitude=0.4"
$FF $SRC -filter_complex "[0:a][1:a]amerge=inputs=2,volume=0.8[a]" -map "[a]" -ac 2 -c:a pcm_s24le "$T/src24.wav"
$FF -i "$T/src24.wav" -c:a pcm_s16le "$T/src16.wav"
$FF -f lavfi -i "anullsrc=r=44100:cl=stereo:d=1" -c:a pcm_s16le "$T/silence.wav"
$FF -i "$T/src16.wav" -i "$T/silence.wav" -filter_complex "[0:a][1:a][0:a]concat=n=3:v=0:a=1[a]" -map "[a]" -c:a pcm_s16le "$T/mix16.wav"
fail=0
check() {  # file, reference source, tolerance, channels to keep
    $FF -i "$2" -ac "$4" -f s16le -c:a pcm_s16le "$T/ref.s16"
    "$T/dec" "$1" "$T/ref.s16" "$3" || fail=1
}
# WAV: 16-bit, 24-bit, 8-bit, float, mono
check "$T/mix16.wav" "$T/mix16.wav" 0 2
$FF -i "$T/mix16.wav" -c:a pcm_s24le "$T/w24.wav";  check "$T/w24.wav" "$T/mix16.wav" 0 2
$FF -i "$T/mix16.wav" -c:a pcm_u8 "$T/w8.wav";      check "$T/w8.wav" "$T/w8.wav" 0 2
$FF -i "$T/mix16.wav" -c:a pcm_f32le "$T/wf.wav";   check "$T/wf.wav" "$T/mix16.wav" 1 2
$FF -i "$T/mix16.wav" -ac 1 -c:a pcm_s16le "$T/mono.wav"; check "$T/mono.wav" "$T/mono.wav" 0 1
# FLAC: every compression level, 16 and 24 bits, mono, other rates and block sizes, six channels
for lvl in 0 3 5 8 12; do
    $FF -i "$T/mix16.wav" -c:a flac -compression_level $lvl "$T/l$lvl.flac"; check "$T/l$lvl.flac" "$T/mix16.wav" 0 2
done
$FF -i "$T/src24.wav" -c:a flac -sample_fmt s32 -bits_per_raw_sample 24 "$T/f24.flac"
$FF -i "$T/f24.flac" -c:a pcm_s24le "$T/f24.wav"; $FF -i "$T/f24.wav" -c:a pcm_s16le "$T/f24ref.wav"
check "$T/f24.flac" "$T/f24.wav" 1 2
$FF -i "$T/mono.wav" -c:a flac "$T/mono.flac"; check "$T/mono.flac" "$T/mono.wav" 0 1
$FF -i "$T/mix16.wav" -ar 48000 -c:a flac -frame_size 1024 "$T/r48.flac"; $FF -i "$T/r48.flac" -c:a pcm_s16le "$T/r48.wav"; check "$T/r48.flac" "$T/r48.wav" 0 2
$FF -i "$T/mix16.wav" -ar 22050 -c:a flac -lpc_type cholesky -frame_size 4608 "$T/r22.flac"; $FF -i "$T/r22.flac" -c:a pcm_s16le "$T/r22.wav"; check "$T/r22.flac" "$T/r22.wav" 0 2
$FF -i "$T/mix16.wav" -c:a flac -ch_mode mid_side "$T/ms.flac"; check "$T/ms.flac" "$T/mix16.wav" 0 2
$FF -i "$T/mix16.wav" -c:a flac -ch_mode left_side "$T/ls.flac"; check "$T/ls.flac" "$T/mix16.wav" 0 2
$FF -i "$T/mix16.wav" -c:a flac -ch_mode right_side "$T/rs.flac"; check "$T/rs.flac" "$T/mix16.wav" 0 2
$FF -i "$T/mix16.wav" -c:a flac -lpc_type fixed "$T/fixed.flac"; check "$T/fixed.flac" "$T/mix16.wav" 0 2
# MP3 (minimp3): CBR stereo, VBR, mono, 22 kHz, with an ID3 tag
mp3() { $FF -i "$1" -ac "$3" -f s16le -c:a pcm_s16le "$T/ref.s16"; "$T/dec" --loose "$1" "$T/ref.s16" 40 || fail=1; }
$FF -i "$T/mix16.wav" -c:a libmp3lame -b:a 192k "$T/cbr.mp3" && mp3 "$T/cbr.mp3" x 2
$FF -i "$T/mix16.wav" -c:a libmp3lame -q:a 4 "$T/vbr.mp3" && mp3 "$T/vbr.mp3" x 2
$FF -i "$T/mono.wav" -c:a libmp3lame -b:a 96k "$T/mono.mp3" && mp3 "$T/mono.mp3" x 1
$FF -i "$T/mix16.wav" -ar 22050 -c:a libmp3lame -b:a 64k "$T/r22.mp3" && mp3 "$T/r22.mp3" x 2
$FF -i "$T/mix16.wav" -c:a libmp3lame -metadata title=CareOS -id3v2_version 3 "$T/id3.mp3" && mp3 "$T/id3.mp3" x 2
# formats that are refused by name
$FF -i "$T/mix16.wav" -c:a libvorbis "$T/x.ogg" 2>/dev/null && { "$T/dec" --refuse "$T/x.ogg" || fail=1; }
$FF -i "$T/mix16.wav" -c:a aac "$T/x.m4a" 2>/dev/null && { "$T/dec" --refuse "$T/x.m4a" || fail=1; }
# damage must not crash (the sanitizers are on): cut a file short and flip bytes
head -c 60000 "$T/l5.flac" > "$T/cut.flac"; $FF -i "$T/mix16.wav" -f s16le "$T/ref.s16"; "$T/dec" "$T/cut.flac" "$T/ref.s16" 0 > /dev/null; [ $? -le 1 ] || fail=1
python3 - "$T" <<'PY'
import sys, random
t = sys.argv[1]
d = bytearray(open(t + "/l5.flac", "rb").read())
random.seed(7)
for _ in range(400): d[random.randrange(200, len(d))] = random.randrange(256)
open(t + "/noisy.flac", "wb").write(d)
PY
"$T/dec" "$T/noisy.flac" "$T/ref.s16" 0 > /dev/null; [ $? -le 1 ] || { echo "damaged FLAC crashed the decoder"; fail=1; }
[ $fail = 0 ] && echo "audio: ok"
exit $fail
