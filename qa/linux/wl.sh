#!/bin/bash
# Linux programs' windows on the real desktop: builds the QA kernel once, boots
# one machine per script in qa/linux/desk/, all at the same time, and checks what
# the scripts check (gui/wl/wl_qa.c). "# want RE" / "# never RE" lines look at the
# serial log; "# put FILE PATH" (with # ext2) puts a file of desk/ on CareOS's disk. As root: bash qa/linux/wl.sh [SCRIPT...]     logs: /tmp/wlq/NAME.log
SRC=$(cd "$(dirname "$0")/../.." && pwd); N=$(basename "$SRC"); B=/root/cs/$N; Q=/tmp/wlq; [ $N = linux ] || Q=$Q-$N      # each worktree has its own build and logs
LI=$B; [ -f $B/careos-linux.img ] || LI=/root/cs/linux                 # the Linux disk is only read: worktrees share it
mkdir -p $Q; cd "$SRC" || exit 1
[ -n "$NO_BUILD" ] || BUILD_ONLY=1 bash qa/linux/run.sh 1 LINUX_SELFTEST=0 QA_WL=1 > $Q/build.log 2>&1 || { grep -E '(error|undefined|check-colors).*' $Q/build.log | cut -c1-240 | sort -u | head -30; exit 1; }
grep -E 'gui/wl.*warning' $Q/build.log | cut -c1-200
IMG=/mnt/d/careos_work/linux-root/careos-linux.img; [ $LI = $B ] && [ "$IMG" -nt $B/careos-linux.img ] && cp --sparse=always "$IMG" $B/careos-linux.img
[ -f $B/careos.img ] || truncate -s 64M $B/careos.img
one() {
  n=$1; at=; f=${n%%@*}; log=$Q/$n.log;                    # NAME@1 NAME@2: the same script twice
  rm -f "$log" "$Q/$n.sock"; tr -d '\r' < "qa/linux/desk/$f.txt" > "$Q/$n.txt"
  mem=$(sed -n 's/^# mem //p' "$Q/$n.txt")
  li=$(sed -n 's/^# linux //p' "$Q/$n.txt"); lin=(-drive file=$LI/${li:-careos-linux.img},format=raw,if=virtio,snapshot=$(grep -q '^# keep' "$Q/$n.txt" && echo off || echo on)); grep -q '^# ahci' "$Q/$n.txt" && lin=(-drive file=$LI/${li:-careos-linux.img},format=raw,if=none,id=lxd,snapshot=on -device ide-hd,drive=lxd,bus=ahci0.1); grep -q '^# nolinux' "$Q/$n.txt" && lin=()      # a machine without the Linux disk
  cad=$B/careos.img; if grep -q '^# ext2' "$Q/$n.txt"; then cad=$Q/$n.ext2; rm -f $cad; truncate -s 160M $cad; mkfs.ext2 -q -F -O ^resize_inode -b 1024 -I 128 -L CareOS $cad 159000; printf 'mkdir /home\nmkdir /home/user\n%s\n' "$(sed -n 's/^# put /write qa\/linux\/desk\//p' "$Q/$n.txt")" | debugfs -w -f - $cad > /dev/null 2>&1; fi   # CareOS's own disk as `make` makes it
  own=$(sed -n 's/^# disk \([^ ]*\).*/\1/p' "$Q/$n.txt"); csnap=on      # "# disk NAME [fresh]": CareOS's disk stays for the next script that names it
  if [ -n "$own" ]; then csnap=off
    if grep -q '^# disk .* fresh' "$Q/$n.txt"; then if [ "$cad" = $B/careos.img ]; then truncate -s 0 $Q/$own.disk; truncate -s "$(sed -n 's/^# size //p' "$Q/$n.txt" | grep . || echo 64M)" $Q/$own.disk; else cp --sparse=always $cad $Q/$own.disk; fi; fi
    cad=$Q/$own.disk; fi
  cads=(-drive file=$cad,format=raw,if=none,id=cad,snapshot=$csnap -device ide-hd,drive=cad,bus=ahci0.0); grep -q '^# ide' "$Q/$n.txt" && cads=(-drive file=$cad,format=raw,if=ide,index=0,media=disk,cache=unsafe,snapshot=$csnap)      # the old way, as in the person's machine
  snd=(); grep -qE '^# (tone |record)' "$Q/$n.txt" && { rm -f $Q/$n.wav; snd=(-audiodev wav,id=snd,path=$Q/$n.wav -device AC97,audiodev=snd); }      # what the speakers would play
  qemu-system-x86_64 -m ${mem:-2048}M -smp ${CPUS:-6} -accel kvm -cpu host -drive file=$B/careos.iso,format=raw,if=none,id=iso,readonly=on -device virtio-blk-pci,drive=iso,bootindex=0 -no-reboot -serial "file:$log" -vga std -display none -machine pc,usb=off \
    -device ahci,id=ahci0 "${cads[@]}" "${lin[@]}" "${snd[@]}" \
    -netdev user,id=net0,guestfwd=tcp:10.0.2.100:80-cmd:'bash qa/linux/page.sh' -device e1000,netdev=net0 -fw_cfg name=opt/careos/wlqa,file="$Q/$n.txt" -monitor "unix:$Q/$n.sock,server,nowait" > "$Q/$n.qemu" 2>&1 &
  pid=$!; python3 qa/linux/wlshots.py "$log" "$Q/$n.sock" "$SRC/shots" $pid & sp=$!
  for i in $(seq $(( ${T:-75} * 4 ))); do sleep 0.25; grep -aq '^\[wl-qa\] done' "$log" 2>/dev/null && break; kill -0 $pid 2>/dev/null || break; done
  grep -aqE '^\[wl-qa\] done|shutdown requested' "$log" || { kill $sp; at=$(timeout 10 python3 qa/linux/where.py "$Q/$n.sock" $B/kernel/kernel.elf 2>&1); }
  kill $pid 2>/dev/null; wait $pid 2>/dev/null; wait $sp 2>/dev/null
  bad=$(grep -a -E '^\[wl-qa\] FAIL|PANIC|panic|fault at' "$log" | grep -v 'panic notes are off')
  grep -aqE '^\[wl-qa\] done|shutdown requested' "$log" || bad="$bad"$'\n'"never finished; last: $(grep -a '^\[wl-qa\]' "$log" | tail -1)"$'\n'"$at"
  while read -r hz sec; do t=$(python3 qa/linux/tone.py $Q/$n.wav $hz $sec) || bad="$bad"$'\n'"$t"; echo "      $n: $t"; done < <(sed -n 's/^# tone //p' "$Q/$n.txt")
  while read -r re; do grep -aqE -- "$re" "$log" || bad="$bad"$'\n'"never said: $re"; done < <(sed -n 's/^# want //p' "$Q/$n.txt")
  while read -r re; do grep -aqE -- "$re" "$log" && bad="$bad"$'\n'"should not have said: $re"; done < <(sed -n 's/^# never //p' "$Q/$n.txt")
  if [ -z "$(echo "$bad" | tr -d '\n')" ]; then echo "ok    $n ($((i / 4)) s)"; else echo "FAIL  $n ($((i / 4)) s)"; echo "$bad" | sed '/^$/d; s/^/        /'; return 1; fi
}
if grep -q "^# bench" $(printf "qa/linux/desk/%s.txt " "${@%%@*}") 2>/dev/null; then python3 qa/linux/benchserver.py /mnt/d/careos_work/vbox-qa/www > $Q/bench.txt & BS=$!; trap "kill $BS; grep bench $Q/bench.txt" EXIT; fi
[ $# = 0 ] && set -- $(cd qa/linux/desk; ls *.txt | sed 's/.txt$//')
pids=(); r=0; for n in "$@"; do one "$n" & pids+=($!); done; for p in "${pids[@]}"; do wait $p || r=1; done; exit $r
