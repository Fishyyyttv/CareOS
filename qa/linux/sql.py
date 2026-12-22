# SQLite as Firefox uses it (write-ahead log, a shared mapping), across a power cut: qa/linux/disk.sh
import sqlite3, sys, os
os.chdir(os.environ["HOME"])
if sys.argv[1] == "aside":
    h = {n: (os.stat("/home/" + n).st_uid, os.stat("/home/" + n).st_mode & 0o7777) for n in os.listdir("/home")}
    olds = [n for n in h if n.startswith("user.old-")]
    try: os.listdir("/home/gone"); shut = False
    except PermissionError: shut = True
    good = h["user"] == (os.getuid(), 0o700) and h["gone"] == (0, 0o700) and h["other"] == (1001, 0o700) and shut and len(olds) == 1 and h[olds[0]] == (0, 0o700)
    print("[d] aside", h, ": good" if good else ": bad", flush=True)
    sys.exit(0)
if sys.argv[1] == "firefox":                   # its history, its other databases, the download seen from here
    import glob
    good = True
    for db in glob.glob(".config/mozilla/firefox/*/*.sqlite"):
        ok = sqlite3.connect(db).execute("pragma integrity_check").fetchone()[0]
        if ok != "ok": good = False; print("[d]", db, ok)
    urls = [u for p in glob.glob(".config/mozilla/firefox/*/places.sqlite") for (u,) in sqlite3.connect(p).execute("select url from moz_places")]
    d = open("Downloads/file.bin", "rb").read(); link = os.path.islink("Downloads/file.bin")
    good = good and d == b"careos! " * 40000 and link and any(u.endswith("/first") for u in urls)
    print("[d] firefox:", len(urls), "addresses, download", len(d), "link" if link else "no link", ": good" if good else ": bad", flush=True)
    sys.exit(0)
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
