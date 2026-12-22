#!/bin/bash
# Real PulseAudio programs against CareOS's sound server on this PC (nothing is
# installed: pactl and pacat are unpacked into /tmp).  bash qa/linux/pulsehost.sh
cd "$(dirname "$0")/../.."; H=$PWD; D=/tmp/ph; mkdir -p $D; cd $D
[ -x u/usr/bin/pacat ] || { apt-get download pulseaudio-utils >/dev/null 2>&1; dpkg -x pulseaudio-utils_*.deb u; }
(cd "$H" && gcc -g -O1 -fsanitize=address,undefined -DHOST_TEST -Iinclude -Wall -Wextra -o $D/host tests/host/pulse_host.c kernel/linux/pulse.c) || exit 1
r=0; ck() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; r=1; fi; }
rm -f o.*.raw; ./host $D/s o 2> host.log & P=$!; trap 'kill $P 2>/dev/null' EXIT; sleep 0.3
export PULSE_SERVER=unix:$D/s HOME=$D XDG_RUNTIME_DIR=$D PATH=$D/u/usr/bin:$PATH
pactl info > info.txt 2>&1; pactl list sinks > sinks.txt 2>&1; pactl list sources > sources.txt 2>&1; pactl set-sink-volume 0 5% > vol.txt 2>&1
ck "pactl info" 'grep -q "Default Sink: careos" info.txt'
ck "pactl list sinks" 'grep -q "Description: CareOS" sinks.txt && grep -q "s16le 2ch 48000Hz" sinks.txt && grep -q "Monitor Source: careos.monitor" sinks.txt'
ck "a default source with a name (Discord reads it without a look)" 'grep -q "Default Source: careos.monitor" info.txt && grep -q "Name: careos.monitor" sources.txt && grep -q "Monitor of Sink: careos$" sources.txt && [ "$(pactl get-source-mute careos.monitor)" = "Mute: no" ]'
ck "the main volume is CareOS's own" 'grep -qi "access denied" vol.txt'
ffmpeg -v error -y -f lavfi -i "sine=440:r=44100:d=2" -ac 2 -f f32le f.raw
a=$(date +%s%N); pacat -p --format=float32le --rate=44100 --channels=2 f.raw > pacat.txt 2>&1; ms=$(( ($(date +%s%N) - a) / 1000000 ))
ck "pacat, float: takes as long as the sound ($ms ms)" '[ $ms -gt 1950 -a $ms -lt 2600 ]'
ffmpeg -v error -y -f f32le -ar 44100 -ac 2 -i f.raw -f s16le want.raw
ck "every sample arrives" 'python3 -c "
import array
a=array.array(\"h\",open(\"o.0.raw\",\"rb\").read()); b=array.array(\"h\",open(\"want.raw\",\"rb\").read())
assert len(a)==len(b)==176400 and max(abs(x-y) for x,y in zip(a,b))<=1, (len(a),len(b))"'
pacat -p --format=s16le --rate=48000 --channels=2 --latency-msec=25 want.raw > lat.txt 2>&1
timeout -s KILL 8 ffmpeg -v error -f lavfi -i "sine=300:r=48000:d=1" -f pulse x > ff.txt 2>&1 < /dev/null; [ $? = 0 ] || echo "exit $?" >> ff.txt
ck "low latency, and ffmpeg" '[ ! -s lat.txt ] && [ ! -s ff.txt ] && [ -s o.1.raw ] && [ -s o.2.raw ]'
(pacat -p --format=s16le --rate=48000 --channels=2 want.raw & Q=$!; sleep 0.5; pactl list sink-inputs > in.txt 2>&1; kill $Q) 2>/dev/null
python3 "$H/qa/linux/pulse_client.py" > client.txt 2>&1; ck "pause, resume, flush, clock ($(tail -1 client.txt))" 'grep -q "^all good" client.txt'
ck "no gaps, nobody thrown out" '! grep -E "gap|THROWN|ERROR|runtime error" host.log'
[ $r = 0 ] || { cat host.log pacat.txt lat.txt ff.txt client.txt; }; exit $r
