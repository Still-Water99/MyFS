#define FUSE_USE_VERSION 31
#include <fuse3/fuse.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <limits.h>
#include "fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <fcntl.h>
#include <sys/statvfs.h>

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)   // renameat2() flag; only declared by glibc with _GNU_SOURCE
#endif

static int inode_to_stat(uint32_t ino, const struct inode* inode, struct stat* stbuf){
    if(inode == NULL || stbuf == NULL){
        return -EINVAL;  // invalid argument
    }
    memset(stbuf, 0, sizeof(struct stat));
    stbuf->st_ino = ino;
    stbuf->st_mode = inode->mode;
    stbuf->st_nlink = inode->nlink;
    stbuf->st_uid = inode->uid;
    stbuf->st_gid = inode->gid;
    stbuf->st_size = inode->size;
    stbuf->st_blksize = BLOCK_SIZE;
    stbuf->st_atime = inode->atime;
    stbuf->st_mtime = inode->mtime;
    stbuf->st_ctime = inode->ctime;
    int counter = 0;
    for(int i = 0; i < NDIRECT; i++){
        if(inode->direct[i] != 0){
            counter++;
        }
    }
    if(inode->indirect != 0){
        uint32_t ptrs[PTRS_PER_BLOCK];
        int x = fs_read(inode->indirect, ptrs);
        if(x != 0){
            return x;
        }
        counter++;  // the pointer block itself takes disk space too
        for(size_t i = 0; i < PTRS_PER_BLOCK; i++){
            counter += ptrs[i] != 0;
        }
    }
    stbuf->st_blocks = counter * BLOCK_SIZE / 512;
    return 0;  // success
}

static int myfs_getattr(const char* path, struct stat* stbuf, struct fuse_file_info* fi){
    (void) fi;  // unused parameter
    int inum = fs_path_lookup(path);
    if(inum < 0){
        return inum;  // -ENOENT here is what lets the kernel know a name is free
    }
    struct inode inode;
    int x = fs_read_inode(inum, &inode);
    if(x != 0){
        return x;
    }
    return inode_to_stat(inum, &inode, stbuf);
}

// readdir hands each on-disk entry to FUSE through fs_dir_iterate.
struct readdir_ctx {
    void* buf;
    fuse_fill_dir_t filler;
};

static int readdir_callback(uint32_t slot, const struct dirent_disk* dirent, void* ctx){
    (void) slot;
    struct readdir_ctx* rc = ctx;
    if(dirent->inum == 0){
        return 0;  // empty slot (left behind by a removal)
    }
    return rc->filler(rc->buf, dirent->name, NULL, 0, 0) != 0;  // 1 = FUSE buffer full, stop
}

static int myfs_readdir(const char* path, void* buf, fuse_fill_dir_t filler, off_t offset,
                        struct fuse_file_info* fi, enum fuse_readdir_flags flags){
    (void) offset; (void) fi; (void) flags;  // offset 0 to filler = "give me everything at once"
    int inum = fs_path_lookup(path);
    if(inum < 0){
        return inum;
    }
    struct readdir_ctx rc = { buf, filler };
    int x = fs_dir_iterate(inum, readdir_callback, &rc);  // -ENOTDIR if path is not a directory
    return x < 0 ? x : 0;  // 1 means the callback stopped early, which is not an error
}

// Splits "/a/b/c" into parent "/a/b" and name "c"; "/c" gives parent "/".
static int split_path(const char* path, char parent[PATH_MAX], char name[NAME_MAX_LEN + 1]){
    const char* slash = strrchr(path, '/');
    if(slash == NULL){
        return -EINVAL;
    }
    size_t name_len = strlen(slash + 1);
    if(name_len == 0){
        return -EINVAL;  // path ends in '/'
    }
    if(name_len > NAME_MAX_LEN){
        return -ENAMETOOLONG;
    }
    size_t parent_len = (size_t)(slash - path);
    if(parent_len == 0){
        parent_len = 1;  // keep the leading "/" for entries directly in root
    }
    if(parent_len >= PATH_MAX){
        return -ENAMETOOLONG;
    }
    memcpy(parent, path, parent_len);
    parent[parent_len] = '\0';
    memcpy(name, slash + 1, name_len + 1);
    return 0;
}

// "/a/b/c" -> returns the inode number of "/a/b" and puts "c" in name.
static int lookup_parent(const char* path, char name[NAME_MAX_LEN + 1]){
    char parent[PATH_MAX];
    int x = split_path(path, parent, name);
    if(x != 0){
        return x;
    }
    return fs_path_lookup(parent);
}

static int myfs_mkdir(const char* path, mode_t mode){
    char name[NAME_MAX_LEN + 1];
    int parent_inum = lookup_parent(path, name);
    if(parent_inum < 0){
        return parent_inum;
    }
    // The caller of mkdir, not whoever started this program, owns the new directory.
    struct fuse_context* who = fuse_get_context();
    int x = fs_mkdir(parent_inum, name, mode, who->uid, who->gid);
    return x < 0 ? x : 0;
}

static int myfs_unlink(const char* path){
    char name[NAME_MAX_LEN + 1];
    int parent_inum = lookup_parent(path, name);
    return parent_inum < 0 ? parent_inum : fs_unlink(parent_inum, name);
}

static int myfs_rmdir(const char* path){
    char name[NAME_MAX_LEN + 1];
    int parent_inum = lookup_parent(path, name);
    return parent_inum < 0 ? parent_inum : fs_rmdir(parent_inum, name);
}

static int myfs_rename(const char* from, const char* to, unsigned int flags){
    if(flags & ~RENAME_NOREPLACE){
        return -EINVAL;  // RENAME_EXCHANGE (atomic swap) isn't supported
    }
    char old_name[NAME_MAX_LEN + 1], new_name[NAME_MAX_LEN + 1];
    int old_parent = lookup_parent(from, old_name);
    if(old_parent < 0){
        return old_parent;
    }
    int new_parent = lookup_parent(to, new_name);
    if(new_parent < 0){
        return new_parent;
    }
    if(flags & RENAME_NOREPLACE){
        int dst = fs_dir_lookup(new_parent, new_name);
        if(dst >= 0){
            return -EEXIST;  // `mv -n` style: never overwrite
        }
        if(dst != -ENOENT){
            return dst;
        }
    }
    return fs_rename(old_parent, old_name, new_parent, new_name);
}

// What `df` shows. Counts the bitmaps on every call: two block reads, cheap at this size.
static int myfs_statfs(const char* path, struct statvfs* st){
    (void) path;
    int free_blocks = fs_free_blocks();
    if(free_blocks < 0){
        return free_blocks;
    }
    int free_inodes = fs_free_inodes();
    if(free_inodes < 0){
        return free_inodes;
    }
    memset(st, 0, sizeof *st);
    st->f_bsize = st->f_frsize = BLOCK_SIZE;
    st->f_blocks = DATA_BLOCKS;              // metadata blocks 0..18 aren't usable space
    st->f_bfree = st->f_bavail = free_blocks;
    st->f_files = INODE_COUNT - 1;           // inode 0 is reserved
    st->f_ffree = st->f_favail = free_inodes;
    st->f_namemax = NAME_MAX_LEN;
    return 0;
}

// Called for truncate(), ftruncate() and for open(..., O_TRUNC) such as `echo hi > existing`.
static int myfs_truncate(const char* path, off_t size, struct fuse_file_info* fi){
    if(size < 0){
        return -EINVAL;
    }
    int inum = fi != NULL ? (int)fi->fh : fs_path_lookup(path);
    if(inum < 0){
        return inum;
    }
    return fs_truncate((uint32_t)inum, (uint64_t)size);
}

static int myfs_create(const char* path, mode_t mode, struct fuse_file_info* fi){
    char name[NAME_MAX_LEN + 1];
    int parent_inum = lookup_parent(path, name);
    if(parent_inum < 0){
        return parent_inum;
    }
    struct fuse_context* who = fuse_get_context();
    int x = fs_create(parent_inum, name, mode, who->uid, who->gid);
    if(x < 0){
        return x;
    }
    fi->fh = (uint64_t)x;  // read/write get the inode number back without another path walk
    return 0;
}

static int myfs_open(const char* path, struct fuse_file_info* fi){
    int inum = fs_path_lookup(path);
    if(inum < 0){
        return inum;
    }
    struct inode inode;
    int x = fs_read_inode(inum, &inode);
    if(x != 0){
        return x;
    }
    if(S_ISDIR(inode.mode)){
        return -EISDIR;
    }
    // libfuse 3 enables atomic O_TRUNC, so `echo hi > existing` arrives here, not in truncate.
    if(fi->flags & O_TRUNC){
        x = fs_truncate((uint32_t)inum, 0);
        if(x != 0){
            return x;
        }
    }
    fi->fh = (uint64_t)inum;
    return 0;
}

static int myfs_read(const char* path, char* buf, size_t size, off_t offset,
                     struct fuse_file_info* fi){
    (void) path;
    return fs_read_file((uint32_t)fi->fh, buf, (uint32_t)size, (uint64_t)offset);
}

static int myfs_write(const char* path, const char* buf, size_t size, off_t offset,
                      struct fuse_file_info* fi){
    (void) path;
    return fs_write_file((uint32_t)fi->fh, buf, (uint32_t)size, (uint64_t)offset);
}

// Picks the new time for one field: UTIME_NOW = now, UTIME_OMIT = keep the old one.
static int64_t pick_time(const struct timespec* ts, int64_t old){
    if(ts->tv_nsec == UTIME_OMIT) return old;
    if(ts->tv_nsec == UTIME_NOW)  return time(NULL);
    return ts->tv_sec;
}

// touch needs this; without it touching an existing file fails with "Function not implemented".
static int myfs_utimens(const char* path, const struct timespec tv[2], struct fuse_file_info* fi){
    (void) fi;
    int inum = fs_path_lookup(path);
    if(inum < 0){
        return inum;
    }
    struct inode inode;
    int x = fs_read_inode(inum, &inode);
    if(x != 0){
        return x;
    }
    if(tv == NULL){
        inode.atime = inode.mtime = time(NULL);
    } else {
        inode.atime = pick_time(&tv[0], inode.atime);
        inode.mtime = pick_time(&tv[1], inode.mtime);
    }
    inode.ctime = time(NULL);
    return fs_write_inode(inum, &inode);
}

static void* myfs_init(struct fuse_conn_info* conn, struct fuse_config* cfg){
    (void) conn;  // unused parameter
    cfg->use_ino = 1;  // use inode numbers
    // shortcut: unlinking an open file frees it at once (no .fuse_hidden rename, which needs
    // rename()); reads through the old descriptor then fail. Fine for a single-user demo.
    cfg->hard_remove = 1;
    return NULL;  // no private data
}

static void myfs_destroy(void* private_data){
    (void) private_data;  // unused parameter
    int x = fs_close();  // close the filesystem
    if(x != 0){
        fprintf(stderr, "myfs: fs_close: %s\n", strerror(-x));
    }
}

static const struct fuse_operations fs_oper = {
    .getattr = myfs_getattr,
    .readdir = myfs_readdir,
    .init = myfs_init,
    .destroy = myfs_destroy,
    .mkdir   = myfs_mkdir,
    .create  = myfs_create,
    .open    = myfs_open,
    .read    = myfs_read,
    .write   = myfs_write,
    .utimens = myfs_utimens,
    .truncate = myfs_truncate,
    .unlink  = myfs_unlink,
    .rmdir   = myfs_rmdir,
    .rename  = myfs_rename,
    .statfs  = myfs_statfs,
};


int main(int argc, char* argv[]){
    if(argc < 3){
        fprintf(stderr, "Usage: myfs <filesystem_image> <mount_point> [fuse options]\n");
        return EXIT_FAILURE;
    }

    const char* fs_image = argv[1];
    int x = fs_mount(fs_image);
    if(x != 0){
        fprintf(stderr, "myfs: %s: %s\n", fs_image, strerror(-x));
        return EXIT_FAILURE;
    }

    // Adjust arguments for FUSE
    char** fuse_argv = malloc(sizeof(char*) * argc);
    if(fuse_argv == NULL){
        perror("malloc");
        fs_close();
        return EXIT_FAILURE;
    }
    fuse_argv[0] = argv[0];  // program name
    for(int i = 2; i < argc; i++){
        fuse_argv[i - 1] = argv[i];  // pass through any additional arguments
    }
    fuse_argv[argc - 1] = NULL;  // NULL-terminate the argument list
    int fuse_argc = argc - 1;

    int ret = fuse_main(fuse_argc, fuse_argv, &fs_oper, NULL);

    free(fuse_argv);
    fs_close();
    return ret;
}