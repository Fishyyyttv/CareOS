# tone.py FILE.wav HZ SECONDS: did the machine's speakers play that tone for so long, in one piece?
import sys, struct, cmath, math
b = open(sys.argv[1], 'rb').read(); hz, sec = float(sys.argv[2]), float(sys.argv[3])
rate = struct.unpack('<I', b[24:28])[0]; n = (len(b) - 44) // 4
x = [struct.unpack_from('<h', b, 44 + 4 * i)[0] for i in range(0, n)]
W = rate // 50; on = []                                   # 20 ms pieces
for i in range(0, n - W, W):
    p = x[i:i + W]; e = sum(v * v for v in p) / W
    s = abs(sum(v * cmath.exp(-2j * math.pi * hz * k / rate) for k, v in enumerate(p))) / W * 2 ** 0.5 if e > 100 else 0
    on.append(s > 0.9 * e ** 0.5 and e > 1000)
runs = []; 
for i, v in enumerate(on):
    if v: runs[-1:] = [[runs[-1][0], i]] if runs and i - runs[-1][1] == 1 else runs[-1:] + [[i, i]]
total = sum(on) / 50; best = max((r[1] - r[0] + 1 for r in runs), default=0) / 50
print(f'{hz:.0f} Hz for {total:.2f} s in {len(runs)} pieces, the longest {best:.2f} s; wanted {sec:.2f} s')
sys.exit(not (abs(total - sec) < 0.25 and best > sec * 0.9))
