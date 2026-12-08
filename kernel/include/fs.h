/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_FS_H
#define TURRPO_FS_H

#include <stdint.h>

enum fs_result {
    FS_OK = 0,
    FS_ERR_IO,          /* backend block I/O failed */
    FS_ERR_INVAL,       /* bad argument / not mounted / bad superblock */
    FS_ERR_NOENT,       /* no such file */
    FS_ERR_EXIST,       /* file already exists */
    FS_ERR_NOSPACE,     /* no free inode or data block / table full */
    FS_ERR_NAMETOOLONG, /* name too long */
    FS_ERR_RANGE        /* offset beyond the maximum file size */
};

const char *fs_strerror(enum fs_result r);

/* Directory-entry callback: name, size, inode number; return non-zero to stop. */
typedef int (*fs_dirent_cb)(const char *name, uint32_t size, uint32_t ino, void *ctx);

/* Operations a filesystem provides to the VFS. `fs` is the filesystem's own
 * mounted-state pointer, opaque to the VFS. Inodes are small integers private
 * to each filesystem. */
struct vfs_fs_ops {
    enum fs_result (*create)(void *fs, const char *name);
    enum fs_result (*lookup)(void *fs, const char *name, uint32_t *ino_out);
    enum fs_result (*read)(void *fs, uint32_t ino, uint32_t off, void *buf,
                           uint32_t n, uint32_t *n_out);
    enum fs_result (*write)(void *fs, uint32_t ino, uint32_t off, const void *buf,
                            uint32_t n, uint32_t *n_out);
    enum fs_result (*unlink)(void *fs, const char *name);
    enum fs_result (*size)(void *fs, uint32_t ino, uint32_t *size_out);
    unsigned       (*list)(void *fs, fs_dirent_cb cb, void *ctx);
};

#endif /* TURRPO_FS_H */
