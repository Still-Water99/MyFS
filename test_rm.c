// Day 6: tests rm.c (fs_dir_remove, fs_unlink, fs_rmdir) without FUSE. Needs fs_truncate.
// Usage: test_rm <fresh myfs image>   (or: make test-rm)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "fs.h"

#define CHECK_EQ(expr, want) do {                                              \
        long got_ = (long)(expr), want_ = (long)(want);                        \
        if (got_ != want_) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n  expected %ld, got %ld\n",       \
                    __FILE__, __LINE__, #expr, want_, got_);                   \
            exit(1);                                                           \
        }                                                                      \
        printf("  ok  %s == %ld\n", #expr, want_);                             \
    } while (0)

static int count_bits(uint32_t bitmap_blk)
{
    unsigned char bm[BLOCK_SIZE];
    if (fs_read(bitmap_blk, bm) != 0) return -1;
    int n = 0;
    for (uint32_t i = 0; i < BLOCK_SIZE * 8; i++)
        n += fs_test_bit(bm, i) == 1;
    return n;
}
#define used_blocks() count_bits(DATA_BITMAP_BLK)
#define used_inodes() count_bits(INODE_BITMAP_BLK)

static uint32_t root_size(void)
{
    struct inode in;
    return fs_read_inode(ROOT_INUM, &in) == 0 ? (uint32_t)in.size : 0;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fresh image>\n", argv[0]);
        return 1;
    }
    const char *img = argv[1];
    static unsigned char buf[15 * BLOCK_SIZE];
    struct inode in;

    CHECK_EQ(fs_mount(img), 0);
    int base_b = used_blocks(), base_i = used_inodes();

    puts("unlink a file");
    CHECK_EQ(fs_create(ROOT_INUM, "f", 0644, 0, 0), 2);
    CHECK_EQ(fs_write_file(2, buf, sizeof buf, 0), sizeof buf);  // 15 blocks: reaches the indirect block
    CHECK_EQ(used_blocks(), base_b + 16);
    CHECK_EQ(fs_unlink(ROOT_INUM, "f"), 0);
    CHECK_EQ(fs_path_lookup("/f"), -ENOENT);
    CHECK_EQ(used_blocks(), base_b);                       // data + indirect blocks freed
    CHECK_EQ(used_inodes(), base_i);
    CHECK_EQ(fs_unlink(ROOT_INUM, "f"), -ENOENT);
    CHECK_EQ(fs_create(ROOT_INUM, "f2", 0644, 0, 0), 2);   // the freed inode is reused

    puts("holes in a directory are reused");
    uint32_t s0 = root_size();
    CHECK_EQ(fs_create(ROOT_INUM, "a", 0644, 0, 0), 3);
    CHECK_EQ(fs_create(ROOT_INUM, "b", 0644, 0, 0), 4);
    CHECK_EQ(fs_create(ROOT_INUM, "c", 0644, 0, 0), 5);
    CHECK_EQ(root_size(), s0 + 96);
    CHECK_EQ(fs_unlink(ROOT_INUM, "b"), 0);
    CHECK_EQ(root_size(), s0 + 96);                        // removal leaves a hole, size stays
    CHECK_EQ(fs_create(ROOT_INUM, "e", 0644, 0, 0), 4);
    CHECK_EQ(root_size(), s0 + 96);                        // ...and the hole is filled
    CHECK_EQ(fs_path_lookup("/e"), 4);
    CHECK_EQ(fs_path_lookup("/c"), 5);
    CHECK_EQ(fs_path_lookup("/b"), -ENOENT);

    puts("wrong type and bad names");
    CHECK_EQ(fs_mkdir(ROOT_INUM, "d", 0755, 0, 0), 6);
    CHECK_EQ(fs_unlink(ROOT_INUM, "d"), -EISDIR);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "a"), -ENOTDIR);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "nope"), -ENOENT);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "."), -EINVAL);
    CHECK_EQ(fs_rmdir(ROOT_INUM, ".."), -EINVAL);
    CHECK_EQ(fs_unlink(2, "x"), -ENOTDIR);                 // parent is a file

    puts("rmdir");
    CHECK_EQ(fs_read_inode(ROOT_INUM, &in), 0);
    CHECK_EQ(in.nlink, 3);
    CHECK_EQ(fs_create(6, "x", 0644, 0, 0), 7);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "d"), -ENOTEMPTY);
    CHECK_EQ(fs_unlink(6, "x"), 0);
    int before_b = used_blocks(), before_i = used_inodes();
    CHECK_EQ(fs_rmdir(ROOT_INUM, "d"), 0);                 // only "." and ".." left -> empty
    CHECK_EQ(used_blocks(), before_b - 1);                 // its one directory block
    CHECK_EQ(used_inodes(), before_i - 1);
    CHECK_EQ(fs_path_lookup("/d"), -ENOENT);
    CHECK_EQ(fs_read_inode(ROOT_INUM, &in), 0);
    CHECK_EQ(in.nlink, 2);                                 // d's ".." no longer points at root

    puts("nested directories");
    CHECK_EQ(fs_mkdir(ROOT_INUM, "p", 0755, 0, 0), 6);
    CHECK_EQ(fs_mkdir(6, "q", 0755, 0, 0), 7);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "p"), -ENOTEMPTY);
    CHECK_EQ(fs_rmdir(6, "q"), 0);
    CHECK_EQ(fs_read_inode(6, &in), 0);
    CHECK_EQ(in.nlink, 2);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "p"), 0);

    puts("removing everything leaves nothing behind");
    CHECK_EQ(fs_unlink(ROOT_INUM, "f2"), 0);
    CHECK_EQ(fs_unlink(ROOT_INUM, "a"), 0);
    CHECK_EQ(fs_unlink(ROOT_INUM, "c"), 0);
    CHECK_EQ(fs_unlink(ROOT_INUM, "e"), 0);
    CHECK_EQ(used_blocks(), base_b);
    CHECK_EQ(used_inodes(), base_i);

    puts("persistence");
    CHECK_EQ(fs_create(ROOT_INUM, "z", 0644, 0, 0), 2);
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_path_lookup("/z"), 2);
    CHECK_EQ(fs_path_lookup("/e"), -ENOENT);
    CHECK_EQ(fs_unlink(ROOT_INUM, "z"), 0);
    CHECK_EQ(used_inodes(), base_i);
    CHECK_EQ(fs_close(), 0);

    puts("ALL REMOVE TESTS PASSED");
    return 0;
}
