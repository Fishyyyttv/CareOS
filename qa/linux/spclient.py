# Spotify's way with a stream, read from its program: it lets the server choose the length, wants no
# reserve, looks every 100 ms whether there is any room at all and then writes whole blocks, and
# pauses itself the moment the server says it ran dry.  spclient.py [SECONDS [FRAMES in a block]]
import ctypes as C, math, array, sys, time
sec = float(sys.argv[1]) if len(sys.argv) > 1 else 10; K = int(sys.argv[2]) if len(sys.argv) > 2 else 4096
P = C.CDLL('libpulse.so.0'); V = C.c_void_p; R = 44100
for f in 'pa_threaded_mainloop_new pa_threaded_mainloop_get_api pa_context_new pa_stream_new pa_stream_cork pa_stream_flush pa_stream_get_buffer_attr pa_stream_update_timing_info'.split(): getattr(P, f).restype = V
P.pa_stream_writable_size.restype = C.c_size_t
class Spec(C.Structure): _fields_ = [('f', C.c_int), ('r', C.c_uint32), ('c', C.c_uint8)]
class Attr(C.Structure): _fields_ = [(n, C.c_uint32) for n in 'maxl tl pre minreq frag'.split()]
SAY = C.CFUNCTYPE(None, V, V)
m = V(P.pa_threaded_mainloop_new()); ctx = V(P.pa_context_new(V(P.pa_threaded_mainloop_get_api(m)), b'spclient'))
def call(f, *a):
    P.pa_threaded_mainloop_lock(m); r = f(*a); P.pa_threaded_mainloop_unlock(m); return r
def upto(f, t=5):
    e = time.time() + t
    while time.time() < e:
        if f(): return True
        time.sleep(0.005)
    return False
P.pa_context_connect(ctx, None, 0, None); P.pa_threaded_mainloop_start(m)
import os
assert upto(lambda: call(P.pa_context_get_state, ctx) == 4, 10), ('connected', call(P.pa_context_get_state, ctx), P.pa_context_errno(ctx), [k + '=' + v for k, v in os.environ.items() if k in ('XDG_RUNTIME_DIR', 'PULSE_SERVER', 'HOME')])
s = V(call(P.pa_stream_new, ctx, b'music', C.byref(Spec(3, R, 2)), None)); dry = []
@SAY
def under(st, u): dry.append(time.time() - t0); P.pa_stream_cork(s, 1, None, None)
P.pa_stream_set_underflow_callback(s, under, None)
call(P.pa_stream_connect_playback, s, None, C.byref(Attr(~0, ~0, 0, ~0, 0)), 0x200b, None, None)
assert upto(lambda: call(P.pa_stream_get_state, s) == 2), 'stream ready'
got = C.cast(call(P.pa_stream_get_buffer_attr, s), C.POINTER(Attr)).contents; per = R * 4 / 1000
song = array.array('h', (int(9000 * math.sin(2 * math.pi * 440 * i / R)) for i in range(R) for _ in (0, 1))).tobytes(); at = 0
def fill():
    global at
    while call(P.pa_stream_writable_size, s) not in (0, 2**64 - 1):
        b = (song * 2 if K <= R else song * (K // R + 2))[at:at + K * 4]; at = (at + K * 4) % len(song)
        call(P.pa_stream_write, s, b, C.c_size_t(len(b)), None, C.c_int64(0), 0)
t0 = time.time(); fill(); call(P.pa_stream_cork, s, 0, None, None); seen = 0; late = 0; many = 0; last = t0
while time.time() - t0 < sec:
    time.sleep(0.1); now = time.time(); late = max(late, now - last); many += now - last > 0.4; last = now
    call(P.pa_stream_update_timing_info, s, None, None); fill()
    if len(dry) > seen: seen = len(dry); call(P.pa_stream_cork, s, 0, None, None)
print('block %d ms, buffer %d ms: paused %d times in %.0f s%s; the longest wait %.0f ms, %d over 400' % (K * 1000 // R, got.tl / per, len(dry), sec, ' at ' + ' '.join('%.1f' % d for d in dry[:8]) if dry else '', late * 1000, many), flush=True)
sys.exit(bool(dry))
