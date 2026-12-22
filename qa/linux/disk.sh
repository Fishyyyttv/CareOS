#!/bin/bash
# Is what programs saved still there after the power went, after a shutdown,
# and is the disk in order then? One machine per case, all at the same time,
# each on its own copy (an overlay) of the Linux disk.
#   cut K     saves files until the power goes after K tenths of a second of it;
#             the next start must find every save it had been told of; that one
#             is shut down properly and e2fsck looks at the disk
#   fill      until there is no room; then as above
#   sql K     the same with SQLite's write-ahead log
#   ffkeep    Firefox: a page and a download, shut down; both are there after the next start
#   eio K     one write to the disk fails, the K-th: no save after it is told of, the
#             person is told, and what was saved before is there
#   aside     home folders of people who are gone are nobody's to read
#   ffcut     the same, but the power goes; what Firefox keeps is whole
# As root: bash qa/linux/disk.sh [CASE...]   (NO_BUILD=1: the kernel wl.sh built)
SRC=/mnt/d/careos_work/linux; B=/root/cs/linux; Q=/tmp/dkq; cd "$SRC" || exit 1
# fill writes the whole disk, twice over: alone, and in memory. On the drive it once took the last byte, and WSL with it.
if [ "$*" = fill ]; then
  [ $(awk '/MemAvailable/ { print int($2 / 1048576) }' /proc/meminfo) -ge 17 ] || { echo "fill: needs 17 GB of free memory"; exit 1; }
  Q=/run/dkq-fill; mkdir -p $Q; mount -t tmpfs -o size=14G dkq $Q || exit 1; trap 'umount $Q' EXIT
elif [[ $# = 0 || " $* " = *" fill "* ]]; then echo "fill runs on its own: disk.sh fill; without a list the others run"; [ $# = 0 ] || exit 1
fi
[ $(df --output=avail -BG /mnt/d | tail -1 | tr -dc 0-9) -ge 3 ] || { echo "less than 3 GB free on D:"; exit 1; }
mkdir -p $Q
[ -n "$NO_BUILD" ] || BUILD_ONLY=1 bash qa/linux/run.sh 1 LINUX_SELFTEST=0 QA_WL=1 > $Q/build.log 2>&1 || { grep -E '(error|undefined).*' $Q/build.log | head -20; exit 1; }
IMG=/mnt/d/careos_work/linux-root/careos-linux.img; L=$B/disk-qa.img          # of its own: the selftest writes to the other copy
if [ "$IMG" -nt $L ] || [ qa/linux/sql.py -nt $L ]; then
  cp --sparse=always "$IMG" $L
  printf 'write %s /opt/careos-test/sql.py\nsif /opt/careos-test/sql.py mode 0100644\n' $SRC/qa/linux/sql.py | debugfs -w -f - $L > /dev/null 2>&1
fi
T=/careos/System/linux/disk_write_test; D=qa
faulty() {   # K: the K-th write fails, the others do not
  for i in $(seq 1 $(($1 - 1))); do printf '[set-state]\nevent = "write_aio"\nstate = "%s"\nnew_state = "%s"\n' $i $((i + 1)); done
  printf '[inject-error]\nevent = "write_aio"\nerrno = "5"\nonce = "on"\nstate = "%s"\n' $1
}
boot() {   # NAME LOG [DRIVER]: starts one, its pid in $pid
  rm -f "$2"
  local mem=2048; [[ $1 = ff* ]] && mem=4096
  qemu-system-x86_64 -m ${mem}M -smp ${CPUS:-4} -accel kvm -cpu host -drive file=$B/careos.iso,format=raw,if=none,id=iso,readonly=on -device virtio-blk-pci,drive=iso,bootindex=0 -no-reboot -serial "file:$2" -vga std -display none -machine pc,usb=off \
    -device ahci,id=ahci0 -drive file=$Q/$1.ext2,format=raw,if=none,id=cad -device ide-hd,drive=cad,bus=ahci0.0 -drive file=$3$Q/$1.qcow2,format=qcow2,if=virtio \
    -netdev user,id=net0,guestfwd=tcp:10.0.2.100:80-cmd:'bash qa/linux/page.sh' -device e1000,netdev=net0 -fw_cfg name=opt/careos/wlqa,file=$Q/$1.txt > $Q/$1.qemu 2>&1 & pid=$!
}
until_says() { for i in $(seq $(( $3 * 10 ))); do grep -aqE -- "$2" "$1" 2>/dev/null && return 0; grep -aqE "wl-qa. FAIL" "$1" 2>/dev/null && break; kill -0 $pid 2>/dev/null || break; sleep 0.1; done; grep -aqE -- "$2" "$1"; }
one() {
  local n=$1 k=${1#*-} l1=$Q/$1.1.log l2=$Q/$1.2.log; bad=
  rm -f $Q/$n.qcow2; qemu-img create -q -f qcow2 -b $L -F raw $Q/$n.qcow2
  rm -f $Q/$n.ext2; truncate -s 100M $Q/$n.ext2; mkfs.ext2 -q -F -O ^resize_inode -b 1024 -I 128 -L CareOS $Q/$n.ext2 98000 2>/dev/null
  if [ $n = aside ]; then
    qemu-img convert -O raw $Q/$n.qcow2 $Q/$n.img
    printf '%s\n' 'mkdir /home/user' 'sif /home/user uid 4242' 'mkdir /home/gone' 'sif /home/gone uid 1000' 'sif /home/gone mode 040755' "write $SRC/qa/linux/page.sh /home/gone/secret" 'mkdir /home/other' 'sif /home/other uid 1001' 'sif /home/other mode 040700' | debugfs -w -f - $Q/$n.img > /dev/null 2>&1
    qemu-img convert -O qcow2 $Q/$n.img $Q/$n.qcow2; rm $Q/$n.img
  fi
  case $n in
    aside) w="start /usr/bin/python3 /opt/careos-test/sql.py aside"; tell='\[d\] aside' ;;
    ff*)   w="start /usr/lib/firefox-esr/firefox-esr http://10.0.2.100/first http://10.0.2.100/file.bin"; tell='download: file.bin is in' ;;
    cut-*|eio-*) w="start $T hammer $D"; tell='^\[linux-out\] \[d\] ' ;;
    sql-*) w="start /usr/bin/python3 /opt/careos-test/sql.py hammer"; tell='^\[linux-out\] \[d\] ' ;;
    fill)  w="start $T fill $D"; tell='filled .*: good' ;;
  esac
  printf '%s\nwait 600000\n' "$w" > $Q/$n.txt; [[ $n = ffkeep* ]] && printf '%s\nwait 32000\ndo poweroff\n' "$w" > $Q/$n.txt
  via=; [[ $n = eio-* ]] && { faulty $k > $Q/$n.conf; via=blkdebug:$Q/$n.conf:; }
  long=50; [ $n = fill ] && long=180                          # the whole disk is written
  boot $n $l1 $via; until_says $l1 "$tell" $long || bad="$bad; nothing saved: $(grep -a 'linux-out' $l1 | tail -2)"
  case $n in
    fill|aside) ;; eio-*) sleep 9; grep -aq 'does not take writes' $l1 || bad="$bad; the error went unnoticed" ;; ffkeep*) until_says $l1 'home folder saved' 40 || bad="$bad; no proper shutdown"; sleep 1 ;; ffcut) sleep 6 ;;
    *) sleep $((k / 10)).$((k % 10)) ;;
  esac
  kill -9 $pid; wait $pid 2>/dev/null
  last=$(grep -aE '^\[linux-out\] \[d\] [0-9]+.?$' $l1 | tail -1 | tr -d '\r' | sed 's/.* //'); [ -n "$last" ] || last=0
  case $n in
    cut-*|eio-*) w="start $T check $D $last" ;;
    sql-*) w="start /usr/bin/python3 /opt/careos-test/sql.py check $last" ;;
    fill)  w="start $T hammer $D/after" ;;
    aside) w="start /usr/bin/python3 /opt/careos-test/sql.py aside" ;;
    ff*)   w="start /usr/bin/python3 /opt/careos-test/sql.py firefox" ;;
  esac
  z=3000; [[ $n = ff* ]] && z=9000; printf '%s\nwait %s\ndo poweroff\n' "$w" $z > $Q/$n.txt
  boot $n $l2; until_says $l2 'home folder' 60 || bad="$bad; no proper shutdown"
  for i in $(seq 50); do kill -0 $pid 2>/dev/null || break; sleep 0.1; done; kill -9 $pid 2>/dev/null; wait $pid 2>/dev/null
  grep -aq 'home folder saved' $l2 || bad="$bad; not saved at shutdown"
  [ $n = fill ] || grep -aq ': good' $l2 || bad="$bad; $(grep -a 'linux-out' $l2 | head -5)"
  grep -aE 'PANIC|does not take writes|, read-only' $([[ $n = eio-* ]] || echo $l1) $l2 && bad="$bad; see above"
  qemu-img convert -O raw $Q/$n.qcow2 $Q/$n.img; e2fsck -fn $Q/$n.img > $Q/$n.fsck 2>&1 || bad="$bad; e2fsck: $(sed -n 2,8p $Q/$n.fsck)"
  rm -f $Q/$n.img $Q/$n.qcow2 $Q/$n.ext2
  [ -z "$bad" ] && echo "ok    $n (${last:-0} saves) $(grep -a ': good' $l1 $l2 | tail -1 | sed 's/.*\] //' | tr -d '\r')" || { echo "FAIL  $n: $bad"; return 1; }
}
[ $# = 0 ] && set -- cut-3 cut-17 cut-41 cut-68 sql-12 sql-55 eio-28 eio-29 eio-47 ffkeep ffcut aside
pids=(); r=0; for n in "$@"; do one "$n" & pids+=($!); done; for p in "${pids[@]}"; do wait $p || r=1; done; exit $r
