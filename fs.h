#ifndef FS_H
#define FS_H

#include "myfs.h"

int fs_open(const char* path);
int fs_close(void);
int fs_read(uint32_t block_num, void* buffer);
int fs_write(uint32_t block_num, const void* buffer);
int fs_set_bit(unsigned char* bitmap, uint32_t index);
int fs_clear_bit(unsigned char* bitmap, uint32_t index);
int fs_test_bit(const unsigned char* bitmap, uint32_t index);
int fs_write_inode(uint32_t inum, const struct inode* inode);
int fs_read_inode(uint32_t inum, struct inode* inode);
int fs_mount(const char* path);
int fs_alloc_inode(void);
int fs_free_inode(uint32_t inum);
int fs_alloc_block(void);
int fs_free_block(uint32_t block_num);
int fs_dir_iterate(uint32_t dir_inum, int (*callback)(uint32_t slot, const struct dirent_disk*, void* ctx), void* ctx);
int fs_dir_lookup(uint32_t dir_inum, const char* name);
int fs_path_lookup(const char* path);
int fs_dir_add(uint32_t dir_inum, const char* name, uint32_t inum);
int fs_mkdir(uint32_t parent_inum, const char* name, uint32_t mode, uint32_t uid, uint32_t gid);
int fs_create(uint32_t parent_inum, const char* name, uint32_t mode, uint32_t uid, uint32_t gid);
int fs_bmap(struct inode *inode, uint32_t file_block, int alloc);
int fs_read_file(uint32_t inum, void *buf, uint32_t size, uint64_t offset);
int fs_write_file(uint32_t inum, const void *buf, uint32_t size, uint64_t offset);
int fs_truncate(uint32_t inum, uint64_t new_size);

// rm.c: removing entries, files and directories.
int fs_dir_remove(uint32_t dir_inum, const char *name);
int fs_unlink(uint32_t parent_inum, const char *name);
int fs_rmdir(uint32_t parent_inum, const char *name);

// ops.c: rename and free-space counts.
int fs_rename(uint32_t old_parent, const char *old_name, uint32_t new_parent, const char *new_name);
int fs_free_blocks(void);
int fs_free_inodes(void);

#endif  // FS_H