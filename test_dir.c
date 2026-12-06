// Day 4 Part B: tests the directory layer (lookup, path walk, dir_add, mkdir) without FUSE.
// Usage: test_dir <fresh myfs image>   (or just: make test)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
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

static int used_inodes(void)
{
    unsigned char bm[BLOCK_SIZE];
    if (fs_read(INODE_BITMAP_BLK, bm) != 0) return -1;
    int n = 0;
    for (uint32_t i = 0; i < INODE_COUNT; i++)
        n += fs_test_bit(bm, i) == 1;
    return n;
}

static int nlink_of(uint32_t inum)
{
    struct inode in;
    return fs_read_inode(inum, &in) == 0 ? (int)in.nlink : -1;
}

static long size_of(uint32_t inum)
{
    struct inode in;
    return fs_read_inode(inum, &in) == 0 ? (long)in.size : -1;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fresh image>\n", argv[0]);
        return 1;
    }
    const char *img = argv[1];
    const char *name27 = "abcdefghijklmnopqrstuvwxyz1";    // exactly NAME_MAX_LEN
    const char *name28 = "abcdefghijklmnopqrstuvwxyz12";
    struct inode in;
    char name[16];

    CHECK_EQ(fs_mount(img), 0);

    puts("lookup on a fresh disk");
    CHECK_EQ(fs_path_lookup("/"), ROOT_INUM);
    CHECK_EQ(fs_path_lookup("/a"), -ENOENT);
    CHECK_EQ(fs_path_lookup("a"), -EINVAL);                 // must be absolute
    CHECK_EQ(fs_path_lookup("/."), ROOT_INUM);              // on-disk "." works
    CHECK_EQ(fs_path_lookup("/.."), ROOT_INUM);             // root is its own parent

    puts("mkdir and nesting");
    CHECK_EQ(fs_mkdir(ROOT_INUM, "a", 0755, 1000, 1000), 2);
    CHECK_EQ(fs_path_lookup("/a"), 2);
    CHECK_EQ(nlink_of(ROOT_INUM), 3);                       // a's ".." links to root
    CHECK_EQ(size_of(ROOT_INUM), 3 * 32);
    CHECK_EQ(fs_mkdir(2, "b", 0700, 1000, 1000), 3);
    CHECK_EQ(fs_path_lookup("/a/b"), 3);
    CHECK_EQ(fs_path_lookup("/a/b/.."), 2);
    CHECK_EQ(fs_path_lookup("/a/."), 2);
    CHECK_EQ(fs_path_lookup("//a///b/"), 3);                // empty pieces are skipped
    CHECK_EQ(nlink_of(2), 3);
    CHECK_EQ(nlink_of(3), 2);

    CHECK_EQ(fs_read_inode(3, &in), 0);                     // new inode fields
    CHECK_EQ(S_ISDIR(in.mode), 1);
    CHECK_EQ(in.mode & 07777, 0700);
    CHECK_EQ(in.uid, 1000);
    CHECK_EQ(in.size, 64);
    CHECK_EQ(in.mtime != 0, 1);

    puts("errors leave nothing behind");
    int before = used_inodes();
    CHECK_EQ(fs_mkdir(ROOT_INUM, "a", 0755, 0, 0), -EEXIST);
    CHECK_EQ(fs_mkdir(ROOT_INUM, "a", 0755, 0, 0), -EEXIST);
    CHECK_EQ(fs_mkdir(ROOT_INUM, ".", 0755, 0, 0), -EEXIST);
    CHECK_EQ(fs_mkdir(ROOT_INUM, "", 0755, 0, 0), -EINVAL);
    CHECK_EQ(fs_mkdir(ROOT_INUM, "x/y", 0755, 0, 0), -EINVAL);
    CHECK_EQ(fs_mkdir(ROOT_INUM, name28, 0755, 0, 0), -ENAMETOOLONG);
    CHECK_EQ(fs_mkdir(999, "z", 0755, 0, 0), -EINVAL);     // no such inode number
    CHECK_EQ(used_inodes(), before);                        // no inode leaked
    CHECK_EQ(nlink_of(ROOT_INUM), 3);                       // no link count drift
    CHECK_EQ(fs_path_lookup("/nope/x"), -ENOENT);
    CHECK_EQ(fs_path_lookup("/abcdefghijklmnopqrstuvwxyz12"), -ENAMETOOLONG);

    puts("longest legal name");
    CHECK_EQ(fs_mkdir(ROOT_INUM, name27, 0755, 0, 0), 4);
    char p27[40];
    snprintf(p27, sizeof p27, "/%s", name27);
    CHECK_EQ(fs_path_lookup(p27), 4);

    puts("directory grows past one block");
    for (int i = 0; i < 130; i++) {                         // root: 4 entries + 130 = 134 > 128
        snprintf(name, sizeof name, "d%d", i);
        if (fs_mkdir(ROOT_INUM, name, 0755, 0, 0) != 5 + i) {
            fprintf(stderr, "FAIL: mkdir %s did not return inode %d\n", name, 5 + i);
            return 1;
        }
    }
    printf("  ok  130 mkdirs in root\n");
    CHECK_EQ(fs_read_inode(ROOT_INUM, &in), 0);
    CHECK_EQ(in.direct[1] != 0, 1);                         // second block allocated
    CHECK_EQ(in.size, 134 * 32);
    CHECK_EQ(in.nlink, 2 + 132);                            // a, name27, d0..d129
    CHECK_EQ(fs_path_lookup("/d0"), 5);
    CHECK_EQ(fs_path_lookup("/d123"), 128);                 // last entry of block 0
    CHECK_EQ(fs_path_lookup("/d124"), 129);                 // first entry of block 1
    CHECK_EQ(fs_path_lookup("/d129"), 134);

    puts("persistence");
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_path_lookup("/a/b"), 3);
    CHECK_EQ(fs_path_lookup("/d129"), 134);
    CHECK_EQ(nlink_of(ROOT_INUM), 134);
    CHECK_EQ(fs_close(), 0);

    puts("ALL DIR TESTS PASSED");
    return 0;
}
