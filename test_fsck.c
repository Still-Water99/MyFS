// Tests fsck: builds a small tree, breaks the image in one specific way, and checks that
// fsck reports exactly that kind of problem. Run from the project directory (needs ./mkfs, ./fsck).
// Usage: test_fsck <scratch image path>   (or: make test-fsck)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "fs.h"

static const char *img;
static int failed;

// Fresh image with: /d (inode 2), /d/f (inode 3, 15 blocks: uses the indirect block), /g (inode 4).
static void build(void)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "./mkfs '%s' >/dev/null", img);
    static unsigned char buf[15 * BLOCK_SIZE];
    if (system(cmd) != 0 || fs_mount(img) != 0 ||
        fs_mkdir(ROOT_INUM, "d", 0755, 0, 0) != 2 || fs_create(2, "f", 0644, 0, 0) != 3 ||
        fs_write_file(3, buf, sizeof buf, 0) != (int)sizeof buf ||
        fs_create(ROOT_INUM, "g", 0644, 0, 0) != 4 || fs_write_file(4, "hi", 2, 0) != 2) {
        fprintf(stderr, "FAIL: couldn't build the test image\n");
        exit(1);
    }
}

static void edit_inode(uint32_t inum, void (*change)(struct inode *))
{
    struct inode in;
    fs_read_inode(inum, &in);
    change(&in);
    fs_write_inode(inum, &in);
}

static void flip_bit(uint32_t bitmap_blk, uint32_t i, int set)
{
    unsigned char bm[BLOCK_SIZE];
    fs_read(bitmap_blk, bm);
    if (set) fs_set_bit(bm, i); else fs_clear_bit(bm, i);
    fs_write(bitmap_blk, bm);
}

static uint32_t block_of(uint32_t inum)
{
    struct inode in;
    fs_read_inode(inum, &in);
    return in.direct[0];
}

// Closes the image, runs fsck, and checks its exit code and that its output contains `want`.
static void expect(const char *what, int want_exit, const char *want)
{
    fs_close();
    char cmd[512], out[8192] = "";
    snprintf(cmd, sizeof cmd, "./fsck '%s' 2>&1", img);
    FILE *p = popen(cmd, "r");
    size_t n = p ? fread(out, 1, sizeof out - 1, p) : 0;
    out[n] = '\0';
    int status = p ? pclose(p) : -1;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (code == want_exit && strstr(out, want)) {
        printf("  ok  %-28s -> \"%s\"\n", what, want);
    } else {
        printf("FAIL  %s: expected exit %d and \"%s\", got exit %d:\n%s", what, want_exit, want, code, out);
        failed++;
    }
}

static void set_nlink_2(struct inode *in) { in->nlink = 2; }
static void set_nlink_5(struct inode *in) { in->nlink = 5; }
static void shrink_size(struct inode *in) { in->size = 100; }
static void bad_pointer(struct inode *in) { in->direct[1] = 5; }   // block 5 is inside the inode table
static uint32_t stolen;
static void steal_block(struct inode *in) { in->direct[0] = stolen; }

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scratch image>\n", argv[0]);
        return 1;
    }
    img = argv[1];

    build(); expect("clean image", 0, "clean");

    build(); flip_bit(DATA_BITMAP_BLK, 3000, 1);
    expect("leaked block", 1, "block 3000 is marked used but no file uses it");

    build(); flip_bit(INODE_BITMAP_BLK, 100, 1);
    expect("leaked inode", 1, "inode 100 is marked used but no directory names it");

    build(); stolen = block_of(3); edit_inode(4, steal_block);
    expect("block used by two files", 1, "is used twice");

    build(); edit_inode(4, set_nlink_2);
    expect("wrong file nlink", 1, "inode 4 has nlink 2, should be 1");

    build(); edit_inode(ROOT_INUM, set_nlink_5);
    expect("wrong directory nlink", 1, "inode 1 has nlink 5, should be 3");

    build();
    {
        unsigned char b[BLOCK_SIZE];
        uint32_t blk = block_of(2);
        fs_read(blk, b);
        ((struct dirent_disk *)b)[1].inum = 4;           // d's ".." now points at file g
        fs_write(blk, b);
    }
    expect("wrong '..'", 1, "'..' points to inode 4, should be 1");

    build(); flip_bit(INODE_BITMAP_BLK, 4, 0);
    expect("entry to a free inode", 1, "entry 'g' points to free inode 4");

    build(); edit_inode(4, bad_pointer);
    expect("pointer into metadata", 1, "points to block 5, which is out of range");

    build(); flip_bit(DATA_BITMAP_BLK, block_of(4), 0);
    expect("used block marked free", 1, "but the bitmap marks it free");

    build(); edit_inode(3, shrink_size);
    expect("blocks past end of file", 1, "past the end of the file");

    build(); fs_dir_add(2, "loop", 2);                   // d now contains itself
    expect("directory loop", 1, "directory 2 has more than one name");

    build(); { unsigned char z[BLOCK_SIZE] = {0}; fs_write(SUPER_BLOCK, z); }
    expect("wiped superblock", 2, "not a myfs image");

    if (failed) {
        printf("%d FSCK TEST(S) FAILED\n", failed);
        return 1;
    }
    puts("ALL FSCK TESTS PASSED");
    return 0;
}
