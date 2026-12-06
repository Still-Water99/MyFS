#!/bin/sh
# Presentation demo: one feature per step, pausing for Enter between steps.
# Usage: ./demo.sh        (from /mnt/d/os inside WSL)
cd "$(dirname "$0")" || exit 1
IMG=$HOME/demo.img
MNT=$HOME/demo
step() { printf '\n\033[1;36m== %s\033[0m\n' "$1"; }
run()  { printf '\033[1;33m$ %s\033[0m\n' "$*"; sh -c "$*"; }
pause(){ printf '\033[2m[Enter]\033[0m'; read -r _; }

make all >/dev/null || exit 1
fusermount3 -u "$MNT" 2>/dev/null; mkdir -p "$MNT"

step "1. Format a 16 MB disk image";           run "./mkfs $IMG"
run "xxd -l 36 $IMG    # superblock: magic 'MYFS' (0x4D594653), 4096-byte blocks, 4096 blocks"; pause
step "2. Mount it with FUSE";                   run "./myfs $IMG $MNT -s && mount | grep $MNT"; pause
step "3. Directories";                          run "mkdir -p $MNT/docs/notes && ls -la $MNT"
run "stat -c '%n: %h links' $MNT $MNT/docs     # 2 + number of subdirectories"; pause
step "4. Files: write, read, overwrite, append"
run "echo 'hello, filesystem' > $MNT/docs/hi.txt && cat $MNT/docs/hi.txt"
run "echo 'bye' > $MNT/docs/hi.txt && echo 'again' >> $MNT/docs/hi.txt && cat $MNT/docs/hi.txt"; pause
step "5. A 1 MB file: direct + indirect blocks"
run "head -c 1000000 /dev/urandom > /tmp/demo_src && cp /tmp/demo_src $MNT/big && md5sum /tmp/demo_src $MNT/big"
run "stat -c '%n: %s bytes, %b sectors' $MNT/big   # 245 data blocks + 1 indirect block"; pause
step "6. Sparse file: size is not space"
run "dd if=/dev/zero of=$MNT/sparse bs=1 count=1 seek=1000000 status=none"
run "ls -l $MNT/sparse | awk '{print \$5, \$9}' && du -h $MNT/sparse"; pause
step "7. Limits are enforced";                  run "head -c 5000000 /dev/zero > $MNT/huge; ls -l $MNT/huge | awk '{print \$5}'   # max 4,243,456 bytes"; pause
step "8. mv and rm"
run "mv $MNT/docs $MNT/archive && ls $MNT"
run "mv $MNT/archive $MNT/archive/notes/ 2>&1    # a directory can't move inside itself"
run "rm -r $MNT/huge $MNT/archive && ls $MNT"; pause
step "9. Free space (statfs)";                  run "df -h $MNT && df -i $MNT"; pause
step "10. Unmount, mount again: data persists"
run "fusermount3 -u $MNT && ./myfs $IMG $MNT -s && ls -l $MNT && md5sum $MNT/big"
run "fusermount3 -u $MNT"; pause
step "11. fsck: the image is consistent";       run "./fsck $IMG"; pause
step "12. fsck: break a copy on purpose"
run "cp $IMG /tmp/broken.img && printf '\\377' | dd of=/tmp/broken.img bs=1 seek=\$((2*4096 + 400)) conv=notrunc status=none   # mark 8 free blocks used"
run "./fsck /tmp/broken.img"
printf '\nDemo done.\n'
