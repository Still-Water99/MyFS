// Day 3 Part B: tests the block layer and allocators without FUSE.
// Usage: test_alloc <fresh myfs image> <random-bytes image>   (or just: make test)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "fs.h"

// Always evaluates expr (unlike assert, which vanishes under NDEBUG) and shows the actual value.
#define CHECK_EQ(expr, want) do {                                              \
        long got_ = (long)(expr), want_ = (long)(want);                        \
        if (got_ != want_) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n  expected %ld, got %ld\n",       \
                    __FILE__, __LINE__, #expr, want_, got_);                   \
            exit(1);                                                           \
        }                                                                      \
        printf("  ok  %s == %ld\n", #expr, want_);                             \
    } while (0)

static int all_zero(const unsigned char *b)
{
    for (int i = 0; i < BLOCK_SIZE; i++)
        if (b[i]) return 0;
    return 1;
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <fresh image> <junk image>\n", argv[0]);
        return 1;
    }
    const char *img = argv[1], *junk = argv[2];
    unsigned char buf[BLOCK_SIZE];

    puts("mount");
    CHECK_EQ(fs_mount(junk), -EINVAL);          // random bytes are not a myfs image
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_mount(img), -EBUSY);            // already open

    puts("inodes");
    CHECK_EQ(fs_alloc_inode(), 2);              // 0 reserved, 1 is root
    CHECK_EQ(fs_alloc_inode(), 3);
    CHECK_EQ(fs_free_inode(2), 0);
    CHECK_EQ(fs_alloc_inode(), 2);              // freed slot is reused first
    CHECK_EQ(fs_free_inode(ROOT_INUM), -EINVAL);
    CHECK_EQ(fs_free_inode(0), -EINVAL);
    CHECK_EQ(fs_free_inode(INODE_COUNT), -EINVAL);

    struct inode in = {0}, back;
    in.mode = 0100644; in.nlink = 1; in.size = 12345; in.direct[0] = 77; in.indirect = 88;
    CHECK_EQ(fs_write_inode(3, &in), 0);
    CHECK_EQ(fs_read_inode(3, &back), 0);
    CHECK_EQ(memcmp(&in, &back, sizeof in), 0); // round-trips exactly
    CHECK_EQ(fs_read_inode(2, &back), 0);       // neighbour in the same block untouched
    CHECK_EQ(back.mode, 0);
    CHECK_EQ(fs_read_inode(ROOT_INUM, &back), 0);
    CHECK_EQ(back.direct[0], DATA_START_BLK);   // root survived both writes
    CHECK_EQ(fs_free_inode(3), 0);
    CHECK_EQ(fs_read_inode(3, &back), 0);
    CHECK_EQ(back.mode, 0);                     // freed inode is zeroed on disk
    CHECK_EQ(fs_free_inode(3), -EINVAL);        // double free is refused

    puts("blocks");
    CHECK_EQ(fs_alloc_block(), DATA_START_BLK + 1);   // 19 belongs to root's directory
    memset(buf, 0xAB, sizeof buf);
    CHECK_EQ(fs_write(DATA_START_BLK + 1, buf), 0);   // dirty it, free it, get it back
    CHECK_EQ(fs_free_block(DATA_START_BLK + 1), 0);
    CHECK_EQ(fs_alloc_block(), DATA_START_BLK + 1);
    CHECK_EQ(fs_read(DATA_START_BLK + 1, buf), 0);
    CHECK_EQ(all_zero(buf), 1);                       // a new block never shows old data
    CHECK_EQ(fs_free_block(DATA_START_BLK - 1), -EINVAL);  // metadata is protected
    CHECK_EQ(fs_free_block(TOTAL_BLOCKS), -EINVAL);
    CHECK_EQ(fs_read(TOTAL_BLOCKS, buf), -EINVAL);

    puts("fill the disk");
    long n = 0;
    int r;
    while ((r = fs_alloc_block()) > 0) n++;
    CHECK_EQ(r, -ENOSPC);
    CHECK_EQ(n, DATA_BLOCKS - 2);               // minus root's block and the one we hold
    n = 0;
    while ((r = fs_alloc_inode()) > 0) n++;
    CHECK_EQ(r, -ENOSPC);
    CHECK_EQ(n, INODE_COUNT - 3);               // minus 0, root and inode 2

    puts("persistence");
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_alloc_block(), -ENOSPC);        // bitmap really reached the disk
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_close(), -EBADF);

    puts("ALL TESTS PASSED");
    return 0;
}
