# 自前 miniroot の cpio 構成。@NMINIT@ は build.sh が実バイナリへ置換する。
dir dev 0755 0 0
dir proc 0755 0 0
dir sys 0755 0 0
dir disk0 0755 0 0
dir rfs 0755 0 0
dir p3 0755 0 0
dir newroot 0755 0 0
dir sbin 0755 0 0
dir bin 0755 0 0
nod dev/console 0600 0 0 c 5 1
nod dev/null 0666 0 0 c 1 3
nod dev/zero 0666 0 0 c 1 5
nod dev/full 0666 0 0 c 1 7
nod dev/kmsg 0640 0 0 c 1 11
nod dev/random 0666 0 0 c 1 8
nod dev/urandom 0666 0 0 c 1 9
nod dev/tty 0666 0 0 c 5 0
nod dev/sda 0660 0 0 b 8 0
nod dev/sda1 0660 0 0 b 8 1
nod dev/sda2 0660 0 0 b 8 2
nod dev/sda3 0660 0 0 b 8 3
nod dev/mtd0 0660 0 0 c 90 0
nod dev/mtd1 0660 0 0 c 90 2
nod dev/mtdblock0 0660 0 0 b 31 0
nod dev/mtdblock1 0660 0 0 b 31 1
nod dev/loop0 0660 0 0 b 7 0
nod dev/loop1 0660 0 0 b 7 1
nod dev/loop-control 0660 0 0 c 10 237
file init @NMINIT@ 0755 0 0
file sbin/miniroot-init @NMINIT@ 0755 0 0
file sbin/spiexpand @NMINIT@ 0755 0 0
