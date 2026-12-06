// Day 6: tests the indirect block (through fs_bmap/fs_write_file) and fs_truncate without FUSE.
// Needs in fs.c: fs_bmap with indirect support, the new size limit in fs_write_file, and
//   int fs_truncate(uint32_t inum, uint64_t new_size);
// Usage: test_trunc <fresh myfs image>   (or: make test-trunc)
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

#define BS        ((long)BLOCK_SIZE)
#define MAX_BYTES ((long)MAX_FILE_BLOCKS * BS)    // 1036 blocks = 4,243,456 bytes
#define NBIG      40                              // 12 direct + 28 through the indirect block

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
    static unsigned char big[NBIG * BLOCK_SIZE], out[NBIG * BLOCK_SIZE];
    for (long i = 0; i < NBIG * BS; i++) big[i] = pattern(i);
    struct inode in;
    int before;

    CHECK_EQ(fs_mount(img), 0);
    int base = used_blocks();

    puts("indirect block");
    CHECK_EQ(fs_create(ROOT_INUM, "f", 0644, 0, 0), 2);
    CHECK_EQ(fs_write_file(2, "x", 1, NDIRECT * BS), 1);   // first byte past the direct blocks
    CHECK_EQ(used_blocks(), base + 2);                     // the data block + the indirect block
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.indirect != 0, 1);
    CHECK_EQ(in.direct[0], 0);
    CHECK_EQ(in.size, NDIRECT * BS + 1);
    CHECK_EQ(fs_bmap(&in, NDIRECT, 0) != 0, 1);
    CHECK_EQ(fs_bmap(&in, NDIRECT, 0) != (long)in.indirect, 1);  // data block, not the pointer block
    CHECK_EQ(fs_bmap(&in, NDIRECT + 1, 0), 0);
    CHECK_EQ(fs_bmap(&in, MAX_FILE_BLOCKS - 1, 0), 0);
    CHECK_EQ(fs_bmap(&in, MAX_FILE_BLOCKS, 0), -EFBIG);
    CHECK_EQ(used_blocks(), base + 2);                     // alloc=0 never allocates
    CHECK_EQ(fs_read_file(2, out, 1, NDIRECT * BS), 1);
    CHECK_EQ(out[0], 'x');
    memset(out, 0xEE, 10);
    CHECK_EQ(fs_read_file(2, out, 10, 0), 10);
    CHECK_EQ(all_zero(out, 10), 1);

    puts("file across direct and indirect blocks");
    CHECK_EQ(fs_create(ROOT_INUM, "g", 0644, 0, 0), 3);
    CHECK_EQ(fs_write_file(3, big, NBIG * BS, 0), NBIG * BS);
    CHECK_EQ(used_blocks(), base + 2 + NBIG + 1);
    memset(out, 0, sizeof out);
    CHECK_EQ(fs_read_file(3, out, NBIG * BS, 0), NBIG * BS);
    CHECK_EQ(memcmp(out, big, NBIG * BS), 0);
    CHECK_EQ(fs_read_file(3, out, 100, NDIRECT * BS - 50), 100);  // read across the direct/indirect seam
    CHECK_EQ(matches_pattern(out, 100, NDIRECT * BS - 50), 1);

    puts("size limit");
    CHECK_EQ(fs_write_file(2, "y", 1, MAX_BYTES), -EFBIG);
    CHECK_EQ(fs_write_file(2, "y", 1, MAX_BYTES - 1), 1);  // the very last byte is fine
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.size, MAX_BYTES);
    CHECK_EQ(fs_bmap(&in, MAX_FILE_BLOCKS - 1, 0) != 0, 1);
    CHECK_EQ(used_blocks(), base + 2 + NBIG + 1 + 1);

    puts("truncate errors");
    CHECK_EQ(fs_truncate(ROOT_INUM, 0), -EISDIR);
    CHECK_EQ(fs_truncate(2, MAX_BYTES + 1), -EFBIG);

    puts("shrink into the direct blocks");
    before = used_blocks();
    CHECK_EQ(fs_truncate(3, 5000), 0);                     // keeps file blocks 0 and 1
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.size, 5000);
    CHECK_EQ(in.direct[1] != 0, 1);
    CHECK_EQ(in.direct[2], 0);
    CHECK_EQ(in.indirect, 0);                              // no indirect entries left -> block freed
    CHECK_EQ(used_blocks(), before - (NBIG - 2) - 1);
    CHECK_EQ(fs_read_file(3, out, NBIG * BS, 0), 5000);
    CHECK_EQ(matches_pattern(out, 5000, 0), 1);

    puts("grow after shrink reads zeros");
    before = used_blocks();
    CHECK_EQ(fs_truncate(3, 10000), 0);
    CHECK_EQ(used_blocks(), before);                       // growing only changes the size
    CHECK_EQ(fs_read_file(3, out, NBIG * BS, 0), 10000);
    CHECK_EQ(matches_pattern(out, 5000, 0), 1);
    CHECK_EQ(all_zero(out + 5000, 5000), 1);               // old bytes 5000..8191 must not come back

    puts("shrink inside the indirect range");
    CHECK_EQ(fs_write_file(3, big, NBIG * BS, 0), NBIG * BS);
    before = used_blocks();
    CHECK_EQ(fs_truncate(3, (NDIRECT + 2) * BS), 0);       // keeps file blocks 0..13
    CHECK_EQ(used_blocks(), before - (NBIG - NDIRECT - 2));
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.indirect != 0, 1);
    CHECK_EQ(fs_bmap(&in, NDIRECT + 1, 0) != 0, 1);
    CHECK_EQ(fs_bmap(&in, NDIRECT + 2, 0), 0);
    CHECK_EQ(fs_read_file(3, out, NBIG * BS, 0), (NDIRECT + 2) * BS);
    CHECK_EQ(memcmp(out, big, (NDIRECT + 2) * BS), 0);

    puts("shrink to exactly the direct blocks");
    before = used_blocks();
    CHECK_EQ(fs_truncate(3, NDIRECT * BS), 0);
    CHECK_EQ(used_blocks(), before - 3);                   // 2 data blocks + the indirect block
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.indirect, 0);
    CHECK_EQ(in.direct[NDIRECT - 1] != 0, 1);

    puts("truncate to zero");
    CHECK_EQ(fs_truncate(3, 0), 0);
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.size, 0);
    CHECK_EQ(in.direct[0], 0);
    CHECK_EQ(in.direct[NDIRECT - 1], 0);
    CHECK_EQ(fs_truncate(2, 0), 0);
    CHECK_EQ(fs_read_inode(2, &in), 0);
    CHECK_EQ(in.indirect, 0);
    CHECK_EQ(used_blocks(), base);                         // every block is back
    CHECK_EQ(fs_truncate(3, 0), 0);                        // same size is a no-op

    puts("sparse truncate");
    CHECK_EQ(fs_truncate(3, 100000), 0);
    CHECK_EQ(used_blocks(), base);
    memset(out, 0xEE, 100);
    CHECK_EQ(fs_read_file(3, out, 100, 99000), 100);
    CHECK_EQ(all_zero(out, 100), 1);
    CHECK_EQ(fs_truncate(3, 0), 0);

    puts("persistence");
    CHECK_EQ(fs_write_file(3, big, NBIG * BS, 0), NBIG * BS);
    CHECK_EQ(fs_truncate(3, 20 * BS + 7), 0);
    CHECK_EQ(fs_close(), 0);
    CHECK_EQ(fs_mount(img), 0);
    CHECK_EQ(fs_read_file(3, out, NBIG * BS, 0), 20 * BS + 7);
    CHECK_EQ(memcmp(out, big, 20 * BS + 7), 0);
    CHECK_EQ(fs_truncate(3, 0), 0);
    CHECK_EQ(used_blocks(), base);

    puts("disk full at the indirect block");
    int last = 0, r;
    while ((r = fs_alloc_block()) > 0) last = r;
    CHECK_EQ(r, -ENOSPC);
    CHECK_EQ(fs_free_block(last), 0);                      // exactly one free block
    before = used_blocks();
    CHECK_EQ(fs_write_file(3, "z", 1, NDIRECT * BS), -ENOSPC);  // indirect fits, its data block doesn't
    CHECK_EQ(used_blocks(), before);                       // ...so the indirect block was given back
    CHECK_EQ(fs_read_inode(3, &in), 0);
    CHECK_EQ(in.indirect, 0);
    CHECK_EQ(in.size, 0);
    CHECK_EQ(fs_write_file(3, "z", 1, 0), 1);              // the free block still works as a direct one
    CHECK_EQ(fs_close(), 0);

    puts("ALL TRUNCATE TESTS PASSED");
    return 0;
}
