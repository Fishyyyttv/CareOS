# sync.py FILE.wav BENCH.txt BEEP-FLASH: how much later than its picture is each beep heard? (QEMU: the recording's
# size when a picture was shown says how far the speakers were then)
import sys, struct, cmath, math
b = open(sys.argv[1], 'rb').read(); off = float(sys.argv[3]); rate = struct.unpack('<I', b[24:28])[0]; W = rate // 200
n = (len(b) - 44) // 4; x = [struct.unpack_from('<h', b, 44 + 4 * i)[0] for i in range(n)]; w = [cmath.exp(-2j * math.pi * 17000 * k / rate) for k in range(W)]
lv = [abs(sum(v * e for v, e in zip(x[i:i + W], w))) / W for i in range(0, n - W, W)]; top = max(lv); on = []
for i, v in enumerate(lv):
    if v > top / 4 and (not on or i - last > 100): on.append(i * W / rate)
    if v > top / 4: last = i
late = []
for l in open(sys.argv[2], errors='replace'):
    if '[bench] sync' in l:
        p = l.split('sync', 1)[1].split(); at = (int(p[1]) - 44) / 4 / rate - float(p[3]); c = [o - at for o in on if -0.4 < o - at < 1.6]
        if c and int(p[2]) > 2: late.append(min(c, key=abs) - off); print(f'picture {p[2]} at {at:.2f} s, beeps {" ".join(f"{q - off:+.3f}" for q in c)}')
print(f'{len(on)} beeps; the sound is {sorted(late)[len(late) // 2]:+.3f} s late' if late else f'{len(on)} beeps, nothing to compare')
