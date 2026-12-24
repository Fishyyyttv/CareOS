# Linux programs change files in the person's CareOS folders: run on the machine by its own Python (desk/care_wr*.txt).
import errno, os, sys, threading
H = '/careos/home/user/'; D = H + 'Documents/'; bad = 0
def ok(c, what):
    global bad
    if not c: bad += 1; print('WR-FAIL', what, flush=True)
def err(f, *a, **k):
    try: f(*a, **k); return 'none'
    except OSError as e: return errno.errorcode.get(e.errno, str(e.errno))
def put(p, b, m='wb'):
    with open(p, m) as f: f.write(b)
def get(p):
    with open(p, 'rb') as f: return f.read()
def run():
    if not os.path.isdir(D): os.mkdir(D)
    small = os.statvfs(D).f_blocks * 4096 < 1 << 20                       # a disk that was never set up: 48 KB for all of /home
    ok(os.statvfs(D).f_flag & 1 == 0, 'statvfs says read-only'); ok(os.statvfs(D).f_bavail > 0, 'no room said')
    # make, read, change
    put(D + 'hello.cl', b'print 1\n'); ok(get(D + 'hello.cl') == b'print 1\n', 'read back')
    st = os.stat(D + 'hello.cl'); ok(st.st_uid == os.getuid() and st.st_size == 8 and st.st_mode & 0o700 == 0o600, 'stat %r' % (st,)); ok(st.st_mtime > 1e9, 'mtime %r' % st.st_mtime)
    put(D + 'hello.cl', b'2', 'ab'); ok(get(D + 'hello.cl') == b'print 1\n2', 'append')
    put(D + 'hello.cl', b'xy'); ok(get(D + 'hello.cl') == b'xy', 'shorter')
    with open(D + 'hello.cl', 'r+b') as f: f.truncate(1); f.truncate(5); f.seek(7); f.write(b'z')
    ok(get(D + 'hello.cl') == b'x\0\0\0\0\0\0z', 'holes are zero: %r' % get(D + 'hello.cl'))
    ok(err(os.open, D + 'hello.cl', os.O_CREAT | os.O_EXCL | os.O_WRONLY) == 'EEXIST', 'O_EXCL')
    ok('hello.cl' in os.listdir(D), 'listed')
    # folders and renaming, over a file that is there too
    os.mkdir(D + 'proj'); os.mkdir(D + 'proj/a'); put(D + 'proj/a/one', b'1'); put(D + 'proj/two', b'22')
    ok(err(os.rmdir, D + 'proj') == 'ENOTEMPTY', 'rmdir full'); ok(err(os.mkdir, D + 'proj') == 'EEXIST', 'mkdir twice')
    os.rename(D + 'proj/two', D + 'proj/a/one'); ok(get(D + 'proj/a/one') == b'22' and os.listdir(D + 'proj') == ['a'], 'replace in another folder')
    put(D + 'proj/a/tmp', b'333'); os.replace(D + 'proj/a/tmp', D + 'proj/a/one'); ok(get(D + 'proj/a/one') == b'333' and os.listdir(D + 'proj/a') == ['one'], 'replace')
    os.rename(D + 'proj/a', D + 'proj/b'); ok(get(D + 'proj/b/one') == b'333', 'folder renamed')
    ok(err(os.rename, D + 'proj', D + 'proj/b/x') == 'EINVAL', 'into itself'); ok(err(os.rename, D + 'none', D + 'x') == 'ENOENT', 'rename nothing')
    os.rename(D + 'proj/b/one', D + 'proj/b/one'); ok(get(D + 'proj/b/one') == b'333', 'onto itself')
    os.chmod(D + 'proj/b/one', 0o600); ok(os.stat(D + 'proj/b/one').st_mode & 0o777 == 0o600, 'chmod'); os.utime(D + 'proj/b/one', (1e9, 1e9)); ok(os.stat(D + 'proj/b/one').st_mtime == 1e9, 'utime')
    # an open file whose place another file takes: never the other one's contents
    f = os.open(D + 'proj/b/one', os.O_RDWR); os.unlink(D + 'proj/b/one'); put(D + 'proj/b/new', b'other'); 
    try: r = os.read(f, 9)
    except OSError: r = b''
    try: os.write(f, b'BAD')
    except OSError: pass
    os.close(f); ok(b'other' not in r and get(D + 'proj/b/new') == b'other', 'a deleted file and the next one')
    # what a CareOS folder cannot do is said
    ok(err(put, D + 'n' * 64, b'') == 'ENAMETOOLONG', 'long name'); ok(err(os.symlink, 'x', D + 'l') in ('EPERM', 'EROFS'), 'symlink')
    for i in range(31): put(D + 'proj/f%d' % i, b'')
    ok(err(put, D + 'proj/f31', b'') == 'ENOSPC' and err(os.mkdir, D + 'proj/f31') == 'ENOSPC' and len(os.listdir(D + 'proj')) == 32, 'a full folder')
    for i in range(31): os.unlink(D + 'proj/f%d' % i)
    big = b'0123456789abcdef' * 4096 * (1 if small else 16)
    if small: ok(err(put, D + 'big', big) == 'ENOSPC', 'more than lasts'); ok(get(D + 'hello.cl') == b'x\0\0\0\0\0\0z', 'the others are whole')
    else:
        put(D + 'big', big); ok(get(D + 'big') == big, '1 MB'); f = os.open(D + 'big', os.O_RDWR); ok(err(os.ftruncate, f, 17 << 20) == 'EFBIG', 'too large'); os.close(f)
    os.unlink(D + 'big')
    # not the person's, or CareOS's own
    ok(err(put, '/careos/System/x', b'') == 'EROFS', 'System'); ok(err(put, '/careos/etc/hostname', b'') in ('EROFS', 'EACCES'), 'etc'); ok(err(os.mkdir, '/careos/home/other') in ('EROFS', 'EACCES'), 'home')
    for n in ('rc.care', '.session', '.prefs', '.newthing'):
        ok(err(put, H + n, b'x') == 'EACCES', 'may write ' + n); ok(err(os.rename, D + 'hello.cl', H + n) == 'EACCES', 'may rename to ' + n)
    ok(err(os.rename, H + 'Documents', H + '.care') == 'EACCES', 'a folder over .care')
    # several at once
    def many(k):
        for i in range(20): put(D + 'proj/t%d' % k, b'%d ' % i * 50); ok(get(D + 'proj/t%d' % k) == b'%d ' % i * 50, 'thread %d' % k)
    ts = [threading.Thread(target=many, args=(k,)) for k in range(6)]; [t.start() for t in ts]; [t.join() for t in ts]
    for k in range(6): os.unlink(D + 'proj/t%d' % k)
    os.unlink(D + 'proj/b/new'); os.rmdir(D + 'proj/b'); os.rmdir(D + 'proj'); ok(not os.path.exists(D + 'proj'), 'gone')
    put(D + 'kept.txt', b'kept'); f = os.open(D + 'kept.txt', os.O_RDONLY); os.fsync(f); os.close(f); os.unlink(D + 'hello.cl')
try: run()
except BaseException as e:
    import traceback; bad += 1; print('WR-FAIL', traceback.format_exc().replace('\n', ' | '), flush=True)
print('care-write done,', bad, 'bad', flush=True)
