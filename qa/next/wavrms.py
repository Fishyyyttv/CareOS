import sys, struct, math
d = open(sys.argv[1], "rb").read()
print("head", d[:12])
off = d.find(b"data")
off = off + 8 if 0 <= off < 200 else 44
r, ch = 44100, 2
s = struct.unpack("<%dh" % ((len(d)-off)//2), d[off:off + (len(d)-off)//2*2])
n = len(s)//ch
print("seconds", round(n/r, 1))
out = []
for sec in range(n//r):
    seg = s[sec*r*ch:(sec+1)*r*ch:9]
    out.append(str(int(math.sqrt(sum(x*x for x in seg)/len(seg)))))
print(" ".join(out))
