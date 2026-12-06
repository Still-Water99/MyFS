// Day 5: tests file create, block mapping, read and write without FUSE.
// Needs these in fs.c (see the Day 5 instructions):
//   int fs_create(uint32_t parent_inum, const char *name, uint32_t mode, uint32_t uid, uint32_t gid);
//   int fs_bmap(struct inode *inode, uint32_t file_block, int alloc);
//   int fs_read_file(uint32_t inum, void *buf, uint32_t size, uint64_t offset);
//   int fs_write_file(uint32_t inum, const void *buf, uint32_t size, uint64_t offset);
// Usage: test_file <fresh myfs image>   (or: make test-file)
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

#define MAX_DIRECT_BYTES (NDIRECT * BLOCK_SIZE)   // 49152 until Day 6 adds the indirect block

static unsigned char pattern(long i) { return (unsigned char)(i * 7 + 3); }

static int used_blocks(void)
{
    unsigned char bm[BLOCK_SIZE];
    if (fs_read(DATA_BITMAP_BLK, bm) != 0) return -1;
    int n = 0;
    for (uint32_t i = 0; i < TOTAL_BLOCKS; i++)
        n += fs_test_bit(bm, i) == 1;
    return n;
}

static int all_zero(const unsigned char *p, long n)
{
    for (long i = 0; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

static int matches_pattern(const unsigned char *p, long n, long start)
{
    for (long i = 0; i < n; i++)
        if (p[i] != pattern(start + i)) return 0;
    return 1;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fresh image>\n", argv[0]);
        return 1;
    }
    const char *img = argv[1];
    static unsigned char big[MAX_DIRECT_BYTES], out[MAX_DIRECT_BYTES];
    for (long i = 0; i < MAX_DIRECT_BYTES; i++) big[i] = pattern(i);
    struct inode in;

    CHECK_EQ(fs_mount(img), 0);

    puts("create");
    int blocks_before = used_blocks();
    CHECK_EQ(fs_create(ROOT_INUM, "f", 0644, 1000, 1000), 2);
    CHECK_EQ(fs_path_lookup("/f"), 2);
    CHECK_EQ(used_blocks(), blocks_before);              // an empty file owns no blocks
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(S_ISREG(in.mode), 1);
    CHECK_EQ(in.mode & 07777, 0644);
    CHECK_EQ(in.nlink, 1);
    CHECK_EQ(in.size, 0);
    CHECK_EQ(in.uid, 1000);
    CHECK_EQ(fs_read_inode(ROOT_INUM, &in), 0);
    CHECK_EQ(in.nlink, 2);                               // files have no "..", root's count stays
    CHECK_EQ(fs_create(ROOT_INUM, "f", 0644, 0, 0), -EEXIST);
    CHECK_EQ(fs_create(ROOT_INUM, "abcdefghijklmnopqrstuvwxyz12", 0644, 0, 0), -ENAMETOOLONG);
    CHECK_EQ(fs_create(2, "x", 0644, 0, 0), -ENOTDIR);   // a file can't hold entries

    puts("small read and write");
    CHECK_EQ(fs_read_file(2, out, 100, 0), 0);           // empty file reads nothing
    CHECK_EQ(fs_write_file(2, "hello", 5, 0), 5);
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.size, 5);
    CHECK_EQ(fs_read_file(2, out, 100, 0), 5);           // asking for more than exists
    CHECK_EQ(memcmp(out, "hello", 5), 0);
    CHECK_EQ(fs_read_file(2, out, 100, 5), 0);           // at end of file
    CHECK_EQ(fs_read_file(2, out, 100, 999), 0);         // past end of file
    CHECK_EQ(fs_read_file(2, out, 2, 2), 2);
    CHECK_EQ(memcmp(out, "ll", 2), 0);
    CHECK_EQ(fs_write_file(2, "J", 1, 0), 1);            // overwrite inside the file
    CHECK_EQ(fs_read_file(2, out, 100, 0), 5);
    CHECK_EQ(memcmp(out, "Jello", 5), 0);
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.size, 5);                                // overwrite doesn't grow it

    puts("write across block boundaries");
    CHECK_EQ(fs_write_file(2, big, 10000, 4000), 10000); // touches file blocks 0..3
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.size, 14000);
    CHECK_EQ(in.direct[3] != 0, 1);
    CHECK_EQ(in.direct[4], 0);
    CHECK_EQ(fs_read_file(2, out, 20000, 0), 14000);
    CHECK_EQ(memcmp(out, "Jello", 5), 0);                // old bytes kept (read-modify-write)
    CHECK_EQ(all_zero(out + 5, 3995), 1);                // never-written gap reads as zeros
    CHECK_EQ(matches_pattern(out + 4000, 10000, 0), 1);
    CHECK_EQ(fs_bmap(&in, 0, 0), in.direct[0]);
    CHECK_EQ(fs_bmap(&in, 5, 0), 0);                     // hole, and alloc=0 must not allocate

    puts("sparse file");
    CHECK_EQ(fs_create(ROOT_INUM, "s", 0644, 0, 0), 3);
    blocks_before = used_blocks();
    CHECK_EQ(fs_write_file(3, "x", 1, 40000), 1);        // only file block 9 exists
    CHECK_EQ(used_blocks(), blocks_before + 1);
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.size, 40001);
    CHECK_EQ(in.direct[0], 0);
    CHECK_EQ(in.direct[9] != 0, 1);
    memset(out, 0xEE, 10);
    CHECK_EQ(fs_read_file(3, out, 10, 0), 10);           // reading a hole gives zeros
    CHECK_EQ(all_zero(out, 10), 1);
    CHECK_EQ(fs_read_file(3, out, 10, 40000), 1);
    CHECK_EQ(out[0], 'x');

    puts("last direct byte");                            // the real size limit is tested in test_trunc.c
    CHECK_EQ(fs_write_file(3, "y", 1, MAX_DIRECT_BYTES - 1), 1);
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.size, MAX_DIRECT_BYTES);
    CHECK_EQ(fs_create(ROOT_INUM, "big", 0644, 0, 0), 4);
    CHECK_EQ(fs_write_file(4, big, MAX_DIRECT_BYTES, 0), MAX_DIRECT_BYTES);
    memset(out, 0, sizeof out);
    CHECK_EQ(fs_read_file(4, out, MAX_DIRECT_BYTES, 0), MAX_DIRECT_BYTES);
    CHECK_EQ(memcmp(out, big, MAX_DIRECT_BYTES), 0);

    puts("directories are not files");
    CHECK_EQ(fs_read_file(ROOT_INUM, out, 10, 0), -EISDIR);
    CHECK_EQ(fs_write_file(ROOT_INUM, "z", 1, 0), -EISDIR);

    puts("persistence");
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_read_file(2, out, 20000, 0), 14000);
    CHECK_EQ(matches_pattern(out + 4000, 10000, 0), 1);
    CHECK_EQ(fs_read_file(4, out, MAX_DIRECT_BYTES, 0), MAX_DIRECT_BYTES);
    CHECK_EQ(memcmp(out, big, MAX_DIRECT_BYTES), 0);

    puts("disk full");
    int last = 0, r;
    while ((r = fs_alloc_block()) > 0) last = r;         // use up every free block
    CHECK_EQ(r, -ENOSPC);
    CHECK_EQ(fs_create(ROOT_INUM, "n", 0644, 0, 0), 5);  // create needs an inode, not a block
    CHECK_EQ(fs_write_file(5, "q", 1, 0), -ENOSPC);
    CHECK_EQ(fs_read_inode(5, &in), 0);
    CHECK_EQ(in.size, 0);                                // failed write didn't change the size
    CHECK_EQ(fs_free_block(last), 0);                    // exactly one block free now
    CHECK_EQ(fs_create(ROOT_INUM, "p", 0644, 0, 0), 6);
    CHECK_EQ(fs_write_file(6, big, 2 * BLOCK_SIZE, 0), BLOCK_SIZE);  // partial write
    CHECK_EQ(fs_read_inode(6, &in), 0);
    CHECK_EQ(in.size, BLOCK_SIZE);
    CHECK_EQ(fs_read_file(6, out, 2 * BLOCK_SIZE, 0), BLOCK_SIZE);
    CHECK_EQ(memcmp(out, big, BLOCK_SIZE), 0);
    CHECK_EQ(fs_close(), 0);

    puts("ALL FILE TESTS PASSED");
    return 0;
}
