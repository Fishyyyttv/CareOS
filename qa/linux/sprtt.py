# How long is one question to the sound server and its answer, the way Spotify asks (libpulse, waiting
# in the threaded main loop)?  And: small blocks with one such question each, do they keep up?
# sprtt.py [SECONDS [FRAMES in a block]]
import ctypes as C, sys, time
sec = float(sys.argv[1]) if len(sys.argv) > 1 else 8; K = int(sys.argv[2]) if len(sys.argv) > 2 else 512
P = C.CDLL('libpulse.so.0'); V = C.c_void_p; R = 44100
for f in 'pa_threaded_mainloop_new pa_threaded_mainloop_get_api pa_context_new pa_stream_new pa_stream_cork pa_stream_update_timing_info'.split(): getattr(P, f).restype = V
P.pa_stream_writable_size.restype = C.c_size_t
class Spec(C.Structure): _fields_ = [('f', C.c_int), ('r', C.c_uint32), ('c', C.c_uint8)]
class Attr(C.Structure): _fields_ = [(n, C.c_uint32) for n in 'maxl tl pre minreq frag'.split()]
m = V(P.pa_threaded_mainloop_new()); ctx = V(P.pa_context_new(V(P.pa_threaded_mainloop_get_api(m)), b'sprtt'))
OK = C.CFUNCTYPE(None, V, C.c_int, V); SAY = C.CFUNCTYPE(None, V, V); dry = []
@OK
def told(s, ok, u): P.pa_threaded_mainloop_signal(m, 0)
@SAY
def under(s, u): dry.append(time.time())
def call(f, *a):
    P.pa_threaded_mainloop_lock(m); r = f(*a); P.pa_threaded_mainloop_unlock(m); return r
def upto(f, t=10):
    e = time.time() + t
    while time.time() < e:
        if f(): return True
        time.sleep(0.005)
    return False
P.pa_context_connect(ctx, None, 0, None); P.pa_threaded_mainloop_start(m)
assert upto(lambda: call(P.pa_context_get_state, ctx) == 4), 'connected'
s = V(call(P.pa_stream_new, ctx, b'music', C.byref(Spec(5, R, 2)), None)); P.pa_stream_set_underflow_callback(s, under, None)
call(P.pa_stream_connect_playback, s, None, C.byref(Attr(~0, ~0, 0, ~0, 0)), 0x200b, None, None)
assert upto(lambda: call(P.pa_stream_get_state, s) == 2), 'stream ready'
def ask():
    a = time.perf_counter(); P.pa_threaded_mainloop_lock(m); o = V(P.pa_stream_update_timing_info(s, told, None))
    while P.pa_operation_get_state(o) == 0: P.pa_threaded_mainloop_wait(m)
    P.pa_operation_unref(o); P.pa_threaded_mainloop_unlock(m); return (time.perf_counter() - a) * 1000
q = sorted(ask() for _ in range(200)); zero = bytes(K * 8); n = 0
print('a question: %.2f ms in the middle, %.2f in the slowest tenth, %.2f at most' % (q[100], q[180], q[-1]), flush=True)
call(P.pa_stream_cork, s, 0, None, None); t0 = time.time(); w = 0
while time.time() - t0 < sec:
    if call(P.pa_stream_writable_size, s) in (0, 2**64 - 1): time.sleep(0.02); continue
    call(P.pa_stream_write, s, zero, C.c_size_t(len(zero)), None, C.c_int64(0), 0); n += K; ask()
print('blocks of %.1f ms: %.1f s of sound handed over in %.0f s, ran dry %d times' % (K * 1e3 / R, n / R, sec, len(dry)), flush=True)
