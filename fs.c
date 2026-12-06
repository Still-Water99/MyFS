#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include "fs.h"
#include <limits.h>
#include <stdio.h>
#include <time.h>

static int fs_fd = -1;  // file descriptor for the filesystem image

int fs_open(const char* path){
    if(fs_fd != -1){
        errno = EBUSY;  // filesystem already open
        return -errno;
    }
    fs_fd = open(path, O_RDWR);
    if(fs_fd == -1){
        return -errno;  // open failed, errno is set by open()
    }
    return 0;  // success
}

int fs_close(void){
    if(fs_fd == -1){
        errno = EBADF;  // filesystem not open
        return -errno;
    }
    if(fsync(fs_fd)==-1){ // flush any pending writes
        return -errno;  // fsync failed, errno is set by fsync()
    }  
    if(close(fs_fd) == -1){
        fs_fd = -1;  // reset file descriptor even if close fails
        return -errno;  // close failed, errno is set by close()
    }
    fs_fd = -1;  // reset file descriptor
    return 0;  // success
}

int fs_read(uint32_t block_num, void* buffer){
    if(fs_fd == -1){
        errno = EBADF;  // filesystem not open
        return -errno;
    }
    if(block_num >= TOTAL_BLOCKS){
        errno = EINVAL;  // invalid block number
        return -errno;
    }
    off_t offset =((off_t)block_num) * BLOCK_SIZE;

    ssize_t x = pread(fs_fd, buffer, BLOCK_SIZE, offset);
    if(x == -1){
        return -errno;  // read failed, errno is set by pread()
    }
    if(x != BLOCK_SIZE){
        errno = EIO;  // short read
        return -errno;
    }
    return 0;  // success
}

int fs_write(uint32_t block_num, const void* buffer){
    if(fs_fd == -1){
        errno = EBADF;  // filesystem not open
        return -errno;
    }
    if(block_num >= TOTAL_BLOCKS){
        errno = EINVAL;  // invalid block number
        return -errno;
    }
    off_t offset =((off_t)block_num) * BLOCK_SIZE;

    ssize_t x = pwrite(fs_fd, buffer, BLOCK_SIZE, offset);
    if(x == -1){
        return -errno;  // write failed, errno is set by pwrite()
    }
    if(x != BLOCK_SIZE){
        errno = EIO;  // short write
        return -errno;
    }
    return 0;  // success
}

int fs_set_bit(unsigned char* bitmap, uint32_t index){
    if(bitmap == NULL){
        errno = EINVAL;  // invalid bitmap pointer
        return -errno;
    }
    if(index >= BLOCK_SIZE * 8){
        errno = EINVAL;  // index out of bounds
        return -errno;
    }
    bitmap[index / 8] |= (1 << (index % 8));
    return 0;
}

int fs_clear_bit(unsigned char* bitmap, uint32_t index){
    if(bitmap == NULL){
        errno = EINVAL;  // invalid bitmap pointer
        return -errno;
    }
    if(index >= BLOCK_SIZE * 8){
        errno = EINVAL;  // index out of bounds
        return -errno;
    }
    bitmap[index / 8] &= ~(1 << (index % 8));
    return 0;
}

int fs_test_bit(const unsigned char* bitmap, uint32_t index){
    if(bitmap == NULL){
        errno = EINVAL;  // invalid bitmap pointer
        return -errno;
    }
    if(index >= BLOCK_SIZE * 8){
        errno = EINVAL;  // index out of bounds
        return -errno;
    }
    return (bitmap[index / 8] & (1 << (index % 8))) != 0;
}

int fs_write_inode(uint32_t inum, const struct inode* inode){
    if(inode == NULL){
        errno = EINVAL;  // invalid inode pointer
        return -errno;
    }
    if(inum >= INODE_COUNT || inum == 0){
        errno = EINVAL;  // invalid inode number
        return -errno;
    }
    uint32_t block_num = INODE_TABLE_BLK + (inum / INODES_PER_BLOCK);
    uint32_t offset_in_block = (inum % INODES_PER_BLOCK) * INODE_SIZE;

    unsigned char block[BLOCK_SIZE];
    int x = fs_read(block_num, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }

    memcpy(block + offset_in_block, inode, sizeof(struct inode));

    x = fs_write(block_num, block);
    if(x != 0){
        return x;  // propagate error from fs_write
    }

    return 0;  // success
}

int fs_read_inode(uint32_t inum, struct inode* inode){
    if(inode == NULL){
        errno = EINVAL;  // invalid inode pointer
        return -errno;
    }
    if(inum >= INODE_COUNT || inum == 0){
        errno = EINVAL;  // invalid inode number
        return -errno;
    }
    uint32_t block_num = INODE_TABLE_BLK + (inum / INODES_PER_BLOCK);
    uint32_t offset_in_block = (inum % INODES_PER_BLOCK) * INODE_SIZE;

    unsigned char block[BLOCK_SIZE];
    int x = fs_read(block_num, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }

    memcpy(inode, block + offset_in_block, sizeof(struct inode));

    return 0;  // success
}

int fs_mount(const char* path){
    int x = fs_open(path);
    if(x != 0){
        return x;  // propagate error from fs_open
    }
    struct superblock sb;
    unsigned char block[BLOCK_SIZE];
    x = fs_read(SUPER_BLOCK, block);
    memcpy(&sb, block, sizeof(sb));
    if(x != 0){
        fs_close();
        return x;  // propagate error from fs_read
    }
    if(sb.magic != MYFS_MAGIC || sb.block_size !=BLOCK_SIZE){
        fs_close();
        errno = EINVAL;  // invalid filesystem magic number and/or block size
        return -errno;
    }
    return 0;  // success
}

int fs_alloc_inode(void){
    unsigned char block[BLOCK_SIZE];
    int x = fs_read(INODE_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }
    
    for(uint32_t i = 1; i < INODE_COUNT; i++){  // start from 1 to skip reserved inode 0
        if(!fs_test_bit(block, i)){
            fs_set_bit(block, i);
            x = fs_write(INODE_BITMAP_BLK, block);
            if(x != 0){
                return x;  // propagate error from fs_write
            }
            return i;  // return allocated inode number
        }
    }
    errno = ENOSPC;  // no free inodes available
    return -errno;
}

int fs_free_inode(uint32_t inum){
    if(inum == 0 || inum == ROOT_INUM || inum >= INODE_COUNT){
        errno = EINVAL;  // invalid inode number
        return -errno;
    }
    unsigned char block[BLOCK_SIZE];
    int x = fs_read(INODE_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }
    
    if(!fs_test_bit(block, inum)){
        errno = EINVAL;  // inode is already free
        return -errno;
    }
    
    fs_clear_bit(block, inum);
    struct inode empty_inode = {0};  // create an empty inode structure
    x = fs_write_inode(inum, &empty_inode);
    if(x != 0){
        return x;  // propagate error from fs_write_inode
    }

    x = fs_write(INODE_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_write
    }
    
    return 0;  // success
}

int fs_alloc_block(void){
    unsigned char block[BLOCK_SIZE];
    int x = fs_read(DATA_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }
    
    for(uint32_t i = DATA_START_BLK; i < TOTAL_BLOCKS; i++){
        if(!fs_test_bit(block, i)){
            fs_set_bit(block, i);
            x = fs_write(DATA_BITMAP_BLK, block);
            if(x != 0){
                return x;  // propagate error from fs_write
            }
            unsigned char zero_block[BLOCK_SIZE] = {0};  // create a zeroed block
            x = fs_write(i, zero_block);
            if(x != 0){
                return x;  // propagate error from fs_write
            }
            return i;  // return allocated block number
        }
    }
    errno = ENOSPC;  // no free blocks available
    return -errno;
}

int fs_free_block(uint32_t block_num){
    if(block_num < DATA_START_BLK || block_num >= TOTAL_BLOCKS){
        errno = EINVAL;  // invalid block number
        return -errno;
    }
    unsigned char block[BLOCK_SIZE];
    int x = fs_read(DATA_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_read
    }
    
    if(!fs_test_bit(block, block_num)){
        errno = EINVAL;  // block is already free
        return -errno;
    }
    
    fs_clear_bit(block, block_num);
    x = fs_write(DATA_BITMAP_BLK, block);
    if(x != 0){
        return x;  // propagate error from fs_write
    }
    
    return 0;  // success
}

int fs_dir_iterate(uint32_t dir_inum, int (*callback)(uint32_t inum, const struct dirent_disk*, void* ctx), void* ctx){
    struct inode dir_inode;
    int x = fs_read_inode(dir_inum, &dir_inode);
    if(x != 0){
        return x;  // propagate error from fs_read_inode
    }
    
    if(!S_ISDIR(dir_inode.mode)){
        errno = ENOTDIR;  // not a directory
        return -errno;
    }

    uint32_t total_entries = dir_inode.size / sizeof(struct dirent_disk);
    if(total_entries > NDIRECT * DIRENTS_PER_BLOCK){
        total_entries = NDIRECT * DIRENTS_PER_BLOCK;  // limit to max entries per block
    }
    uint32_t prev_block_index = -1;
    unsigned char block[BLOCK_SIZE];
    for(uint32_t i = 0; i < total_entries; i++){
        uint32_t block_index = i / DIRENTS_PER_BLOCK;
        uint32_t position_in_block = i % DIRENTS_PER_BLOCK;
        if(dir_inode.direct[block_index] == 0){
            return -EIO;  // directory entry points to unallocated block
        }
        if(block_index != prev_block_index){
            prev_block_index = block_index;
            x = fs_read(dir_inode.direct[block_index], block);
        }
        if(x != 0){
            return x;  // propagate error from fs_read
        }
        struct dirent_disk* dirent = (struct dirent_disk*)(block + position_in_block * sizeof(struct dirent_disk));
        dirent->name[NAME_MAX_LEN] = '\0';  // ensure null-termination
        x = callback(i, dirent, ctx);
        if(x != 0){
            return x;  // propagate error from callback
        }
    }
    return 0;  // success
}

struct lookup_context {
    const char* target_name;
    uint32_t found_inum;
};

static int dir_lookup_callback(uint32_t slot, const struct dirent_disk* dirent, void* ctx){
    struct lookup_context *context = ctx;
    (void) slot;  // unused parameter
    if(dirent->inum == 0){
        return 0;  // skip empty slots
    }
    if(strcmp(dirent->name, context->target_name) == 0){
        context->found_inum = dirent->inum;
        return 1;  // stop iteration
    }
    return 0;  // continue iteration
}

int fs_dir_lookup(uint32_t dir_inum, const char* name){
    if(strlen(name) > NAME_MAX_LEN){
        errno = ENAMETOOLONG;  // name exceeds maximum length
        return -errno;
    }
    struct lookup_context ctx = {name, 0};
    int x = fs_dir_iterate(dir_inum, dir_lookup_callback, &ctx);
    if(x<0){
        return x;  // propagate error from fs_dir_iterate
    }
    if(ctx.found_inum == 0){
        errno = ENOENT;  // name not found
        return -errno;
    }
    return ctx.found_inum;  // return found inode number
}

int fs_path_lookup(const char* path){
    if(path == NULL || path[0] != '/'){
        errno = EINVAL;  // invalid path
        return -errno;
    }

    if(strlen(path) >= PATH_MAX){
        errno = ENAMETOOLONG;  // path exceeds maximum length
        return -errno;
    }
    char path_copy[PATH_MAX];
    strncpy(path_copy, path, PATH_MAX);
    if(strcmp(path, "/") == 0){
        return ROOT_INUM;  // root directory
    }
    char* token;
    char* rest = path_copy;
    uint32_t current_inum = ROOT_INUM;

    while((token = strtok_r(rest, "/", &rest))){
        int x = fs_dir_lookup(current_inum, token);
        if(x < 0){
            return x;  // propagate error from fs_dir_lookup
        }
        current_inum = x;  // update to the found inode number
    }

    return current_inum;  // return the final inode number
}

int fs_dir_add(uint32_t dir_inum, const char *name, uint32_t child_inum)
{
    size_t len = strlen(name);
    if (len == 0 || strchr(name, '/'))
        return -EINVAL;
    if (len > NAME_MAX_LEN)
        return -ENAMETOOLONG;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -EEXIST;

    struct inode dir;
    int x = fs_read_inode(dir_inum, &dir);
    if (x != 0)
        return x;
    if (!S_ISDIR(dir.mode))
        return -ENOTDIR;

    unsigned char block[BLOCK_SIZE];
    struct dirent_disk e;
    uint32_t used = dir.size / sizeof(struct dirent_disk);   // slots in use
    if (used > NDIRECT * DIRENTS_PER_BLOCK)
        return -EIO;                                         // corrupt size

    long hole = -1;                  // -1 = no hole found yet
    uint32_t loaded = UINT32_MAX;    // which block index is in `block`
    for (uint32_t i = 0; i < used; i++) {
        uint32_t b = i / DIRENTS_PER_BLOCK;
        if (b != loaded) {           // read each block once, not once per entry
            if (dir.direct[b] == 0)
                return -EIO;
            x = fs_read(dir.direct[b], block);
            if (x != 0)
                return x;
            loaded = b;
        }
        memcpy(&e, block + (i % DIRENTS_PER_BLOCK) * sizeof e, sizeof e);
        if (e.inum == 0) {
            if (hole < 0)
                hole = i;           
        } else if (strncmp(e.name, name, sizeof e.name) == 0) {
            return -EEXIST;
        }
    }

    uint32_t slot = (hole >= 0) ? (uint32_t)hole : used;
    uint32_t b = slot / DIRENTS_PER_BLOCK;
    if (b >= NDIRECT)
        return -ENOSPC;              
    uint32_t new_block = 0;
    if (dir.direct[b] == 0) {        // only happens when appending into a new block
        x = fs_alloc_block();
        if (x < 0)
            return x;
        new_block = (uint32_t)x;
        dir.direct[b] = new_block;   
    }

    x = fs_read(dir.direct[b], block);
    if (x != 0)
        goto fail;
    memset(&e, 0, sizeof e);
    e.inum = child_inum;
    snprintf(e.name, sizeof e.name, "%s", name);
    memcpy(block + (slot % DIRENTS_PER_BLOCK) * sizeof e, &e, sizeof e);
    x = fs_write(dir.direct[b], block);
    if (x != 0)
        goto fail;

    if (slot == used)                // appended -> directory got bigger
        dir.size += sizeof(struct dirent_disk);
    dir.mtime = dir.ctime = time(NULL);
    x = fs_write_inode(dir_inum, &dir);
    if (x != 0)
        goto fail;
    return 0;

fail:
    if (new_block != 0)
        fs_free_block(new_block);
    return x;
}

int fs_mkdir(uint32_t parent_inum, const char* name, uint32_t mode, uint32_t uid, uint32_t gid) {
    if (strlen(name) == 0 || strchr(name, '/')) {
        return -EINVAL;  // invalid name
    }
    if(strlen(name) > NAME_MAX_LEN) {
        return -ENAMETOOLONG;  // name too long
    }

    int x = fs_dir_lookup(parent_inum, name);
    if (x >= 0) {
        return -EEXIST;  // directory already exists
    } else if (x != -ENOENT) {
        return x;  // propagate other errors
    }

    x = fs_alloc_inode();
    if (x < 0) {
        return x;  // propagate error from fs_alloc_inode
    }
    uint32_t new_inum = (uint32_t)x;

    x = fs_alloc_block();
    if (x < 0) {
        fs_free_inode(new_inum);
        return x;  // propagate error from fs_alloc_block
    }
    uint32_t new_block = (uint32_t)x;

    char block[BLOCK_SIZE];
    memset(block, 0, BLOCK_SIZE);
    struct dirent_disk* dirent1 = (struct dirent_disk*)block;
    struct dirent_disk* dirent2 = (struct dirent_disk*)(block + sizeof(struct dirent_disk));

    dirent1->inum = new_inum;
    dirent2->inum = parent_inum;

    snprintf(dirent1->name, NAME_MAX_LEN + 1, ".");
    snprintf(dirent2->name, NAME_MAX_LEN + 1, "..");

    x = fs_write(new_block, block);
    if (x != 0) {
        fs_free_inode(new_inum);
        fs_free_block(new_block);
        return x;  // propagate error from fs_write
    }


    struct inode new_dir_inode;
    memset(&new_dir_inode, 0, sizeof(new_dir_inode));
    new_dir_inode.mode = S_IFDIR | (mode & 07777);  // set directory type and permissions
    new_dir_inode.nlink = 2;  // '.' and '..'
    new_dir_inode.size = 64;  // two entries of 32 bytes each
    new_dir_inode.direct[0] = new_block;
    new_dir_inode.atime = new_dir_inode.mtime = new_dir_inode.ctime = time(NULL);
    new_dir_inode.uid = uid;
    new_dir_inode.gid = gid;

    x = fs_write_inode(new_inum, &new_dir_inode);
    if (x != 0) {
        fs_free_block(new_block);
        fs_free_inode(new_inum);
        return x;  // propagate error from fs_write_inode
    }

    x = fs_dir_add(parent_inum, name, new_inum);
    if (x != 0) {
        fs_free_block(new_block);
        fs_free_inode(new_inum);
        return x;  // propagate error from fs_dir_add
    }

    struct inode parent_inode;
    x = fs_read_inode(parent_inum, &parent_inode);
    if (x != 0) {
        return x;  // propagate error from fs_read_inode
    }
    
    parent_inode.nlink++;  // increment link count for the parent directory
    parent_inode.mtime = parent_inode.ctime = time(NULL);
    
    x = fs_write_inode(parent_inum, &parent_inode);
    if (x != 0) {
        return x;  // propagate error from fs_write_inode
    }

    return new_inum;  // success, return the inode number of the new directory
}

int fs_create(uint32_t parent_inum, const char* name, uint32_t mode, uint32_t uid, uint32_t gid){
    if (strlen(name) == 0 || strchr(name, '/')) {
        return -EINVAL;  // invalid name
    }
    if(strlen(name) > NAME_MAX_LEN) {
        return -ENAMETOOLONG;  // name too long
    }

    int x = fs_dir_lookup(parent_inum, name);
    if (x >= 0) {
        return -EEXIST;  // file already exists
    } else if (x != -ENOENT) {
        return x;  // propagate other errors
    }
    
    struct inode parent_inode;
    x = fs_read_inode(parent_inum, &parent_inode);
    if (x != 0) {
        return x;  // propagate error from fs_read_inode
    }
    if (!S_ISDIR(parent_inode.mode)) {
        return -ENOTDIR;  // parent is not a directory
    }

    x = fs_alloc_inode();
    if (x < 0) {
        return x;  // propagate error from fs_alloc_inode
    }
    uint32_t new_inum = (uint32_t)x;

    struct inode new_file_inode;
    memset(&new_file_inode, 0, sizeof(new_file_inode));
    new_file_inode.mode = S_IFREG | (mode & 07777);  // set regular file type and permissions
    new_file_inode.nlink = 1;  // one link for the new file
    new_file_inode.size = 0;   // empty file
    new_file_inode.atime = new_file_inode.mtime = new_file_inode.ctime = time(NULL);
    new_file_inode.uid = uid;
    new_file_inode.gid = gid;

    x = fs_write_inode(new_inum, &new_file_inode);
    if (x != 0) {
        fs_free_inode(new_inum);
        return x;  // propagate error from fs_write_inode
    }

    x = fs_dir_add(parent_inum, name, new_inum);
    if (x != 0) {
        fs_free_inode(new_inum);
        return x;  // propagate error from fs_dir_add
    }
    return new_inum;  // success, return the inode number of the new file
}

int fs_bmap(struct inode *inode, uint32_t file_block,int alloc){
    if(file_block >= MAX_FILE_BLOCKS){
        return -EFBIG;  // file block number exceeds direct blocks
    }
    if(file_block >= NDIRECT){
        int flag = 0;
        uint32_t idx = file_block - NDIRECT;
        if(inode->indirect == 0){
            if(alloc == 0){
                return 0;  // reading a hole is fine
            }
            int x = fs_alloc_block();
            if(x < 0){
                return x;  // propagate error from fs_alloc_block
            }
            inode->indirect = (uint32_t)x;
            flag = 1;
        }
        uint32_t ptrs[PTRS_PER_BLOCK];
        int x = fs_read(inode->indirect,ptrs);
        if(x!=0){
            if(flag){
                fs_free_block(inode->indirect);
                inode->indirect = 0;
            }
            return x;
        }
        if(ptrs[idx]!=0) return ptrs[idx];
        if(alloc == 0) return 0;
        x = fs_alloc_block();
        if(x<0){
            if(flag){
                fs_free_block(inode->indirect);
                inode->indirect = 0;                
            }
            return x;
        }
        ptrs[idx] = (uint32_t) x;
        x = fs_write(inode->indirect,ptrs);
        if(x!=0){
            if(flag){
                fs_free_block(inode->indirect);
                inode->indirect = 0;
            }
            fs_free_block(ptrs[idx]);
            return x;
        }
        return ptrs[idx];
    }
    if(inode->direct[file_block] == 0){
        if(alloc){
            int x = fs_alloc_block();
            if(x < 0){
                return x;  // propagate error from fs_alloc_block
            }
            inode->direct[file_block] = (uint32_t)x;
        } else {
            return 0; // reading a hole is fine
        }
    }
    return inode->direct[file_block];  // return the absolute block number
}

int fs_read_file(uint32_t inum, void *buf,uint32_t size, uint64_t offset){
    struct inode file_inode;
    int x = fs_read_inode(inum, &file_inode);
    if(x != 0){
        return x;  // propagate error from fs_read_inode
    }
    if(!S_ISREG(file_inode.mode)){
        return -EISDIR;  // not a regular file
    }
    if(offset >= file_inode.size){
        return 0;  // reading beyond EOF returns 0 bytes
    }
    if(offset + size > file_inode.size){
        size = file_inode.size - offset;  // adjust size to read only up to EOF
    }

    uint32_t bytes_read = 0;
    while(bytes_read < size){
        uint32_t file_block = (offset + bytes_read) / BLOCK_SIZE;
        uint32_t block_offset = (offset + bytes_read) % BLOCK_SIZE;
        uint32_t to_read = BLOCK_SIZE - block_offset;
        if(to_read > size - bytes_read){
            to_read = size - bytes_read;
        }

        int abs_block_num = fs_bmap(&file_inode, file_block, 0);
        if(abs_block_num < 0){
            return abs_block_num;  // propagate error from fs_bmap
        }
        if(abs_block_num == 0){
            memset((char*)buf + bytes_read, 0, to_read);  // reading a hole returns zeros
        } else {
            unsigned char block[BLOCK_SIZE];
            x = fs_read(abs_block_num, block);
            if(x != 0){
                return x;  // propagate error from fs_read
            }
            memcpy((char*)buf + bytes_read, block + block_offset, to_read);
        }
        bytes_read += to_read;
    }
    file_inode.atime = time(NULL);
    x = fs_write_inode(inum, &file_inode);
    if(x != 0){
        return x;  // propagate error from fs_write_inode
    }
    return bytes_read;  // return the number of bytes read
}

int fs_write_file(uint32_t inum, const void *buf, uint32_t size, uint64_t offset){
    struct inode file_inode;
    int x = fs_read_inode(inum, &file_inode);
    if(x != 0){
        return x;  // propagate error from fs_read_inode
    }
    if(!S_ISREG(file_inode.mode)){
        return -EISDIR;  // not a regular file
    }
    if((uint64_t)(offset + size) > MAX_FILE_BLOCKS * BLOCK_SIZE){
        return -EFBIG;  // writing beyond the maximum file size
    }

    uint32_t bytes_written = 0;
    int abs_block_num = 0;
    while(bytes_written < size){
        uint32_t file_block = (offset + bytes_written) / BLOCK_SIZE;
        uint32_t block_offset = (offset + bytes_written) % BLOCK_SIZE;
        uint32_t to_write = BLOCK_SIZE - block_offset;
        if(to_write > size - bytes_written){
            to_write = size - bytes_written;
        }

        abs_block_num = fs_bmap(&file_inode, file_block, 1);  // allocate if needed
        if(abs_block_num < 0){
            break;  // propagate error from fs_bmap
        }

        unsigned char block[BLOCK_SIZE];
        if(block_offset > 0 || to_write < BLOCK_SIZE){
            x = fs_read(abs_block_num, block);
            if(x != 0){
                abs_block_num = x;  // store the error code to return after the loop
                break;  // propagate error from fs_read
            }
        } else {
            memset(block, 0, BLOCK_SIZE);  // full block write, no need to read
        }

        memcpy(block + block_offset, (char*)buf + bytes_written, to_write);
        x = fs_write(abs_block_num, block);
        if(x != 0){
            abs_block_num = x;  // store the error code to return after the loop
            break;  // propagate error from fs_write
        }

        bytes_written += to_write;
    }

    if(bytes_written == 0 && abs_block_num < 0){
        return abs_block_num;  //disk full
    }

    if(offset + bytes_written > file_inode.size){
        file_inode.size = offset + bytes_written;  // update file size
    }
    file_inode.mtime = file_inode.ctime = time(NULL);
    x = fs_write_inode(inum, &file_inode);
    if(x != 0){
        return x;  // propagate error from fs_write_inode
    }
    return bytes_written;  // return the number of bytes written
}

int fs_truncate(uint32_t inum, uint64_t new_size){
    struct inode inode;
    int x = fs_read_inode(inum,&inode);
    if(x!=0){
        return x;
    }
    if(!S_ISREG(inode.mode)){
        return -EISDIR;
    }
    if(new_size > MAX_FILE_BLOCKS * BLOCK_SIZE){
        return -EFBIG;
    }
    if(new_size>=inode.size){
        inode.size = new_size;
        inode.mtime = inode.ctime = time(NULL);
        return fs_write_inode(inum,&inode); 
    }
    uint32_t keep = new_size / BLOCK_SIZE + 1 - (new_size%BLOCK_SIZE==0);
    while(keep < NDIRECT){
        if(inode.direct[keep]!=0){
            fs_free_block(inode.direct[keep]);
            inode.direct[keep] = 0;
        }
        keep++;
    }
    if(inode.indirect!=0){
        uint32_t ptrs[PTRS_PER_BLOCK];
        x = fs_read(inode.indirect,ptrs);
        if(x!=0){
            return x;
        }

        for(uint32_t j = keep-NDIRECT;j<PTRS_PER_BLOCK;j++){
            if(ptrs[j]!=0){
                fs_free_block(ptrs[j]);
                ptrs[j]=0;
            }
        }
        if(keep <= NDIRECT){
            fs_free_block(inode.indirect);
            inode.indirect = 0;
        }
        else{
            x=fs_write(inode.indirect,ptrs);
            if(x!=0){
                return x;
            }
        }
    }
    int block_num = fs_bmap(&inode,new_size/BLOCK_SIZE,0);
    if(block_num < 0){
        return block_num;
    }
    if(block_num>0 && new_size%BLOCK_SIZE!=0){
        char buf[BLOCK_SIZE];
        x = fs_read(block_num,buf);
        if(x!=0){
            return x;
        }
        memset(buf+new_size%BLOCK_SIZE,0,BLOCK_SIZE- (new_size%BLOCK_SIZE));
        x = fs_write(block_num,buf);
        if(x!=0){
            return x;
        }
    }
    inode.size = new_size;
    inode.ctime = inode.mtime = time(NULL);
    x = fs_write_inode(inum,&inode);
    if(x!=0) return x;

    return 0;
}