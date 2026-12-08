/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_VFS_H
#define TURRPO_VFS_H

#include <stdint.h>
#include "fs.h"

struct block_device;

#define VFS_MAX_MOUNTS 4
#define VFS_MAX_OPEN   16
#define VFS_NAME_MAX   16  /* mount-name length incl. NUL */

/* Negative return values are -(enum fs_result); non-negative are a descriptor
 * (open) or a byte count (read/write) or 0 (success). */

int vfs_mount(const char *name, struct block_device *dev,
              const struct vfs_fs_ops *ops, void *fs);
int vfs_unmount(const char *name);

int vfs_create(const char *name);
int vfs_open(const char *name);                 /* -> fd >= 0, or -err */
int vfs_read(int fd, void *buf, uint32_t n);    /* -> bytes read, or -err */
int vfs_write(int fd, const void *buf, uint32_t n);
int vfs_seek(int fd, uint32_t pos);             /* absolute; -> 0 or -err */
int vfs_size(int fd, uint32_t *size_out);
int vfs_close(int fd);
int vfs_unlink(const char *name);
unsigned vfs_list(fs_dirent_cb cb, void *ctx);

void vfs_reset(void);     /* clear all mounts and open files */

/* Kernel glue (excluded from the host build by VFS_HOST_TEST). */
void vfs_selftest(void);  /* prints [VFS][SELFTEST] PASS or FAIL */

#endif /* TURRPO_VFS_H */
