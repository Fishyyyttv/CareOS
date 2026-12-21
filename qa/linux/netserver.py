#!/usr/bin/env python3
"""The other end of the guest's network tests. QEMU's user network shows this
machine's loopback as 10.0.2.2. Ports: 18007 TCP and UDP echo, 18019 a stream
("<seed> <bytes>\\n" gets that many pattern bytes), 18443 HTTPS with a
certificate made for this run, 18080 the same pages without TLS.  Usage: netserver.py <directory for the CA file>"""
import http.server, os, socket, socketserver, ssl, subprocess, sys, tempfile, threading

BASE = bytes((i * 31 + (i >> 8) * 7) & 255 for i in range(65536))

class Echo(socketserver.BaseRequestHandler):
    def handle(self):
        while d := self.request.recv(65536): self.request.sendall(d)
class Stream(socketserver.BaseRequestHandler):
    def handle(self):
        seed, n = map(int, self.request.makefile("rb").readline().split())
        block = BASE.translate(bytes((c + seed) & 255 for c in range(256)))
        while n > 0: k = min(n, 65536); self.request.sendall(block[:k]); n -= k
class Tcp(socketserver.ThreadingTCPServer):
    allow_reuse_address = True; daemon_threads = True; request_queue_size = 128
    def handle_error(self, *_): pass
def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1", 18007))
    while True:
        d, a = s.recvfrom(65536); s.sendto(d, a)
class Web(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *_): pass
    def do_GET(self):
        body = BASE * (128 if self.path == "/big" else 0) or b"hello over tls\n"          # /big: 8 MiB
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
class Https(http.server.ThreadingHTTPServer):
    def finish_request(self, sock, addr):
        sock.settimeout(20); super().finish_request(self.ctx.wrap_socket(sock, server_side=True), addr)
    def handle_error(self, *_): pass

out = sys.argv[1]; os.makedirs(out, exist_ok=True)
with tempfile.TemporaryDirectory() as t:
    key, crt = t + "/key.pem", t + "/crt.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-days", "3", "-subj", "/CN=careos-qa",
                    "-addext", "subjectAltName=IP:10.0.2.2,IP:127.0.0.1", "-keyout", key, "-out", crt], check=True, capture_output=True)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(crt, key)
    pem = open(crt).read()
    with open(out + "/x_ca", "w") as f: f.write(pem)
Https.ctx = ctx
class Http(http.server.ThreadingHTTPServer):
    def handle_error(self, *_): pass
servers = [Tcp(("127.0.0.1", 18007), Echo), Tcp(("127.0.0.1", 18019), Stream), Https(("127.0.0.1", 18443), Web), Http(("127.0.0.1", 18080), Web)]
for s in servers: threading.Thread(target=s.serve_forever, daemon=True).start()
print("netserver ready", flush=True)
udp()
