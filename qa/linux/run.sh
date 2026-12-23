#!/bin/bash
# Linux-layer selftest: build a test ISO in ~/cs/linux (fast WSL filesystem),
# boot it headless under KVM, print the [linux] / [linux-test] serial lines.
# Usage (from Windows; root for /dev/kvm): wsl -d Ubuntu -u root -- bash /mnt/d/careos_work/linux/qa/linux/run.sh [timeout_s] [extra make vars]
# Stops early once serial matches $DONE (default "[linux-test] done").
set -e
SRC=$(cd "$(dirname "$0")/../.." && pwd)
B=/root/cs/$(basename "$SRC")
T=${1:-180}; shift || true
mkdir -p "$B"; t0=$(date +%s)
rsync -a --delete --exclude .git --exclude .superpowers --exclude 'tests/linux/bin' \
      --exclude '*.o' --exclude '*.d' --exclude 'kernel/kernel.elf' --exclude '*.iso' --exclude '*.img' --exclude /build --exclude /shots \
      "$SRC/" "$B/" --filter='P *.o' --filter='P *.d' --filter='P kernel/kernel.elf' --filter='P tests/linux/bin/' --filter='P careos.img' --filter='P .qa-vars'
echo "[qa] sync $(( $(date +%s) - t0 ))s"
cd "$B"
t0=$(date +%s)
# make does not rebuild when only -D flags change: drop the objects of files
# that test QA/selftest defines whenever the extra make variables differ.
if [ "$(cat .qa-vars 2>/dev/null)" != "flags: $*" ]; then
  grep -rl --include='*.c' -E 'CAREOS_(QA_|SMP|LINUX_SELFTEST|HEAPCHECK)' . | sed 's/\.c$/.o/' | xargs rm -f
  echo "flags: $*" > .qa-vars
fi
mkdir -p tests/linux/bin
if [ -z "$BUILD_ONLY" ] || [ ! -f tests/linux/bin/x_ca ]; then           # a build alone leaves another run's server be
OLD=$(cat /tmp/lxqa-net.pid 2>/dev/null || true)                    # our own server, left behind by an interrupted run
if [ -n "$OLD" ] && tr '\0' ' ' < "/proc/$OLD/cmdline" 2>/dev/null | grep -q qa/linux/netserver.py; then kill "$OLD"; sleep 0.3; fi
python3 "$SRC/qa/linux/netserver.py" tests/linux/bin > /tmp/lxqa-net.log 2>&1 &
NPID=$!; echo $NPID > /tmp/lxqa-net.pid; trap 'kill $NPID 2>/dev/null' EXIT
for i in $(seq 50); do grep -q ready /tmp/lxqa-net.log && break; sleep 0.1; done
grep -q ready /tmp/lxqa-net.log || { echo '[qa] the test server did not start'; tail -3 /tmp/lxqa-net.log; exit 1; }
fi
make -j12 LINUX_TESTS=1 LINUX_SELFTEST=1 QA_AUTOLOGIN=1 "$@" > build.log 2>&1 || { tail -40 build.log; exit 1; }
echo "[qa] build $(( $(date +%s) - t0 ))s"; t0=$(date +%s)
[ -n "$BUILD_ONLY" ] && exit 0
[ -f careos.img ] || truncate -s 64M careos.img
# The Linux guest disk (make linux-root), copied to the fast WSL disk when newer.
LXIMG=/mnt/d/careos_work/linux-root/careos-linux.img
LXDRV=()
MAINDRV=(-drive file=careos.img,format=raw,if=ide,index=0)
if [ -f "$LXIMG" ] && [ -z "$NO_LXDISK" ]; then
  [ "$LXIMG" -nt careos-linux.img ] && cp --sparse=always "$LXIMG" careos-linux.img
  if [ -n "$LXDISK_IDE" ]; then     # the Linux disk as the legacy-IDE primary master (a throwaway copy:
    cp --sparse=always careos-linux.img careos-linux-ide.img   # the native ext2 must refuse it, but a bug would write)
    MAINDRV=(-drive file=careos-linux-ide.img,format=raw,if=ide,index=0)
    LXDRV=(-drive file=careos.img,format=raw,if=virtio)
  elif [ -n "$LXDISK_FIRST" ]; then   # both on AHCI, the Linux disk on port 0 (enumerates first)
    MAINDRV=()
    LXDRV=(-device ahci,id=ahci0 -drive file=careos-linux.img,format=raw,if=none,id=lxd -device ide-hd,drive=lxd,bus=ahci0.0
           -drive file=careos.img,format=raw,if=none,id=cad -device ide-hd,drive=cad,bus=ahci0.1)
  else
    LXDRV=(-drive file=careos-linux.img,format=raw,if=virtio)
  fi
fi
rm -f serial.log /tmp/lxqa-times
qemu-system-x86_64 -m 4096M -smp ${CPUS:-6} -accel kvm -cpu ${QCPU:-host} -cdrom careos.iso -no-reboot \
  -serial file:serial.log -vga std -display none -machine pc,usb=off \
  "${MAINDRV[@]}" "${LXDRV[@]}" \
  -netdev user,id=net0 -device e1000,netdev=net0 \
  ${SHOT:+-monitor unix:/tmp/lxqa-mon.sock,server,nowait} >/dev/null 2>&1 &
QPID=$!
quiet=0; size=0
for i in $(seq 1 "$T"); do
  sleep 1
  now=$(stat -c %s serial.log 2>/dev/null || echo 0)              # a guest silent for ${QUIET:-40} s is stuck
  if [ "$now" = "$size" ]; then quiet=$((quiet + 1)); else quiet=0; size=$now; fi
  [ $quiet -ge "${QUIET:-40}" ] && { echo "[qa] silent for $quiet s: stuck"; break; }
  echo "$i $(grep -a '^\[linux' serial.log 2>/dev/null | tail -1)" >> /tmp/lxqa-times
  grep -aq -E "${DONE:-\[linux-test\] done}" serial.log 2>/dev/null && break
  kill -0 $QPID 2>/dev/null || break
done
if [ -n "$SHOT" ]; then   # SHOT=<png path>: screenshot once serial says DONE
  sleep "${SHOT_WAIT:-4}"
  python3 "$SRC/qa/linux/shot.py" /tmp/lxqa-mon.sock "$SHOT" && echo "[qa] shot $SHOT"
fi
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null || true
echo "[qa] boot+tests $(( $(date +%s) - t0 ))s"
grep -a -E '\[linux-term|\[wl|\[qa\]|\[linux|\[native\]|PANIC|panic|fault' serial.log | head -200
cp serial.log "$SRC/qa/linux/last-serial.log" 2>/dev/null || true
