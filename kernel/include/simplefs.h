/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_SIMPLEFS_H
#define TURRPO_SIMPLEFS_H

#include <stdint.h>
#include "block.h"
#include "fs.h"

#define SFS_MAGIC             0x53465331u /* 'S','F','S','1' */
#define SFS_VERSION           1u
#define SFS_BLOCK_SIZE        512u        /* v1 assumes 512-byte sectors */
#define SFS_INODE_SIZE        128u
#define SFS_INODES_PER_BLOCK  (SFS_BLOCK_SIZE / SFS_INODE_SIZE) /* 4 */
#define SFS_NAME_MAX          28u          /* bytes incl. NUL (27 chars) */
#define SFS_NDIRECT           22u
#define SFS_MAX_FILE          (SFS_NDIRECT * SFS_BLOCK_SIZE) /* 11264 bytes */
#define SFS_NO_BLOCK          0xffffffffu  /* unallocated direct pointer */

/* enum fs_result and struct vfs_fs_ops come from fs.h (shared with the VFS). */

struct sfs_superblock {
    uint32_t magic;
    uint32_t version;
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t inode_count;
    uint32_t inode_start;
    uint32_t bitmap_start;
    uint32_t data_start;
};

struct sfs_inode {
    uint32_t used;
    uint32_t size;
    char     name[SFS_NAME_MAX];
    uint8_t  _pad[4];
    uint32_t direct[SFS_NDIRECT];
};

struct simplefs {
    struct block_device  *dev;
    struct sfs_superblock sb;
    uint32_t              data_blocks;
    int                   mounted;
};

/* Lay a fresh SimpleFS onto `dev` with `inode_count` inodes. Destroys any
 * existing contents. `dev` must have 512-byte blocks. */
enum fs_result simplefs_format(struct block_device *dev, uint32_t inode_count);

/* Read and validate the superblock; cache geometry in `fs`. */
enum fs_result simplefs_mount(struct simplefs *fs, struct block_device *dev);

enum fs_result simplefs_create(struct simplefs *fs, const char *name);
enum fs_result simplefs_open(struct simplefs *fs, const char *name, uint32_t *ino_out);
enum fs_result simplefs_unlink(struct simplefs *fs, const char *name);
enum fs_result simplefs_size(struct simplefs *fs, uint32_t ino, uint32_t *size_out);

/* Read/write at a byte offset. The number of bytes actually transferred is
 * returned in *n_out (short at end-of-file for read, or at the max file size). */
enum fs_result simplefs_read(struct simplefs *fs, uint32_t ino, uint32_t off,
                             void *buf, uint32_t n, uint32_t *n_out);
enum fs_result simplefs_write(struct simplefs *fs, uint32_t ino, uint32_t off,
                              const void *buf, uint32_t n, uint32_t *n_out);

/* Enumerate used inodes, calling cb for each; iteration stops early if cb
 * returns non-zero. Returns the number of entries visited. cb may be NULL. */
unsigned simplefs_list(struct simplefs *fs, fs_dirent_cb cb, void *ctx);

/* The VFS operations table backed by SimpleFS. Mount with the `struct simplefs`
 * as the VFS fs-data pointer. */
const struct vfs_fs_ops *simplefs_vfs_ops(void);

/* Kernel glue (excluded from the host build by SIMPLEFS_HOST_TEST). */
void simplefs_selftest(void); /* prints [SIMPLEFS][SELFTEST] PASS or FAIL */

#endif /* TURRPO_SIMPLEFS_H */
