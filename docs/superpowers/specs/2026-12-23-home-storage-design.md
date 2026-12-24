# Proper storage for the home folder

Why: a CareOS disk that was never formatted keeps /home in a 48 KB store at its end. Real projects do not fit;
and even on ext2 a folder shows 32 items, 512 files and folders exist in all, and listing a folder reads every file into memory.

Goals: a person's whole disk is usable, set up from inside CareOS, by their click, losing nothing whatever happens in between.
Limits: 4096 items a folder, 32768 files and folders in all, 16 MB a file (as before).
Not now: bigger files, resizing, disks with anything on them, the Linux disk.

Approaches: (1) ext2 on the free part of the disk, made by CareOS [chosen: driver, journal, fsck exist; older CareOS reads it too];
(2) a bigger homefs store (whole store rewritten at each save: no); (3) /home on the Linux disk (CareOS's files must not depend on it).

How
- kernel/fs/mkfs.c: ext2, 4 KB blocks, 2048 inodes a group, ends before the last 108 sectors (home store, settings, accounts: untouched).
  Refuses unless everything it will overwrite reads as zeros and there is no partition table. Magic number is written last of all.
- vfs_home_setup(): format step by step -> mount with the magic withheld -> copy the home tree -> read back and compare -> magic.
  Before the magic: a restart finds the disk as it was. The old store stays as a backup.
- Settings > Storage: states the space, one button "Set up", progress, result. A notice when a save did not fit.
- fs_node_t: children grow; nodes come in chunks from the heap; contents are read when needed (vfs_load), let go when idle and unmodified.
- ext2.c: holes read as zeros, shrinking frees the tail, whole blocks are written once, metadata blocks cached, allocation goes on where it was.
Tests: host (tests/host/test_homestore.c: format, e2fsck, power cut after every write, limits, big trees) and desk (store_setup, store_big), then the copied disk.
