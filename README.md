# MyFS

A filesystem written in C that lives inside a 16 MB disk image and is mounted on Linux with FUSE.
Once mounted, ordinary tools (`ls`, `cp`, `mv`, `rm`, `df`, editors) work on it, data survives
unmount and remount, and a checker (`fsck`) verifies the disk is consistent.

## Requirements

Linux (tested on Ubuntu 24.04 under WSL2) with:

```sh
sudo apt install build-essential pkg-config libfuse3-dev fuse3
```

Keep images and mount points in the Linux home directory (`~`), not under `/mnt/c` or `/mnt/d`:
FUSE mounts and fast I/O don't work well on Windows drives.

## Quick start

```sh
make all                      # builds mkfs, myfs and fsck
./mkfs ~/disk.img             # format a 16 MB image
mkdir -p ~/mnt
./myfs ~/disk.img ~/mnt -s    # mount (single-threaded; add -f -d to watch requests)
echo hello > ~/mnt/hi.txt && cat ~/mnt/hi.txt
fusermount3 -u ~/mnt          # unmount
./fsck ~/disk.img             # check the image: exit 0 = clean
```

Always mount with `-s`: the code has no locks, so FUSE must run one request at a time.

## Testing and demo

| Command | What it does |
| --- | --- |
| `make test` | builds and runs the 7 unit-test programs (about 400 checks, AddressSanitizer on) |
| `./test.sh` | full run: build, unit tests, a real workload on a mounted disk, remount, fsck (26 checks) |
| `./demo.sh` | presentation demo in 12 steps, pausing for Enter between them |
| `make test-file`, `test-trunc`, `test-rm`, `test-rename`, `test-fsck` | one test program on a fresh image |

## Disk layout

4096 blocks of 4096 bytes:

| Blocks | Contents |
| --- | --- |
| 0 | superblock (magic `0x4D594653` "MYFS", sizes, region positions) |
| 1 | inode bitmap (512 inodes) |
| 2 | data bitmap (4096 blocks) |
| 3 – 18 | inode table: 512 inodes of 128 bytes |
| 19 – 4095 | data: file contents, directory entries, indirect blocks |

- Inode 0 is reserved, root is inode 1. Block 0 and inode 0 are never allocated, so 0 means "none".
- Each inode has 12 direct block pointers and 1 indirect block (1024 more pointers):
  the largest file is (12 + 1024) × 4096 = 4,243,456 bytes.
- A directory is an array of 32-byte entries: 4-byte inode number + 28-byte name (27 characters max).
  Every directory starts with `.` and `..`. A removed entry becomes a free slot (inode number 0).

## Source files

| File | Contents |
| --- | --- |
| `myfs.h` | layout constants and the on-disk structs (superblock, inode, directory entry) |
| `fs.h` | the core API |
| `fs.c` | block I/O, bitmaps, inodes, allocation, directories, path lookup, mkdir, create, block map, read, write, truncate |
| `rm.c` | removing directory entries, unlink, rmdir |
| `ops.c` | rename, free-space counts |
| `main.c` | FUSE callbacks and `main` |
| `mkfs.c` | formats an image |
| `fsck.c` | read-only consistency checker |
| `test_*.c` | unit tests, one program per layer |
| `test.sh`, `demo.sh` | end-to-end test and demo scripts |

Every core function returns 0 (or a result such as an inode number) on success and a negative
`errno` on failure, like the Linux kernel. The core never includes FUSE headers, so `mkfs`, `fsck`
and the tests use it directly.

## Limitations

- No journal: write ordering is the only crash protection, and recovery needs `fsck` (which reports but does not repair).
- Single-threaded: mount with `-s`.
- Replacing an existing file with `rename` is not atomic.
- Files up to about 4 MB; names up to 27 characters; no hard or symbolic links.
- Unlinking a file that is still open frees it immediately (FUSE `hard_remove`).
- No block cache: every access goes to the image.
