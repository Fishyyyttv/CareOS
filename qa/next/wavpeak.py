import sys, struct
def peak(raw): s = struct.unpack("<%dh" % (len(raw)//2), raw[:len(raw)//2*2]); return max(abs(x) for x in s), len(s)
d = open(sys.argv[1],"rb").read(); off = d.find(b"data")+8; r=44100*2*2
rec = d[off+int(50*r):off+int(66*r)]
print("recorded peak %d" % peak(rec)[0])
print("chime peak %d" % peak(d[off+1*r:off+4*r])[0])
print("reference peak %d" % peak(open("/tmp/ref.raw","rb").read())[0])
