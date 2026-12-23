# How long do short waits really take?  sleep, and a condition with a time limit (as threads of apps wait).
import ctypes as C, time, threading
L = C.CDLL(None, use_errno=True)
class TS(C.Structure): _fields_ = [('s', C.c_long), ('n', C.c_long)]
def med(f, n=60):
    q = []
    for _ in range(n): a = time.perf_counter(); f(); q.append((time.perf_counter() - a) * 1000)
    q.sort(); return '%.1f/%.1f' % (sum(q) / n, q[-1])
def nap(ms): t = TS(0, int(ms * 1e6)); return lambda: L.nanosleep(C.byref(t), None)
c = threading.Condition()
def cond(ms):
    def f():
        with c: c.wait(ms / 1000)
    return f
for ms in (1, 5, 10, 20, 50): print('wait of %d ms: sleep %s, condition %s (mean/most)' % (ms, med(nap(ms)), med(cond(ms))), flush=True)
print('waits done', flush=True)
