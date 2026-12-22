#!/usr/bin/env python3
"""Where a stuck machine is: a few samples of each processor's RIP and the
kernel functions found on its stack. Usage: where.py <monitor socket> <kernel.elf>"""
import re, socket, subprocess, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.settimeout(1)
def ask(q):
    s.sendall((q + "\n").encode()); out = b""; end = time.time() + 0.6
    while time.time() < end:
        try: out += s.recv(65536)
        except socket.timeout: break
        if out.rstrip().endswith(b"(qemu)") and len(out) > len(q) + 20: break
    return out.decode(errors="replace")
syms = sorted((int(a, 16), n) for a, t, n in (l.split()[:3] for l in subprocess.run(["nm", sys.argv[2]], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3) if t in "tT")
def name(a):
    lo, hi = 0, len(syms)
    while lo < hi:
        m = (lo + hi) // 2
        if syms[m][0] <= a: lo = m + 1
        else: hi = m
    return f"{syms[lo-1][1]}+{a - syms[lo-1][0]:x}" if lo and a - syms[lo-1][0] < 0x8000 and a >= syms[0][0] else None
time.sleep(0.2)
try: s.recv(65536)
except socket.timeout: pass
for i in range(4):
    r = ask("info registers"); rip = re.search(r"RIP=([0-9a-f]+) RFL=([0-9a-f]+)", r); rsp = re.search(r"RSP=([0-9a-f]+)", r); cpl = re.search(r"CPL=(\d)", r)
    if not rip: continue
    a = int(rip.group(1), 16); st = ask(f"x/120gx 0x{rsp.group(1)}") if cpl.group(1) == "0" else ""
    seen = [n for n in (name(int(v, 16)) for l in st.splitlines() if ":" in l for v in re.findall(r"0x([0-9a-f]{16})", l.split(":", 1)[1])) if n]
    print(f"        rip {name(a) or hex(a)} cpl {cpl.group(1)} flags {rip.group(2)}" + (" < " + " < ".join(seen[:14]) if i in (0, 3) else ""))
    time.sleep(0.2)
