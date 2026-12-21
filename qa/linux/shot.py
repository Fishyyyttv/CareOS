#!/usr/bin/env python3
"""Ask QEMU's monitor for a screendump and save it as PNG (stdlib only).
Usage: shot.py <monitor socket> <out.png>"""
import socket, struct, sys, time, zlib

def screendump(sock_path, ppm):
    s = socket.socket(socket.AF_UNIX); s.connect(sock_path); s.settimeout(5)
    time.sleep(0.3); s.recv(65536)
    s.sendall(f"screendump {ppm}\n".encode()); time.sleep(1.0); s.close()

def ppm_to_png(ppm, png):
    data = open(ppm, "rb").read()
    parts, pos = [], 0
    while len(parts) < 4:                       # P6, width, height, maxval
        while data[pos:pos+1].isspace(): pos += 1
        if data[pos:pos+1] == b"#":
            pos = data.index(b"\n", pos) + 1; continue
        end = pos
        while not data[end:end+1].isspace(): end += 1
        parts.append(data[pos:end]); pos = end
    pos += 1
    w, h = int(parts[1]), int(parts[2])
    raw = b"".join(b"\0" + data[pos + y*w*3: pos + (y+1)*w*3] for y in range(h))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(png, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                          + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

if __name__ == "__main__":
    screendump(sys.argv[1], "/tmp/lxqa.ppm")
    ppm_to_png("/tmp/lxqa.ppm", sys.argv[2])
