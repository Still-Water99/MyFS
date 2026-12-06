// fsck: checks a myfs image and reports what's wrong. It never changes the image.
// It walks the tree from the root, works out who owns every block and inode, then compares
// that with the bitmaps and link counts.
// Usage: fsck <image>      Exit: 0 = clean, 1 = problems found, 2 = not a myfs image.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "fs.h"

#define MAX_SHOWN 50                       // a junk image could have thousands; count them all, print a few

static int problems;
#define PROBLEM(...) do {                                         \
        if (++problems <= MAX_SHOWN) {                            \
            printf("  PROBLEM: "); printf(__VA_ARGS__); putchar('\n'); \
        }                                                         \
    } while (0)

static unsigned char ibm[BLOCK_SIZE], dbm[BLOCK_SIZE];   // the two bitmaps, as stored
static uint32_t owner[TOTAL_BLOCKS];       // which inode uses each block (0 = nobody)
static uint32_t names[INODE_COUNT];        // directory entries naming each inode, not counting . and ..
static uint32_t subdirs[INODE_COUNT];      // for directories: how many subdirectories they hold
static uint32_t parent[INODE_COUNT];       // for directories: the directory they were found in
static uint32_t stack[INODE_COUNT];        // directories still to scan; each is pushed once
static int top, ndirs, nfiles, nblocks;

// Records that `inum` uses `blk`. Returns 1 if the block number is safe to read.
static int claim(uint32_t inum, uint32_t blk)
{
    if (blk < DATA_START_BLK || blk >= TOTAL_BLOCKS) {
        PROBLEM("inode %u points to block %u, which is out of range", inum, blk);
        return 0;
    }
    if (!fs_test_bit(dbm, blk))
        PROBLEM("inode %u uses block %u, but the bitmap marks it free", inum, blk);
    if (owner[blk]) {
        PROBLEM("block %u is used twice (inode %u and inode %u)", blk, owner[blk], inum);
        return 0;
    }
    owner[blk] = inum;
    nblocks++;
    return 1;
}

// Claims every block of one inode and checks none of them lies past the end of the file.
static void check_blocks(uint32_t inum, const struct inode *in)
{
    if (in->size > (uint64_t)MAX_FILE_BLOCKS * BLOCK_SIZE) {
        PROBLEM("inode %u has size %llu, more than the maximum", inum, (unsigned long long)in->size);
        return;
    }
    uint64_t needed = (in->size + BLOCK_SIZE - 1) / BLOCK_SIZE;   // file blocks that may exist
    for (uint32_t i = 0; i < NDIRECT; i++) {
        if (in->direct[i] == 0)
            continue;
        claim(inum, in->direct[i]);
        if (i >= needed)
            PROBLEM("inode %u has a block past the end of the file (file block %u)", inum, i);
    }
    if (in->indirect == 0)
        return;
    if (S_ISDIR(in->mode))
        PROBLEM("directory %u has an indirect block (directories only use direct blocks)", inum);
    if (!claim(inum, in->indirect))
        return;
    if (needed <= NDIRECT)
        PROBLEM("inode %u has an indirect block past the end of the file", inum);
    uint32_t ptrs[PTRS_PER_BLOCK];
    if (fs_read(in->indirect, ptrs) != 0) {
        PROBLEM("inode %u: can't read indirect block %u", inum, in->indirect);
        return;
    }
    for (uint32_t j = 0; j < PTRS_PER_BLOCK; j++) {
        if (ptrs[j] == 0)
            continue;
        claim(inum, ptrs[j]);
        if (NDIRECT + j >= needed)
            PROBLEM("inode %u has a block past the end of the file (file block %u)", inum, NDIRECT + j);
    }
}

static int entry_cb(uint32_t slot, const struct dirent_disk *e, void *ctx)
{
    uint32_t dir = *(uint32_t *)ctx;
    if (slot == 0 || slot == 1) {          // fs_mkdir and mkfs always put . and .. here
        const char *want = slot == 0 ? "." : "..";
        uint32_t target = slot == 0 ? dir : parent[dir];
        if (strcmp(e->name, want) != 0)
            PROBLEM("directory %u: slot %u should be '%s' but is '%s'", dir, slot, want, e->name);
        else if (e->inum != target)
            PROBLEM("directory %u: '%s' points to inode %u, should be %u", dir, want, e->inum, target);
        return 0;
    }
    if (e->inum == 0)
        return 0;                          // free slot left by a removal
    if (strcmp(e->name, ".") == 0 || strcmp(e->name, "..") == 0 || e->name[0] == '\0') {
        PROBLEM("directory %u: bad entry name '%s' in slot %u", dir, e->name, slot);
        return 0;
    }
    if (e->inum >= INODE_COUNT || e->inum == ROOT_INUM) {
        PROBLEM("directory %u: entry '%s' points to invalid inode %u", dir, e->name, e->inum);
        return 0;
    }
    if (!fs_test_bit(ibm, e->inum))
        PROBLEM("directory %u: entry '%s' points to free inode %u", dir, e->name, e->inum);
    struct inode in;
    if (fs_read_inode(e->inum, &in) != 0) {
        PROBLEM("directory %u: can't read inode %u", dir, e->inum);
        return 0;
    }
    if (++names[e->inum] > 1) {            // already seen: blocks were claimed the first time
        if (S_ISDIR(in.mode))              // two names for one directory = a loop or a second parent
            PROBLEM("directory %u has more than one name (another is '%s' in directory %u)", e->inum, e->name, dir);
        return 0;
    }
    if (S_ISDIR(in.mode)) {
        parent[e->inum] = dir;
        subdirs[dir]++;
        stack[top++] = e->inum;
        ndirs++;
    } else if (S_ISREG(in.mode)) {
        nfiles++;
    } else {
        PROBLEM("inode %u ('%s') has unknown type (mode %o)", e->inum, e->name, in.mode);
        return 0;
    }
    check_blocks(e->inum, &in);
    return 0;
}

static int reached(uint32_t inum) { return inum == ROOT_INUM || names[inum] > 0; }

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <image>\n", argv[0]);
        return 2;
    }
    if (fs_mount(argv[1]) != 0) {
        printf("%s: not a myfs image (bad superblock or unreadable)\n", argv[1]);
        return 2;
    }
    printf("checking %s\n", argv[1]);

    struct superblock sb;
    unsigned char block[BLOCK_SIZE];
    if (fs_read(SUPER_BLOCK, block) != 0 || fs_read(INODE_BITMAP_BLK, ibm) != 0 ||
        fs_read(DATA_BITMAP_BLK, dbm) != 0) {
        printf("can't read the superblock or bitmaps\n");
        return 2;
    }
    memcpy(&sb, block, sizeof sb);
    if (sb.total_blocks != TOTAL_BLOCKS || sb.inode_count != INODE_COUNT ||
        sb.inode_bitmap_blk != INODE_BITMAP_BLK || sb.data_bitmap_blk != DATA_BITMAP_BLK ||
        sb.inode_table_blk != INODE_TABLE_BLK || sb.data_start_blk != DATA_START_BLK ||
        sb.root_inum != ROOT_INUM)
        PROBLEM("superblock layout fields don't match this version of myfs");

    // 1. Walk the tree. Every directory is pushed once, so a loop can't make this run forever.
    struct inode root;
    if (fs_read_inode(ROOT_INUM, &root) != 0 || !S_ISDIR(root.mode)) {
        printf("root inode is not a directory: giving up\n");
        return 1;
    }
    if (!fs_test_bit(ibm, ROOT_INUM))
        PROBLEM("root inode is marked free");
    parent[ROOT_INUM] = ROOT_INUM;         // the root's ".." points to itself
    check_blocks(ROOT_INUM, &root);
    stack[top++] = ROOT_INUM;
    ndirs = 1;
    while (top > 0) {
        uint32_t dir = stack[--top];
        struct inode in;
        fs_read_inode(dir, &in);
        if (in.size % sizeof(struct dirent_disk) != 0)
            PROBLEM("directory %u has size %llu, not a multiple of %zu", dir,
                    (unsigned long long)in.size, sizeof(struct dirent_disk));
        int x = fs_dir_iterate(dir, entry_cb, &dir);
        if (x < 0)
            PROBLEM("directory %u can't be read (error %d)", dir, x);
    }

    // 2. Link counts: a directory has 2 + subdirectories, a file has one per name.
    for (uint32_t i = 1; i < INODE_COUNT; i++) {
        if (!reached(i))
            continue;
        struct inode in;
        fs_read_inode(i, &in);
        uint32_t want = S_ISDIR(in.mode) ? 2 + subdirs[i] : names[i];
        if (in.nlink != want)
            PROBLEM("inode %u has nlink %u, should be %u", i, in.nlink, want);
    }

    // 3. Bitmaps against what the walk found.
    for (uint32_t i = 1; i < INODE_COUNT; i++)
        if (fs_test_bit(ibm, i) && !reached(i))
            PROBLEM("inode %u is marked used but no directory names it (leaked)", i);
    for (uint32_t b = 0; b < DATA_START_BLK; b++)
        if (!fs_test_bit(dbm, b))
            PROBLEM("metadata block %u is marked free", b);
    for (uint32_t b = DATA_START_BLK; b < TOTAL_BLOCKS; b++)
        if (fs_test_bit(dbm, b) && owner[b] == 0)
            PROBLEM("block %u is marked used but no file uses it (leaked)", b);

    fs_close();
    printf("%d directories, %d files, %d data blocks in use\n", ndirs, nfiles, nblocks);
    if (problems == 0) {
        printf("clean\n");
        return 0;
    }
    if (problems > MAX_SHOWN)
        printf("  ... and %d more\n", problems - MAX_SHOWN);
    printf("%d problem(s) found\n", problems);
    return 1;
}
