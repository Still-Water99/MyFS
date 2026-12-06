// Day 7: tests fs_rename and the free counters (ops.c) without FUSE.
// Usage: test_rename <fresh myfs image>   (or: make test-rename)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "fs.h"

#define CHECK_EQ(expr, want) do {                                              \
        long got_ = (long)(expr), want_ = (long)(want);                        \
        if (got_ != want_) {                                                   \
            fflush(stdout);                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n  expected %ld, got %ld\n",       \
                    __FILE__, __LINE__, #expr, want_, got_);                   \
            exit(1);                                                           \
        }                                                                      \
        printf("  ok  %s == %ld\n", #expr, want_);                             \
    } while (0)

static long nlink(uint32_t inum)
{
    struct inode in;
    return fs_read_inode(inum, &in) == 0 ? (long)in.nlink : -1;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fresh image>\n", argv[0]);
        return 1;
    }
    const char *img = argv[1];
    char out[16];

    CHECK_EQ(fs_mount(img), 0);

    puts("free counters on a fresh image");
    CHECK_EQ(fs_free_blocks(), DATA_BLOCKS - 1);           // root's directory block is the only one used
    CHECK_EQ(fs_free_inodes(), INODE_COUNT - 2);           // inode 0 is reserved, inode 1 is root
    int fb = fs_free_blocks(), fi = fs_free_inodes();

    puts("rename in the same directory");
    int a = fs_create(ROOT_INUM, "a", 0644, 0, 0);
    CHECK_EQ(a > 0, 1);
    CHECK_EQ(fs_free_inodes(), fi - 1);
    CHECK_EQ(fs_write_file(a, "data", 4, 0), 4);
    CHECK_EQ(fs_rename(ROOT_INUM, "a", ROOT_INUM, "b"), 0);
    CHECK_EQ(fs_path_lookup("/a"), -ENOENT);
    CHECK_EQ(fs_path_lookup("/b"), a);                     // same inode, new name: nothing is copied
    CHECK_EQ(fs_read_file(a, out, 4, 0), 4);
    CHECK_EQ(memcmp(out, "data", 4), 0);
    CHECK_EQ(fs_rename(ROOT_INUM, "b", ROOT_INUM, "b"), 0);     // to itself: no-op
    CHECK_EQ(fs_path_lookup("/b"), a);

    puts("bad names");
    CHECK_EQ(fs_rename(ROOT_INUM, "nope", ROOT_INUM, "x"), -ENOENT);
    CHECK_EQ(fs_rename(ROOT_INUM, ".", ROOT_INUM, "x"), -EINVAL);
    CHECK_EQ(fs_rename(ROOT_INUM, "b", ROOT_INUM, ".."), -EINVAL);
    CHECK_EQ(fs_rename(ROOT_INUM, "b", ROOT_INUM, "abcdefghijklmnopqrstuvwxyz12"), -ENAMETOOLONG);
    CHECK_EQ(fs_path_lookup("/b"), a);                     // failed renames change nothing

    puts("move a file into a directory");
    int d = fs_mkdir(ROOT_INUM, "d", 0755, 0, 0);
    CHECK_EQ(d > 0, 1);
    CHECK_EQ(fs_rename(ROOT_INUM, "b", d, "b"), 0);
    CHECK_EQ(fs_path_lookup("/d/b"), a);
    CHECK_EQ(fs_path_lookup("/b"), -ENOENT);
    CHECK_EQ(nlink(ROOT_INUM), 3);                         // moving a file changes no link counts
    CHECK_EQ(nlink(d), 2);

    puts("replace an existing file");
    int c = fs_create(ROOT_INUM, "c", 0644, 0, 0);
    CHECK_EQ(fs_write_file(c, "new", 3, 0), 3);
    int old = fs_create(d, "old", 0644, 0, 0);
    CHECK_EQ(fs_write_file(old, "old!", 4, 0), 4);
    int fb2 = fs_free_blocks(), fi2 = fs_free_inodes();
    CHECK_EQ(fs_rename(ROOT_INUM, "c", d, "old"), 0);
    CHECK_EQ(fs_path_lookup("/d/old"), c);
    CHECK_EQ(fs_read_file(c, out, 10, 0), 3);
    CHECK_EQ(memcmp(out, "new", 3), 0);
    CHECK_EQ(fs_free_inodes(), fi2 + 1);                   // the replaced file was freed...
    CHECK_EQ(fs_free_blocks(), fb2 + 1);                   // ...with its data block

    puts("move a directory");
    int e = fs_mkdir(ROOT_INUM, "e", 0755, 0, 0);
    CHECK_EQ(nlink(ROOT_INUM), 4);
    CHECK_EQ(fs_rename(ROOT_INUM, "d", e, "d"), 0);
    CHECK_EQ(fs_path_lookup("/e/d/b"), a);                 // everything inside moved with it
    CHECK_EQ(fs_dir_lookup(d, ".."), e);                   // ".." follows the move
    CHECK_EQ(fs_path_lookup("/e/d/.."), e);
    CHECK_EQ(nlink(ROOT_INUM), 3);                         // root lost d's ".."
    CHECK_EQ(nlink(e), 3);                                 // e gained it

    puts("a directory can't move inside itself");
    CHECK_EQ(fs_rename(ROOT_INUM, "e", e, "x"), -EINVAL);
    CHECK_EQ(fs_rename(ROOT_INUM, "e", d, "x"), -EINVAL);  // grandchild, found by walking ".."
    CHECK_EQ(fs_path_lookup("/e"), e);

    puts("type mismatches");
    int f = fs_create(ROOT_INUM, "f", 0644, 0, 0);
    CHECK_EQ(fs_rename(ROOT_INUM, "f", ROOT_INUM, "e"), -EISDIR);
    CHECK_EQ(fs_rename(e, "d", ROOT_INUM, "f"), -ENOTDIR);
    CHECK_EQ(fs_path_lookup("/f"), f);

    puts("replace an empty directory, but not a full one");
    int y = fs_mkdir(ROOT_INUM, "y", 0755, 0, 0);
    CHECK_EQ(fs_rename(ROOT_INUM, "y", ROOT_INUM, "e"), -ENOTEMPTY);   // e still holds d
    CHECK_EQ(fs_path_lookup("/y"), y);
    CHECK_EQ(fs_mkdir(ROOT_INUM, "g", 0755, 0, 0) > 0, 1);
    CHECK_EQ(nlink(ROOT_INUM), 5);                         // e, y, g
    fi2 = fs_free_inodes();
    CHECK_EQ(fs_rename(e, "d", ROOT_INUM, "g"), 0);        // d replaces the empty g
    CHECK_EQ(fs_path_lookup("/g"), d);
    CHECK_EQ(fs_path_lookup("/g/b"), a);
    CHECK_EQ(fs_dir_lookup(d, ".."), ROOT_INUM);
    CHECK_EQ(fs_free_inodes(), fi2 + 1);                   // old g is gone
    CHECK_EQ(nlink(ROOT_INUM), 5);                         // lost g, gained d
    CHECK_EQ(nlink(e), 2);

    puts("persistence");
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_path_lookup("/g/b"), a);
    CHECK_EQ(fs_path_lookup("/g/old"), c);
    CHECK_EQ(fs_path_lookup("/g/.."), ROOT_INUM);

    puts("clean up gives everything back");
    CHECK_EQ(fs_unlink(d, "b"), 0);
    CHECK_EQ(fs_unlink(d, "old"), 0);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "g"), 0);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "e"), 0);
    CHECK_EQ(fs_rmdir(ROOT_INUM, "y"), 0);
    CHECK_EQ(fs_unlink(ROOT_INUM, "f"), 0);
    CHECK_EQ(fs_free_inodes(), fi);
    CHECK_EQ(fs_free_blocks(), fb);
    CHECK_EQ(nlink(ROOT_INUM), 2);
    CHECK_EQ(fs_close(), 0);

    puts("ALL RENAME TESTS PASSED");
    return 0;
}
