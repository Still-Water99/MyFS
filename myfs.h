// On-disk format for myfs. Everything here is exactly what sits in disk.img.
#ifndef MYFS_H
#define MYFS_H

#include <stdint.h>

#define MYFS_MAGIC        0x4D594653u   // "MYFS"
#define BLOCK_SIZE        4096
#define TOTAL_BLOCKS      4096          // 16 MB image
#define INODE_COUNT       512
#define INODE_SIZE        128
#define INODES_PER_BLOCK  (BLOCK_SIZE / INODE_SIZE)            // 32

// Block map: 0 super | 1 inode bitmap | 2 data bitmap | 3..18 inodes | 19.. data
#define SUPER_BLOCK       0
#define INODE_BITMAP_BLK  1
#define DATA_BITMAP_BLK   2
#define INODE_TABLE_BLK   3
#define INODE_TABLE_LEN   (INODE_COUNT / INODES_PER_BLOCK)    // 16
#define DATA_START_BLK    (INODE_TABLE_BLK + INODE_TABLE_LEN) // 19
#define DATA_BLOCKS       (TOTAL_BLOCKS - DATA_START_BLK)     // 4077

#define ROOT_INUM         1   // inode 0 is never used: 0 means "no inode"
#define NDIRECT           12
#define PTRS_PER_BLOCK    (BLOCK_SIZE / sizeof(uint32_t))     // 1024
#define MAX_FILE_BLOCKS   (NDIRECT + PTRS_PER_BLOCK)          // ~4 MB
#define NAME_MAX_LEN      27  // + NUL = 28 bytes

struct superblock {
    uint32_t magic;
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t inode_count;
    uint32_t inode_bitmap_blk;
    uint32_t data_bitmap_blk;
    uint32_t inode_table_blk;
    uint32_t data_start_blk;
    uint32_t root_inum;
};

struct inode {
    uint32_t mode;              // S_IFDIR/S_IFREG | permission bits; 0 = free
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
    uint64_t size;              // bytes
    int64_t  atime, mtime, ctime;
    uint32_t direct[NDIRECT];   // absolute block numbers; 0 = unallocated
    uint32_t indirect;          // block holding PTRS_PER_BLOCK more pointers
    uint8_t  pad[28];
};

struct dirent_disk {
    uint32_t inum;              // 0 = empty slot
    char     name[NAME_MAX_LEN + 1];
};

#define DIRENTS_PER_BLOCK (BLOCK_SIZE / sizeof(struct dirent_disk))   // 128

// If any of these fail, the on-disk layout silently breaks — so fail the build.
_Static_assert(sizeof(struct superblock) <= BLOCK_SIZE, "superblock fits in a block");
_Static_assert(sizeof(struct inode) == INODE_SIZE, "inode must be 128 bytes");
_Static_assert(sizeof(struct dirent_disk) == 32, "dirent must be 32 bytes");
_Static_assert(BLOCK_SIZE % sizeof(struct dirent_disk) == 0, "dirents tile a block");
_Static_assert(INODE_COUNT <= BLOCK_SIZE * 8, "inode bitmap fits in one block");
_Static_assert(TOTAL_BLOCKS <= BLOCK_SIZE * 8, "data bitmap fits in one block");

#endif
