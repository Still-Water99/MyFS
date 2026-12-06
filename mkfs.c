#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <errno.h>
#include "fs.h"

int main(int argc, char* argv[]){
    if(argc != 2){
        fprintf(stderr, "Usage: %s <filesystem_image>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char* fs_image = argv[1];
    int fd = open(fs_image, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if(fd == -1){
        fprintf(stderr, "open %s: %s\n", fs_image, strerror(errno));
        return EXIT_FAILURE;
    }
    if(ftruncate(fd, TOTAL_BLOCKS * BLOCK_SIZE) == -1){  // Set the file size to 16 MB
        perror("ftruncate");
        close(fd);
        return EXIT_FAILURE;
    }
    if(close(fd) == -1){
        perror("close");
        return EXIT_FAILURE;
    }
    int x = fs_open(fs_image);
    if(x != 0){
        fprintf(stderr, "fs_open %s: %s\n", fs_image, strerror(-x));
        return EXIT_FAILURE;
    }

    unsigned char block[BLOCK_SIZE];
    memset(block, 0, BLOCK_SIZE);

    //superblock
    struct superblock sb = {0};
    sb.magic = MYFS_MAGIC;
    sb.block_size = BLOCK_SIZE;
    sb.total_blocks = TOTAL_BLOCKS;
    sb.inode_count = INODE_COUNT;
    sb.inode_bitmap_blk = INODE_BITMAP_BLK;
    sb.data_bitmap_blk = DATA_BITMAP_BLK;
    sb.inode_table_blk = INODE_TABLE_BLK;
    sb.data_start_blk = DATA_START_BLK;
    sb.root_inum = ROOT_INUM;
    memcpy(block, &sb, sizeof(sb));

    x = fs_write(SUPER_BLOCK, block);
    if(x != 0){
        fprintf(stderr, "fs_write superblock: %s\n", strerror(-x));
        fs_close();
        return EXIT_FAILURE;
    }
    

    memset(block, 0, BLOCK_SIZE);
    fs_set_bit(block, ROOT_INUM);  // mark root inode as used
    fs_set_bit(block, 0);         // mark inode 0 as used (reserved)

    x = fs_write(INODE_BITMAP_BLK, block);
    if(x != 0){
        fprintf(stderr, "fs_write inode bitmap: %s\n", strerror(-x));
        return EXIT_FAILURE;
    }

    memset(block, 0, BLOCK_SIZE);
    for(uint32_t i = 0; i <= DATA_START_BLK; i++){
        fs_set_bit(block, i);  // mark blocks before data_start_blk as used
    }
    x = fs_write(DATA_BITMAP_BLK, block);
    if(x != 0){
        fprintf(stderr, "fs_write data bitmap: %s\n", strerror(-x));
        return EXIT_FAILURE;
    }

    struct inode root_inode = {0};
    root_inode.mode = S_IFDIR | 0755;  // directory with rwxr-xr-x permissions
    root_inode.nlink = 2;              // "." and ".."
    root_inode.uid = getuid();
    root_inode.gid = getgid();
    root_inode.size = 2*sizeof(struct dirent_disk);  // two entries: "." and ".."        
    root_inode.atime = root_inode.mtime = root_inode.ctime = time(NULL);
    root_inode.direct[0] = DATA_START_BLK;          // first data block for root directory

    x = fs_write_inode(ROOT_INUM, &root_inode);
    if(x != 0){
        fprintf(stderr, "fs_write_inode root inode: %s\n", strerror(-x));
        return EXIT_FAILURE;
    }

    memset(block, 0, BLOCK_SIZE);
    struct dirent_disk* dirent1 = (struct dirent_disk*)block;
    struct dirent_disk* dirent2 = (struct dirent_disk*)(block + sizeof(struct dirent_disk));

    dirent1->inum = ROOT_INUM;
    dirent2->inum = ROOT_INUM;
    snprintf(dirent1->name, NAME_MAX_LEN + 1, ".");
    snprintf(dirent2->name, NAME_MAX_LEN + 1, "..");


    x = fs_write(DATA_START_BLK, block);
    if(x != 0){
        fprintf(stderr, "fs_write root directory block: %s\n", strerror(-x));
        return EXIT_FAILURE;
    }

    // Step 8: fsync + close, and only report success once the data is on disk.
    x = fs_close();
    if(x != 0){
        fprintf(stderr, "fs_close: %s\n", strerror(-x));
        return EXIT_FAILURE;
    }

    printf("myfs: %d blocks x %d B = %d MiB, %d inodes, data starts at block %d\n",
           TOTAL_BLOCKS, BLOCK_SIZE, TOTAL_BLOCKS * BLOCK_SIZE / (1024 * 1024),
           INODE_COUNT, DATA_START_BLK);
    printf("      root = inode %d, free: %d inodes, %d data blocks\n",
           ROOT_INUM, INODE_COUNT - 2, TOTAL_BLOCKS - (DATA_START_BLK + 1));
    return EXIT_SUCCESS;
}