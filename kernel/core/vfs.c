/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "vfs.h"

struct vfs_mount {
    char                    name[VFS_NAME_MAX];
    struct block_device    *dev;
    const struct vfs_fs_ops *ops;
    void                   *fs;
    int                     active;
};

struct vfs_file {
    struct vfs_mount *mnt;
    uint32_t          ino;
    uint32_t          pos;
    int               used;
};

static struct vfs_mount g_mounts[VFS_MAX_MOUNTS];
static struct vfs_file  g_files[VFS_MAX_OPEN];

/* ---- helpers ---- */

static int vfs_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void vfs_name_copy(char *dst, const char *src)
{
    unsigned i = 0;
    for (; src[i] && i < VFS_NAME_MAX - 1; ++i) dst[i] = src[i];
    dst[i] = '\0';
}

static struct vfs_mount *mount_by_name(const char *name)
{
    for (unsigned i = 0; i < VFS_MAX_MOUNTS; ++i)
        if (g_mounts[i].active && vfs_streq(g_mounts[i].name, name))
            return &g_mounts[i];
    return 0;
}

/* The root mount: the one mounted as "/", else the first active mount. Flat
 * filenames resolve here. */
static struct vfs_mount *root_mount(void)
{
    struct vfs_mount *r = mount_by_name("/");
    if (r) return r;
    for (unsigned i = 0; i < VFS_MAX_MOUNTS; ++i)
        if (g_mounts[i].active) return &g_mounts[i];
    return 0;
}

static struct vfs_file *file_by_fd(int fd)
{
    if (fd < 0 || fd >= VFS_MAX_OPEN) return 0;
    if (!g_files[fd].used) return 0;
    return &g_files[fd];
}

/* ---- mount table ---- */

int vfs_mount(const char *name, struct block_device *dev,
              const struct vfs_fs_ops *ops, void *fs)
{
    if (!name || !ops || !fs || name[0] == '\0')
        return -FS_ERR_INVAL;
    if (mount_by_name(name))
        return -FS_ERR_EXIST;
    for (unsigned i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (!g_mounts[i].active) {
            vfs_name_copy(g_mounts[i].name, name);
            g_mounts[i].dev = dev;
            g_mounts[i].ops = ops;
            g_mounts[i].fs = fs;
            g_mounts[i].active = 1;
            return 0;
        }
    }
    return -FS_ERR_NOSPACE;
}

int vfs_unmount(const char *name)
{
    struct vfs_mount *m = mount_by_name(name);
    if (!m) return -FS_ERR_NOENT;
    /* Close any open files on this mount. */
    for (unsigned i = 0; i < VFS_MAX_OPEN; ++i)
        if (g_files[i].used && g_files[i].mnt == m)
            g_files[i].used = 0;
    m->active = 0;
    return 0;
}

/* ---- file operations (resolved against the root mount) ---- */

int vfs_create(const char *name)
{
    struct vfs_mount *m = root_mount();
    if (!m) return -FS_ERR_INVAL;
    return -(int)m->ops->create(m->fs, name);
}

int vfs_open(const char *name)
{
    struct vfs_mount *m = root_mount();
    if (!m) return -FS_ERR_INVAL;
    uint32_t ino;
    enum fs_result r = m->ops->lookup(m->fs, name, &ino);
    if (r != FS_OK) return -(int)r;
    for (int fd = 0; fd < VFS_MAX_OPEN; ++fd) {
        if (!g_files[fd].used) {
            g_files[fd].used = 1;
            g_files[fd].mnt = m;
            g_files[fd].ino = ino;
            g_files[fd].pos = 0;
            return fd;
        }
    }
    return -FS_ERR_NOSPACE;
}

int vfs_read(int fd, void *buf, uint32_t n)
{
    struct vfs_file *f = file_by_fd(fd);
    if (!f || !buf) return -FS_ERR_INVAL;
    uint32_t got = 0;
    enum fs_result r = f->mnt->ops->read(f->mnt->fs, f->ino, f->pos, buf, n, &got);
    if (r != FS_OK) return -(int)r;
    f->pos += got;
    return (int)got;
}

int vfs_write(int fd, const void *buf, uint32_t n)
{
    struct vfs_file *f = file_by_fd(fd);
    if (!f || !buf) return -FS_ERR_INVAL;
    uint32_t put = 0;
    enum fs_result r = f->mnt->ops->write(f->mnt->fs, f->ino, f->pos, buf, n, &put);
    f->pos += put; /* advance by whatever was written, even on a short write */
    if (r != FS_OK && put == 0) return -(int)r;
    return (int)put;
}

int vfs_seek(int fd, uint32_t pos)
{
    struct vfs_file *f = file_by_fd(fd);
    if (!f) return -FS_ERR_INVAL;
    f->pos = pos;
    return 0;
}

int vfs_size(int fd, uint32_t *size_out)
{
    struct vfs_file *f = file_by_fd(fd);
    if (!f) return -FS_ERR_INVAL;
    return -(int)f->mnt->ops->size(f->mnt->fs, f->ino, size_out);
}

int vfs_close(int fd)
{
    struct vfs_file *f = file_by_fd(fd);
    if (!f) return -FS_ERR_INVAL;
    f->used = 0;
    return 0;
}

int vfs_unlink(const char *name)
{
    struct vfs_mount *m = root_mount();
    if (!m) return -FS_ERR_INVAL;
    return -(int)m->ops->unlink(m->fs, name);
}

unsigned vfs_list(fs_dirent_cb cb, void *ctx)
{
    struct vfs_mount *m = root_mount();
    if (!m) return 0;
    return m->ops->list(m->fs, cb, ctx);
}

void vfs_reset(void)
{
    for (unsigned i = 0; i < VFS_MAX_MOUNTS; ++i) g_mounts[i].active = 0;
    for (unsigned i = 0; i < VFS_MAX_OPEN; ++i) g_files[i].used = 0;
}

/* ===================================================================== */
/* Kernel glue: mount SimpleFS on the RAM disk and run a boot self-test.   */
/* Excluded from the host unit-test build by VFS_HOST_TEST.                */
/* ===================================================================== */
#ifndef VFS_HOST_TEST

#include "serial.h"
#include "block.h"
#include "simplefs.h"

static struct simplefs g_vfs_rootfs;

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

void vfs_selftest(void)
{
    struct block_device *dev = block_find("ram0");
    if (!dev) { serial_write("[VFS][SELFTEST] FAIL: ram0 not found\r\n"); return; }

    /* ram0 was formatted with SimpleFS by simplefs_selftest; mount it. */
    if (simplefs_mount(&g_vfs_rootfs, dev) != FS_OK) {
        serial_write("[VFS][SELFTEST] FAIL: mount\r\n"); return;
    }
    vfs_reset();
    if (vfs_mount("/", dev, simplefs_vfs_ops(), &g_vfs_rootfs) != 0) {
        serial_write("[VFS][SELFTEST] FAIL: vfs_mount\r\n"); return;
    }

    int ok = 1;
    const char payload[] = "written through the VFS layer\n";
    int plen = (int)(sizeof payload - 1);

    if (vfs_create("notes.txt") != 0) ok = 0;
    int fd = vfs_open("notes.txt");
    if (fd < 0) ok = 0;
    if (vfs_write(fd, payload, (uint32_t)plen) != plen) ok = 0;

    /* Seek back to the start and read it all back. */
    char buf[64];
    if (vfs_seek(fd, 0) != 0) ok = 0;
    int got = vfs_read(fd, buf, sizeof buf);
    if (got != plen) ok = 0;
    for (int i = 0; i < plen && ok; ++i) if (buf[i] != payload[i]) ok = 0;

    uint32_t sz = 0;
    if (vfs_size(fd, &sz) != 0 || sz != (uint32_t)plen) ok = 0;
    if (vfs_close(fd) != 0) ok = 0;
    /* A closed descriptor is no longer usable. */
    if (vfs_read(fd, buf, 1) != -FS_ERR_INVAL) ok = 0;

    if (!ok) { serial_write("[VFS][SELFTEST] FAIL: open/write/read\r\n"); return; }

    /* Missing file, unlink, and listing. */
    if (vfs_open("absent") != -FS_ERR_NOENT) ok = 0;
    if (vfs_unlink("notes.txt") != 0) ok = 0;
    if (vfs_open("notes.txt") != -FS_ERR_NOENT) ok = 0;
    if (!ok) { serial_write("[VFS][SELFTEST] FAIL: unlink/list\r\n"); return; }

    unsigned files = vfs_list(0, 0);
    serial_write("[VFS][SELFTEST] PASS: mounted SimpleFS at /, open/write/read/close via fd, ");
    put_dec(files);
    serial_write(" file(s) remain\r\n");
}

#endif /* VFS_HOST_TEST */
