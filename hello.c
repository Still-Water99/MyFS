// Day 1 toolchain check: a read-only filesystem with one file, /hello.
// Throwaway — delete once main.c mounts the real thing.
#define FUSE_USE_VERSION 31
#include <fuse3/fuse.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

static const char *msg = "hello from FUSE\n";

static int h_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    (void)fi;
    memset(st, 0, sizeof *st);
    if (strcmp(path, "/") == 0) {
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
    } else if (strcmp(path, "/hello") == 0) {
        st->st_mode = S_IFREG | 0444;
        st->st_nlink = 1;
        st->st_size = strlen(msg);
    } else {
        return -ENOENT;
    }
    return 0;
}

static int h_readdir(const char *path, void *buf, fuse_fill_dir_t fill, off_t off,
                     struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    (void)off; (void)fi; (void)flags;
    if (strcmp(path, "/") != 0)
        return -ENOENT;
    fill(buf, ".", NULL, 0, 0);
    fill(buf, "..", NULL, 0, 0);
    fill(buf, "hello", NULL, 0, 0);
    return 0;
}

static int h_read(const char *path, char *buf, size_t size, off_t off,
                  struct fuse_file_info *fi)
{
    (void)fi;
    if (strcmp(path, "/hello") != 0)
        return -ENOENT;
    size_t len = strlen(msg);
    if ((size_t)off >= len)
        return 0;
    if (size > len - off)
        size = len - off;
    memcpy(buf, msg + off, size);
    return size;
}

static const struct fuse_operations ops = {
    .getattr = h_getattr,
    .readdir = h_readdir,
    .read    = h_read,
};

int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &ops, NULL);
}
