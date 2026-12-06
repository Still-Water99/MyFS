// rename (mv) and free-space counting (df).
#include <errno.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include "fs.h"

static int valid_name(const char *name)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || name[0] == '\0' || strchr(name, '/'))
        return -EINVAL;
    if (strlen(name) > NAME_MAX_LEN)
        return -ENAMETOOLONG;
    return 0;
}

// Is `dir` the directory `anc` or somewhere below it? Walks ".." up to the root.
static int is_inside(uint32_t dir, uint32_t anc)
{
    for (int steps = 0; steps < INODE_COUNT; steps++) {   // a corrupt ".." loop can't hang us
        if (dir == anc)
            return 1;
        if (dir == ROOT_INUM)
            return 0;
        int up = fs_dir_lookup(dir, "..");
        if (up < 0)
            return up;
        dir = (uint32_t)up;
    }
    return -EIO;
}

// Points a moved directory's ".." (always slot 1 of its first block, see fs_mkdir) at its new parent.
static int set_dotdot(uint32_t dir_inum, uint32_t parent)
{
    struct inode dir;
    int x = fs_read_inode(dir_inum, &dir);
    if (x != 0)
        return x;
    unsigned char block[BLOCK_SIZE];
    x = fs_read(dir.direct[0], block);
    if (x != 0)
        return x;
    struct dirent_disk *dd = (struct dirent_disk *)block + 1;
    if (strcmp(dd->name, "..") != 0)
        return -EIO;
    dd->inum = parent;
    return fs_write(dir.direct[0], block);
}

static int add_nlink(uint32_t inum, int delta)
{
    struct inode in;
    int x = fs_read_inode(inum, &in);   // fresh read: callers just wrote this inode (stale-copy rule)
    if (x != 0)
        return x;
    in.nlink += delta;
    in.mtime = in.ctime = time(NULL);
    return fs_write_inode(inum, &in);
}

int fs_rename(uint32_t old_parent, const char *old_name, uint32_t new_parent, const char *new_name)
{
    int x;
    if ((x = valid_name(old_name)) != 0 || (x = valid_name(new_name)) != 0)
        return x;
    int src = fs_dir_lookup(old_parent, old_name);
    if (src < 0)
        return src;
    struct inode in;
    if ((x = fs_read_inode(src, &in)) != 0)
        return x;
    int is_dir = S_ISDIR(in.mode);

    if (old_parent == new_parent && strcmp(old_name, new_name) == 0)
        return 0;                                  // renaming to itself does nothing
    if (is_dir) {
        x = is_inside(new_parent, (uint32_t)src);  // mv a a/b would cut a off from the tree
        if (x < 0)
            return x;
        if (x)
            return -EINVAL;
    }

    // An existing target is replaced, but only by something of the same kind.
    int dst = fs_dir_lookup(new_parent, new_name);
    if (dst >= 0) {
        struct inode d;
        if ((x = fs_read_inode(dst, &d)) != 0)
            return x;
        if (is_dir && !S_ISDIR(d.mode))
            return -ENOTDIR;
        if (!is_dir && S_ISDIR(d.mode))
            return -EISDIR;
        // shortcut: remove-then-add is not atomic (a crash here loses the target); real
        // filesystems swap the entry in place with a journal. Fine for this project.
        x = is_dir ? fs_rmdir(new_parent, new_name) : fs_unlink(new_parent, new_name);
        if (x != 0)
            return x;                              // -ENOTEMPTY comes from here
    } else if (dst != -ENOENT) {
        return dst;
    }

    // Add the new name before removing the old one: a crash in between leaves the file
    // reachable twice (fsck fixes that) instead of not at all.
    if ((x = fs_dir_add(new_parent, new_name, (uint32_t)src)) != 0)
        return x;
    if ((x = fs_dir_remove(old_parent, old_name)) != 0)
        return x;

    if (is_dir && old_parent != new_parent) {
        if ((x = set_dotdot((uint32_t)src, new_parent)) != 0)
            return x;
        if ((x = add_nlink(old_parent, -1)) != 0)  // its ".." no longer points at old_parent
            return x;
        if ((x = add_nlink(new_parent, +1)) != 0)
            return x;
    }
    if ((x = fs_read_inode(src, &in)) != 0)
        return x;
    in.ctime = time(NULL);
    return fs_write_inode(src, &in);
}

static int count_clear(uint32_t bitmap_blk, uint32_t from, uint32_t to)
{
    unsigned char bm[BLOCK_SIZE];
    int x = fs_read(bitmap_blk, bm);
    if (x != 0)
        return x;
    int n = 0;
    for (uint32_t i = from; i < to; i++)
        n += fs_test_bit(bm, i) == 0;
    return n;
}

int fs_free_blocks(void) { return count_clear(DATA_BITMAP_BLK, DATA_START_BLK, TOTAL_BLOCKS); }
int fs_free_inodes(void) { return count_clear(INODE_BITMAP_BLK, 1, INODE_COUNT); }  // inode 0 is never usable
