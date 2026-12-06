// Removing directory entries, files (unlink) and empty directories (rmdir).
// Order everywhere: remove the name first, then free what it pointed to. A crash in between
// leaks an inode/blocks (fsck can reclaim them) instead of leaving a name that points at freed space.
#include <errno.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include "fs.h"

struct find_ctx {
    const char *name;
    uint32_t slot;
    uint32_t inum;
};

static int find_cb(uint32_t slot, const struct dirent_disk *d, void *ctx)
{
    struct find_ctx *f = ctx;
    if (d->inum != 0 && strcmp(d->name, f->name) == 0) {
        f->slot = slot;
        f->inum = d->inum;
        return 1;
    }
    return 0;
}

// Clears the entry's slot (inum 0 = free, fs_dir_add reuses it). The directory's size is
// left alone, so slots after it keep their positions.
int fs_dir_remove(uint32_t dir_inum, const char *name)
{
    struct find_ctx f = { name, 0, 0 };
    int x = fs_dir_iterate(dir_inum, find_cb, &f);
    if (x < 0)
        return x;
    if (f.inum == 0)
        return -ENOENT;

    struct inode dir;
    x = fs_read_inode(dir_inum, &dir);
    if (x != 0)
        return x;
    uint32_t blk = dir.direct[f.slot / DIRENTS_PER_BLOCK];
    unsigned char block[BLOCK_SIZE];
    x = fs_read(blk, block);
    if (x != 0)
        return x;
    memset(block + (f.slot % DIRENTS_PER_BLOCK) * sizeof(struct dirent_disk), 0,
           sizeof(struct dirent_disk));
    x = fs_write(blk, block);
    if (x != 0)
        return x;
    dir.mtime = dir.ctime = time(NULL);
    return fs_write_inode(dir_inum, &dir);
}

// Zeroes the inode on disk before freeing it, so a stale reference sees mode 0, not old data.
static int release_inode(uint32_t inum)
{
    struct inode zero;
    memset(&zero, 0, sizeof zero);
    int x = fs_write_inode(inum, &zero);
    if (x != 0)
        return x;
    return fs_free_inode(inum);
}

int fs_unlink(uint32_t parent_inum, const char *name)
{
    int inum = fs_dir_lookup(parent_inum, name);   // -ENOTDIR if the parent is a file
    if (inum < 0)
        return inum;
    struct inode in;
    int x = fs_read_inode(inum, &in);
    if (x != 0)
        return x;
    if (S_ISDIR(in.mode))
        return -EISDIR;                            // that's rmdir's job

    x = fs_dir_remove(parent_inum, name);
    if (x != 0)
        return x;
    if (in.nlink > 1) {                            // other names still point here (no hard links yet)
        in.nlink--;
        in.ctime = time(NULL);
        return fs_write_inode(inum, &in);
    }
    x = fs_truncate(inum, 0);                      // frees direct, indirect and data blocks
    if (x != 0)
        return x;
    return release_inode(inum);
}

struct empty_ctx { int others; };

static int count_cb(uint32_t slot, const struct dirent_disk *d, void *ctx)
{
    (void) slot;
    struct empty_ctx *e = ctx;
    if (d->inum != 0 && strcmp(d->name, ".") != 0 && strcmp(d->name, "..") != 0) {
        e->others = 1;
        return 1;                                  // one is enough to say "not empty"
    }
    return 0;
}

int fs_rmdir(uint32_t parent_inum, const char *name)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -EINVAL;
    int inum = fs_dir_lookup(parent_inum, name);
    if (inum < 0)
        return inum;
    if (inum == ROOT_INUM)
        return -EBUSY;
    struct inode dir;
    int x = fs_read_inode(inum, &dir);
    if (x != 0)
        return x;
    if (!S_ISDIR(dir.mode))
        return -ENOTDIR;

    struct empty_ctx e = { 0 };
    x = fs_dir_iterate(inum, count_cb, &e);
    if (x < 0)
        return x;
    if (e.others)
        return -ENOTEMPTY;

    x = fs_dir_remove(parent_inum, name);
    if (x != 0)
        return x;
    for (int i = 0; i < NDIRECT; i++)              // directories only use direct blocks
        if (dir.direct[i] != 0 && (x = fs_free_block(dir.direct[i])) != 0)
            return x;
    x = release_inode(inum);
    if (x != 0)
        return x;

    // Read the parent only now: fs_dir_remove just wrote it (the stale-copy rule).
    struct inode parent;
    x = fs_read_inode(parent_inum, &parent);
    if (x != 0)
        return x;
    parent.nlink--;                                // the removed directory's ".." is gone
    parent.mtime = parent.ctime = time(NULL);
    return fs_write_inode(parent_inum, &parent);
}
