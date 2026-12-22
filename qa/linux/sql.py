# SQLite as Firefox uses it (write-ahead log, a shared mapping), across a power cut: qa/linux/disk.sh
import sqlite3, sys, os
os.chdir(os.environ["HOME"])
c = sqlite3.connect("x.db", timeout=10)
if sys.argv[1] == "hammer":
    print("mode", c.execute("pragma journal_mode=wal").fetchone()[0], flush=True)
    c.execute("pragma synchronous=full"); c.execute("pragma wal_autocheckpoint=60")
    c.execute("create table if not exists t(n integer primary key, s blob)"); c.commit()
    r = sqlite3.connect("x.db", timeout=10)
    n = 0
    while True:
        n += 1
        c.execute("insert into t values(?,?)", (n, bytes([n % 251]) * (n * 37 % 9000))); c.commit()
        assert r.execute("select max(n) from t").fetchone()[0] == n
        print("[d]", n, flush=True)
last = int(sys.argv[2])
ok = c.execute("pragma integrity_check").fetchone()[0]
rows = c.execute("select n,s from t order by n").fetchall()
whole = all(k == i + 1 and s == bytes([k % 251]) * (k * 37 % 9000) for i, (k, s) in enumerate(rows))
print("[d] rows", len(rows), "told of", last, ok, "good" if ok == "ok" and whole and len(rows) >= last else "bad:", ": good" if ok == "ok" and whole and len(rows) >= last else "")
