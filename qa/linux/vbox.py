"""A qa/linux/desk script in VirtualBox, in a machine of its own (CareOS-qa-linux).
Usage, on Windows, after a build by qa/linux/wl.sh:  py qa/linux/vbox.py SCRIPT [SECONDS [MB [CPUS]]]
The script goes onto a fresh copy of the Linux disk as /qa.txt. Each line of the
serial log is shown with the time since power-on by the PC's own clock (the
machine's clock may run slow). Pictures: shots/vb_NAME.png.
"aim" and "out" lines are done from here with VirtualBox's own mouse and keyboard."""
import os, re, subprocess, sys, time
VB = r"C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"; VM = "CareOS-qa-linux"; D = r"D:\careos_work\vbox-qa"
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
name = sys.argv[1]; secs, mb, cpus = (sys.argv[2:] + ["75", "4096", "2"][len(sys.argv) - 2:])[:3]
def vb(*a, ok=True):
    r = subprocess.run([VB, *a], capture_output=True, text=True)
    if ok and r.returncode: sys.exit(f"VBoxManage {' '.join(a)}\n{r.stderr}")
    return r.stdout
def off(): return not re.search('VMState="(running|stopping|starting)"', vb("showvminfo", VM, "--machinereadable"))
HAND = r"""$v = New-Object -ComObject VirtualBox.VirtualBox; $s = New-Object -ComObject VirtualBox.Session
$v.FindMachine('CareOS-qa-linux').LockMachine($s, 1); $c = $s.Console
while (($l = [Console]::In.ReadLine()) -ne $null) { $a = $l.Split(' ')
 if ($a[0] -eq 'm') { $c.Mouse.PutMouseEvent([int]$a[1], [int]$a[2], [int]$a[3], 0, [int]$a[4]) }
 elseif ($a[0] -eq 'k') { foreach ($x in $a[1..99]) { $c.Keyboard.PutScancode([Convert]::ToInt32($x, 16)) } }
 elseif ($a[0] -eq 'z') { Start-Sleep -Milliseconds ([int]$a[1]) } }
$s.UnlockMachine()"""
hand = None
def do(*lines):
    global hand
    if not hand: hand = subprocess.Popen(["powershell", "-NoProfile", "-Command", HAND], stdin=subprocess.PIPE, text=True, bufsize=1)
    for l in lines: hand.stdin.write(l + "\n")
    hand.stdin.flush()
KEYS = {c: a + i for r, a in (("1234567890-=", 2), ("qwertyuiop", 16), ("asdfghjkl;", 30), ("zxcvbnm,./", 44)) for i, c in enumerate(r)} | {" ": 57}
def out_(t):
    w, _, r = t.partition(" ")
    if w == "click": do("m 0 0 0 1", "z 60", "m 0 0 0 0")
    elif w == "type":
        for c in r: do(f"k {KEYS[c]:x} {KEYS[c] | 128:x}", "z 15")
    elif w == "keys": k = r.split(); do("k " + " ".join(k), "z 30", "k " + " ".join(f"{int(x, 16) | 128:x}" for x in reversed(k)))
    elif w == "wheel": do(f"m 0 0 {r} 0")
    elif w == "roll": n, ms = map(int, r.split()); do(*[l for i in range(ms // 40) for l in (f"m 0 0 {n} 0", "z 40")])
os.makedirs(D, exist_ok=True); os.makedirs(HERE + r"\shots", exist_ok=True)
if f'"{VM}"' not in vb("list", "vms"):
    vb("createvm", "--name", VM, "--ostype", "Other_64", "--basefolder", D, "--register")
    vb("modifyvm", VM, "--graphicscontroller", "vboxsvga", "--vram", "128", "--nic1", "nat", "--nictype1", "82540EM", "--audio-enabled", "off",
       "--mouse", "ps2", "--uart1", "0x3F8", "4", "--uartmode1", "file", D + r"\serial.log", "--boot1", "dvd")
    vb("storagectl", VM, "--name", "IDE", "--add", "ide"); vb("storagectl", VM, "--name", "SATA", "--add", "sata", "--portcount", "2")
    vb("createmedium", "disk", "--filename", D + r"\careos.vdi", "--size", "256")
    vb("storageattach", VM, "--storagectl", "SATA", "--port", "0", "--device", "0", "--type", "hdd", "--medium", D + r"\careos.vdi")
if not off(): sys.exit(f"{VM} is running")
if not os.path.exists(D + r"\linux.img"): open(D + r"\linux.img", "w").close(); subprocess.run(["fsutil", "sparse", "setflag", D + r"\linux.img"], check=True)      # only what is in it takes room
subprocess.run(["wsl", "-d", "Ubuntu", "-u", "root", "--", "bash", "/mnt/d/careos_work/linux/qa/linux/vbox.sh", name, *filter(None, [os.environ.get("CAREOS_ISO")])], check=True)
n = os.path.getsize(D + r"\linux.img") // 512; V = D + r"\linux.vmdk"
if os.path.exists(V) and f"RW {n} FLAT" not in open(V).read():          # it describes an image of another size: the machine would see only a part
    vb("storageattach", VM, "--storagectl", "SATA", "--port", "1", "--device", "0", "--type", "hdd", "--medium", "none", ok=False)
    for l in vb("list", "hdds").splitlines():                          # what earlier machines wrote, all of it thrown away anyway
        m = re.match(r"Location:\s+(.*)", l)
        if m and m[1].startswith(D + "\\" + VM + "\\Snapshots\\"): vb("closemedium", "disk", m[1], "--delete", ok=False)
    vb("closemedium", "disk", V, ok=False); os.remove(V)
if not os.path.exists(V):
    # the image as it is, with a description beside it
    open(D + r"\linux.vmdk", "w", newline="\n").write(f"""# Disk DescriptorFile
version=1
CID=6c696e75
parentCID=ffffffff
createType="monolithicFlat"

RW {n} FLAT "linux.img" 0

ddb.virtualHWVersion = "4"
ddb.adapterType = "ide"
ddb.geometry.cylinders = "{min(n // 1008, 16383)}"
ddb.geometry.heads = "16"
ddb.geometry.sectors = "63"
ddb.uuid.image = "5c2f6f0e-7d0a-4b53-9d5e-0c61726564f5"
ddb.uuid.parent = "00000000-0000-0000-0000-000000000000"
ddb.uuid.modification = "00000000-0000-0000-0000-000000000000"
ddb.uuid.parentmodification = "00000000-0000-0000-0000-000000000000"
""")
vb("storageattach", VM, "--storagectl", "SATA", "--port", "1", "--device", "0", "--type", "hdd", "--medium", "none", ok=False)
vb("storageattach", VM, "--storagectl", "SATA", "--port", "1", "--device", "0", "--type", "hdd", "--medium", D + r"\linux.vmdk", "--mtype", "immutable")      # what the machine writes is forgotten at its next start
vb("storageattach", VM, "--storagectl", "IDE", "--port", "1", "--device", "0", "--type", "dvddrive", "--medium", D + r"\careos.iso")
# "# ide": CareOS's disk is an IDE one, as in the person's machine: "# size", or CAREOS_DISK (a copy: it is written to)
txt = open(HERE + rf"\qa\linux\desk\{name}.txt").read(); I = os.environ.get("CAREOS_DISK") or D + r"\ide.vdi"
vb("storageattach", VM, "--storagectl", "IDE", "--port", "0", "--device", "0", "--type", "hdd", "--medium", "none", ok=False)
vb("storageattach", VM, "--storagectl", "SATA", "--port", "0", "--device", "0", "--type", "hdd", "--medium", "none" if re.search("^# ide", txt, re.M) else D + r"\careos.vdi", ok=False)
if re.search("^# ide", txt, re.M):
    if not os.environ.get("CAREOS_DISK") and re.search("^# disk .* fresh", txt, re.M):
        vb("closemedium", "disk", I, ok=False)
        if os.path.exists(I): os.remove(I)
        vb("createmedium", "disk", "--filename", I, "--size", re.search(r"^# size (\d+)M", txt, re.M)[1])
    vb("storageattach", VM, "--storagectl", "IDE", "--port", "0", "--device", "0", "--type", "hdd", "--medium", I)
vb("modifyvm", VM, "--memory", mb, "--cpus", cpus, "--audio-enabled", "on" if os.environ.get("VBAUDIO") else "off", "--audio-driver", "was" if os.environ.get("VBAUDIO") == "was" else "null", "--audio-controller", "ac97", "--audio-out", "on")
if re.search(r"^# bench", open(HERE + rf"\qa\linux\desk\{name}.txt").read(), re.M):
    import benchserver; benchserver.serve(D + r"\www", lambda l: (print(f"{time.time() - t0:7.2f} {l}", flush=True), out.write(l + "\n")))
    vb("modifyvm", VM, "--nat-localhostreachable1", "on", ok=False)
log = D + r"\serial.log"
if os.path.exists(log): os.remove(log)
t0 = time.time(); vb("startvm", VM, "--type", os.environ.get("VBTYPE", "headless")); seen = b""; done = False
out = open(D + rf"\{name}.log", "w", encoding="utf-8")
try:
    while time.time() - t0 < float(secs) and not done:
        time.sleep(0.004 if b"chirp" in seen[-3000:] else 0.05); new = open(log, "rb").read()[len(seen):] if os.path.exists(log) else b""
        new = new[:new.rfind(b"\n") + 1]; seen += new
        for l in new.decode("utf-8", "replace").splitlines():
            t = time.time() - t0; out.write(f"{t:7.2f} {l}\n")
            if "aim: " not in l and re.search(r"\[wl-qa\]|PANIC|panic|fault at|out of mem|\[linux\] (mount|disk)", l): print(f"{t:7.2f} {l[:170]}", flush=True)
            if l.startswith("[chirp]"): print(f"{time.time():.3f} {l}", flush=True)
            m = re.match(r"\[wl-qa\] aim: (-?\d+) (-?\d+)", l)
            if m: do("m " + " ".join(str(max(-100, min(100, round(int(d) * 0.4) or (int(d) > 0) - (int(d) < 0)))) for d in m.groups()) + " 0 0")
            m = re.match(r"\[wl-qa\] out (.*)", l)
            if m: out_(m[1])
            m = re.match(r"\[wl-qa\] shot (\w+)", l)
            if m: time.sleep(0.3); vb("controlvm", VM, "screenshotpng", HERE + rf"\shots\vb_{m[1]}.png", ok=False)
            done |= "[wl-qa] done" in l or "shutdown requested" in l
    ran = seen.count(b"[wl-qa]")
    if done and ran < 2: print("FAIL: the machine ran nothing of the script")
    if not done: print("never finished"); vb("controlvm", VM, "screenshotpng", HERE + r"\shots\vb_end.png", ok=False)
finally:
    if hand: hand.stdin.close(); hand.wait(20)
    if b"shutdown requested" in seen:                      # it goes off by itself: told to at the same moment, VirtualBox can hang
        t1 = time.time()
        while not off() and time.time() - t1 < 15: time.sleep(0.3)
    if not off(): vb("controlvm", VM, "poweroff", ok=False)
    out.close()
    while not off(): time.sleep(0.2)
    time.sleep(1)
sys.exit(0 if done and ran > 1 and b"[wl-qa] FAIL" not in seen else 1)
