#!/usr/bin/env python3
"""Take the pictures a wl_qa script asks for ("[wl-qa] shot NAME" on serial).
Usage: wlshots.py <serial.log> <monitor socket> <out folder> <qemu pid>"""
import os, re, socket, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from shot import ppm_to_png
log, sock, out, pid = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
os.makedirs(out, exist_ok=True)
ppm = sock + ".ppm"; mon = None; seen = 0
while os.path.exists(f"/proc/{pid}"):
    if not mon:
        mon = socket.socket(socket.AF_UNIX)
        try: mon.connect(sock)
        except OSError: mon = None; time.sleep(0.1); continue
    names = re.findall(r"^\[wl-qa\] shot (\w+)", open(log, errors="replace").read() if os.path.exists(log) else "", re.M)
    for n in names[seen:]:
        time.sleep(0.25)
        if os.path.exists(ppm): os.remove(ppm)
        mon.sendall(f"screendump {ppm}\n".encode())
        last = -1
        for _ in range(40):
            time.sleep(0.05); now = os.path.getsize(ppm) if os.path.exists(ppm) else -1
            if now > 0 and now == last: break
            last = now
        try: ppm_to_png(ppm, f"{out}/care_{n}.png")
        except Exception as e: print("[qa] shot", n, "failed:", e)
    seen = len(names)
    time.sleep(0.1)
