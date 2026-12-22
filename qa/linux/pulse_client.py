# What a browser does with a stream, through the real libpulse: callbacks, pause, resume, flush, clock.
import ctypes as C, time, sys
P = C.CDLL('libpulse.so.0'); V = C.c_void_p
for f in 'pa_threaded_mainloop_new pa_threaded_mainloop_get_api pa_context_new pa_stream_new pa_stream_cork pa_stream_flush pa_stream_drain'.split(): getattr(P, f).restype = V
class Spec(C.Structure): _fields_ = [('f', C.c_int), ('r', C.c_uint32), ('c', C.c_uint8)]
class Attr(C.Structure): _fields_ = [(n, C.c_uint32) for n in 'maxl tl pre minreq frag'.split()]
REQ = C.CFUNCTYPE(None, V, C.c_size_t, V); OK = C.CFUNCTYPE(None, V, C.c_int, V)
m = V(P.pa_threaded_mainloop_new()); ctx = V(P.pa_context_new(V(P.pa_threaded_mainloop_get_api(m)), b'client'))
P.pa_context_connect(ctx, None, 0, None); P.pa_threaded_mainloop_start(m)
def upto(f, t=3):
    e = time.time() + t
    while time.time() < e:
        if f(): return True
        time.sleep(0.005)
    return False
assert upto(lambda: P.pa_context_get_state(ctx) == 4), 'connected'
fed = [0]
@REQ
def more(s, n, u): fed[0] += n; P.pa_stream_write(V(s), b'\1' * n, C.c_size_t(n), None, C.c_int64(0), 0)
def call(f, *a):
    P.pa_threaded_mainloop_lock(m); r = f(*a); P.pa_threaded_mainloop_unlock(m); return r
s = V(call(P.pa_stream_new, ctx, b'st', C.byref(Spec(5, 48000, 2)), None))
P.pa_stream_set_write_callback(s, more, None)
a = Attr(0xffffffff, 48000 * 8 // 20, 0xffffffff, 48000 * 8 // 100, 0xffffffff)
call(P.pa_stream_connect_playback, s, None, C.byref(a), 1 | 2 | 8 | 0x2000, None, None)          # corked, interpolated clock, adjust latency
assert upto(lambda: P.pa_stream_get_state(s) == 2), 'stream ready'
done = [0]
@OK
def ok(s, r, u): done[0] += r
def clock():
    t = C.c_uint64(0); return t.value / 1e6 if call(P.pa_stream_get_time, s, C.byref(t)) < 0 else t.value / 1e6
time.sleep(0.2); f0 = fed[0]; assert f0 <= 48000 * 8 // 5, ('fed while paused', f0)
call(P.pa_stream_cork, s, 0, ok, None); assert upto(lambda: done[0] == 1), 'resumed'
time.sleep(0.4); t1 = clock(); time.sleep(1); t2 = clock()
assert abs(t2 - t1 - 1) < 0.08, ('clock', t1, t2)
assert abs(fed[0] / 384000 - 1.4) < 0.35, ('fed', fed[0] / 384000)
call(P.pa_stream_cork, s, 1, ok, None); assert upto(lambda: done[0] == 2); time.sleep(0.3); t3 = clock(); time.sleep(0.4); assert abs(clock() - t3) < 0.03, 'clock stands still'
call(P.pa_stream_flush, s, ok, None); assert upto(lambda: done[0] == 3), 'flushed'
call(P.pa_stream_cork, s, 0, ok, None); assert upto(lambda: done[0] == 4); time.sleep(0.5); t4 = clock(); assert t4 > t3 + 0.2, ('goes on', t3, t4)
P.pa_stream_set_write_callback(s, C.cast(None, REQ), None)
call(P.pa_stream_drain, s, ok, None); assert upto(lambda: done[0] == 5), 'drained'
print('all good: clock %.3f s in 1 s' % (t2 - t1))
