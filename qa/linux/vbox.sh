#!/bin/bash
# The Linux side of vbox.py: the files for VirtualBox, the script NAME on the Linux disk as /qa.txt. As root.
set -e; cd /mnt/d/careos_work/linux; O=/mnt/d/careos_work/vbox-qa
cp "${2:-/root/cs/linux/careos.iso}" $O/careos.iso
li=$(tr -d '\r' < "qa/linux/desk/$1.txt" | sed -n 's/^# linux //p'); I="${li:+/root/cs/linux/}${li:-/mnt/d/careos_work/linux-root/careos-linux.img}"      # as released: a used one replays its journal over the script
w="$I $(stat -c "%Y %s" "$I")"; [ "$(cat $O/linux.from 2>/dev/null)" = "$w" ] || { rm -f $O/linux.from; cp --sparse=always "$I" $O/linux.img; echo "$w" > $O/linux.from; }      # VirtualBox never writes to it (immutable)
t=$(mktemp); tr -d '\r' < "qa/linux/desk/$1.txt" > "$t"; chmod 644 "$t"
debugfs -w -R "rm qa.txt" $O/linux.img 2>/dev/null      # the last script: it is not written over
debugfs -w -R "write $t qa.txt" $O/linux.img 2>/dev/null
for f in $(sed -n "s/^# file //p" "$t"); do debugfs -w -R "rm $f" $O/linux.img 2>/dev/null; debugfs -w -R "write qa/linux/$f $f" $O/linux.img 2>/dev/null; done      # "# file NAME": qa/linux/NAME is /NAME there
debugfs -R "cat qa.txt" $O/linux.img 2>/dev/null | cmp - "$t"; rm "$t"
