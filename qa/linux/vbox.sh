#!/bin/bash
# The Linux side of vbox.py: the files for VirtualBox, the script NAME on the Linux disk as /qa.txt. As root.
set -e; cd /mnt/d/careos_work/linux; O=/mnt/d/careos_work/vbox-qa
cp /root/cs/linux/careos.iso $O/careos.iso
li=$(tr -d '\r' < "qa/linux/desk/$1.txt" | sed -n 's/^# linux //p'); cp "${li:+/root/cs/linux/}${li:-/mnt/d/careos_work/linux-root/careos-linux.img}" $O/linux.img      # as released: a used one replays its journal over the script
t=$(mktemp); tr -d '\r' < "qa/linux/desk/$1.txt" > "$t"; chmod 644 "$t"
debugfs -w -R "write $t qa.txt" $O/linux.img 2>/dev/null
debugfs -R "cat qa.txt" $O/linux.img 2>/dev/null | cmp - "$t"; rm "$t"
