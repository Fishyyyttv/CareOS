#!/bin/bash
# compare the loudness envelope of a recording segment with a reference decode
cd /tmp && curl -s -A "CareOS-test/1.0" -o ref.flac "$1" && ffmpeg -hide_banner -loglevel error -y -i ref.flac -ar 44100 -ac 2 -f s16le ref.raw
python3 - "$2" <<'PY'
import sys, struct, math
def env(raw, r=44100, ch=2, step=0.25):
    s = struct.unpack("<%dh" % (len(raw)//2), raw[:len(raw)//2*2]); w = int(r*step)*ch
    return [math.sqrt(sum(x*x for x in s[i:i+w:5])/max(1,len(s[i:i+w:5]))) for i in range(0, len(s)-w, w)]
ref = env(open("/tmp/ref.raw","rb").read())
d = open(sys.argv[1],"rb").read(); off = d.find(b"data")+8
rec = env(d[off:])
best = (-2, 0)
for lag in range(0, len(rec)-len(ref)):
    seg = rec[lag:lag+len(ref)]
    ma, mb = sum(seg)/len(seg), sum(ref)/len(ref)
    num = sum((a-ma)*(b-mb) for a,b in zip(seg,ref)); den = math.sqrt(sum((a-ma)**2 for a in seg)*sum((b-mb)**2 for b in ref)) or 1
    if num/den > best[0]: best = (num/den, lag)
print("best envelope correlation %.3f at %.1f s" % (best[0], best[1]*0.25))
seg = rec[best[1]:best[1]+len(ref)]
print("level ratio (recorded/reference): %.2f" % (sum(seg)/max(1,sum(ref))))
PY
python3 /mnt/d/careos_work/merged/qa/next/wavpeak.py "$2"
