/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "simplefs.h"

_Static_assert(sizeof(struct sfs_superblock) == 32, "superblock layout");
_Static_assert(sizeof(struct sfs_inode) == SFS_INODE_SIZE, "inode layout");

/* ---- small freestanding helpers (byte loops; no libc in the kernel) ---- */

static void sfs_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static void sfs_memset(void *dst, uint8_t v, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = v;
}

static uint32_t sfs_strnlen(const char *s, uint32_t max)
{
    uint32_t i = 0;
    while (i < max && s[i]) i++;
    return i;
}

static int sfs_name_eq(const char *a, const char *b)
{
    uint32_t i = 0;
    for (; i < SFS_NAME_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 1;
}

/* ---- block helpers (one 512-byte block at a time) ---- */

static enum fs_result rd_block(struct block_device *dev, uint32_t blk, void *buf)
{
    return block_read(dev, blk, 1, buf) == BLOCK_OK ? FS_OK : FS_ERR_IO;
}

static enum fs_result wr_block(struct block_device *dev, uint32_t blk, const void *buf)
{
    return block_write(dev, blk, 1, buf) == BLOCK_OK ? FS_OK : FS_ERR_IO;
}

/* ---- inode table access ---- */

static enum fs_result read_inode(struct simplefs *fs, uint32_t ino,
                                 struct sfs_inode *out)
{
    if (ino >= fs->sb.inode_count) return FS_ERR_INVAL;
    uint32_t blk = fs->sb.inode_start + ino / SFS_INODES_PER_BLOCK;
    uint32_t off = (ino % SFS_INODES_PER_BLOCK) * SFS_INODE_SIZE;
    uint8_t buf[SFS_BLOCK_SIZE];
    enum fs_result r = rd_block(fs->dev, blk, buf);
    if (r != FS_OK) return r;
    sfs_memcpy(out, buf + off, SFS_INODE_SIZE);
    return FS_OK;
}

static enum fs_result write_inode(struct simplefs *fs, uint32_t ino,
                                  const struct sfs_inode *in)
{
    if (ino >= fs->sb.inode_count) return FS_ERR_INVAL;
    uint32_t blk = fs->sb.inode_start + ino / SFS_INODES_PER_BLOCK;
    uint32_t off = (ino % SFS_INODES_PER_BLOCK) * SFS_INODE_SIZE;
    uint8_t buf[SFS_BLOCK_SIZE];
    enum fs_result r = rd_block(fs->dev, blk, buf);
    if (r != FS_OK) return r;
    sfs_memcpy(buf + off, in, SFS_INODE_SIZE);
    return wr_block(fs->dev, blk, buf);
}

/* ---- data-block allocation bitmap (bit d <-> data block d) ---- */

static enum fs_result bitmap_set(struct simplefs *fs, uint32_t d, int value)
{
    uint32_t byte = d / 8u;
    uint32_t bit = d % 8u;
    uint32_t blk = fs->sb.bitmap_start + byte / SFS_BLOCK_SIZE;
    uint32_t boff = byte % SFS_BLOCK_SIZE;
    uint8_t buf[SFS_BLOCK_SIZE];
    enum fs_result r = rd_block(fs->dev, blk, buf);
    if (r != FS_OK) return r;
    if (value) buf[boff] |= (uint8_t)(1u << bit);
    else       buf[boff] &= (uint8_t)~(1u << bit);
    return wr_block(fs->dev, blk, buf);
}

/* Allocate one free data block. On success returns FS_OK and stores the
 * absolute device block number in *abs_out. Returns FS_ERR_NOSPACE if full. */
static enum fs_result bitmap_alloc(struct simplefs *fs, uint32_t *abs_out)
{
    uint8_t buf[SFS_BLOCK_SIZE];
    for (uint32_t d = 0; d < fs->data_blocks; ) {
        uint32_t byte = d / 8u;
        uint32_t blk = fs->sb.bitmap_start + byte / SFS_BLOCK_SIZE;
        enum fs_result r = rd_block(fs->dev, blk, buf);
        if (r != FS_OK) return r;
        /* Scan the rest of this bitmap block. */
        uint32_t base_byte = (byte / SFS_BLOCK_SIZE) * SFS_BLOCK_SIZE;
        for (uint32_t bo = byte - base_byte; bo < SFS_BLOCK_SIZE && d < fs->data_blocks; ++bo) {
            uint8_t b = buf[bo];
            if (b != 0xff) {
                for (uint32_t bit = 0; bit < 8u; ++bit) {
                    uint32_t dd = (base_byte + bo) * 8u + bit;
                    if (dd >= fs->data_blocks) break;
                    if (!(b & (1u << bit))) {
                        buf[bo] = (uint8_t)(b | (1u << bit));
                        r = wr_block(fs->dev, blk, buf);
                        if (r != FS_OK) return r;
                        *abs_out = fs->sb.data_start + dd;
                        return FS_OK;
                    }
                }
            }
            d = (base_byte + bo + 1) * 8u;
        }
    }
    return FS_ERR_NOSPACE;
}

static enum fs_result bitmap_free_abs(struct simplefs *fs, uint32_t absblk)
{
    if (absblk < fs->sb.data_start) return FS_ERR_INVAL;
    uint32_t d = absblk - fs->sb.data_start;
    if (d >= fs->data_blocks) return FS_ERR_INVAL;
    return bitmap_set(fs, d, 0);
}

/* ---- public API ---- */

const char *fs_strerror(enum fs_result r)
{
    switch (r) {
    case FS_OK:               return "ok";
    case FS_ERR_IO:           return "block I/O error";
    case FS_ERR_INVAL:        return "invalid argument";
    case FS_ERR_NOENT:        return "no such file";
    case FS_ERR_EXIST:        return "file exists";
    case FS_ERR_NOSPACE:      return "no space";
    case FS_ERR_NAMETOOLONG:  return "name too long";
    case FS_ERR_RANGE:        return "offset out of range";
    }
    return "unknown";
}

enum fs_result simplefs_format(struct block_device *dev, uint32_t inode_count)
{
    if (!dev || dev->block_size != SFS_BLOCK_SIZE || inode_count == 0)
        return FS_ERR_INVAL;

    uint32_t total = (uint32_t)dev->block_count;
    uint32_t inode_blocks = (inode_count + SFS_INODES_PER_BLOCK - 1) / SFS_INODES_PER_BLOCK;
    uint32_t inode_start = 1;
    if (inode_start + inode_blocks >= total) return FS_ERR_NOSPACE;

    uint32_t avail = total - inode_start - inode_blocks;
    uint32_t bits_per_block = SFS_BLOCK_SIZE * 8u;
    uint32_t bitmap_blocks = (avail + bits_per_block - 1) / bits_per_block;
    if (bitmap_blocks >= avail) return FS_ERR_NOSPACE;

    uint32_t bitmap_start = inode_start + inode_blocks;
    uint32_t data_start = bitmap_start + bitmap_blocks;
    if (data_start >= total) return FS_ERR_NOSPACE;

    uint8_t buf[SFS_BLOCK_SIZE];

    /* Superblock. */
    struct sfs_superblock sb = {
        .magic = SFS_MAGIC,
        .version = SFS_VERSION,
        .block_size = SFS_BLOCK_SIZE,
        .total_blocks = total,
        .inode_count = inode_count,
        .inode_start = inode_start,
        .bitmap_start = bitmap_start,
        .data_start = data_start,
    };
    sfs_memset(buf, 0, SFS_BLOCK_SIZE);
    sfs_memcpy(buf, &sb, sizeof sb);
    enum fs_result r = wr_block(dev, 0, buf);
    if (r != FS_OK) return r;

    /* Zero the inode table (all inodes unused) and the bitmap (all free). */
    sfs_memset(buf, 0, SFS_BLOCK_SIZE);
    for (uint32_t b = inode_start; b < bitmap_start; ++b) {
        r = wr_block(dev, b, buf);
        if (r != FS_OK) return r;
    }
    for (uint32_t b = bitmap_start; b < data_start; ++b) {
        r = wr_block(dev, b, buf);
        if (r != FS_OK) return r;
    }
    return FS_OK;
}

enum fs_result simplefs_mount(struct simplefs *fs, struct block_device *dev)
{
    if (!fs || !dev) return FS_ERR_INVAL;
    uint8_t buf[SFS_BLOCK_SIZE];
    enum fs_result r = rd_block(dev, 0, buf);
    if (r != FS_OK) return r;

    struct sfs_superblock sb;
    sfs_memcpy(&sb, buf, sizeof sb);
    if (sb.magic != SFS_MAGIC || sb.version != SFS_VERSION ||
        sb.block_size != SFS_BLOCK_SIZE || dev->block_size != SFS_BLOCK_SIZE)
        return FS_ERR_INVAL;
    if (sb.total_blocks > dev->block_count) return FS_ERR_INVAL;
    if (!(sb.inode_start < sb.bitmap_start && sb.bitmap_start < sb.data_start &&
          sb.data_start < sb.total_blocks))
        return FS_ERR_INVAL;

    fs->dev = dev;
    fs->sb = sb;
    fs->data_blocks = sb.total_blocks - sb.data_start;
    fs->mounted = 1;
    return FS_OK;
}

enum fs_result simplefs_open(struct simplefs *fs, const char *name, uint32_t *ino_out)
{
    if (!fs || !fs->mounted || !name) return FS_ERR_INVAL;
    struct sfs_inode node;
    for (uint32_t ino = 0; ino < fs->sb.inode_count; ++ino) {
        enum fs_result r = read_inode(fs, ino, &node);
        if (r != FS_OK) return r;
        if (node.used && sfs_name_eq(node.name, name)) {
            if (ino_out) *ino_out = ino;
            return FS_OK;
        }
    }
    return FS_ERR_NOENT;
}

enum fs_result simplefs_create(struct simplefs *fs, const char *name)
{
    if (!fs || !fs->mounted || !name || name[0] == '\0') return FS_ERR_INVAL;
    if (sfs_strnlen(name, SFS_NAME_MAX) >= SFS_NAME_MAX) return FS_ERR_NAMETOOLONG;
    if (simplefs_open(fs, name, 0) == FS_OK) return FS_ERR_EXIST;

    struct sfs_inode node;
    for (uint32_t ino = 0; ino < fs->sb.inode_count; ++ino) {
        enum fs_result r = read_inode(fs, ino, &node);
        if (r != FS_OK) return r;
        if (!node.used) {
            sfs_memset(&node, 0, SFS_INODE_SIZE);
            node.used = 1;
            node.size = 0;
            uint32_t len = sfs_strnlen(name, SFS_NAME_MAX - 1);
            sfs_memcpy(node.name, name, len);
            node.name[len] = '\0';
            for (uint32_t k = 0; k < SFS_NDIRECT; ++k)
                node.direct[k] = SFS_NO_BLOCK;
            return write_inode(fs, ino, &node);
        }
    }
    return FS_ERR_NOSPACE;
}

enum fs_result simplefs_unlink(struct simplefs *fs, const char *name)
{
    uint32_t ino;
    enum fs_result r = simplefs_open(fs, name, &ino);
    if (r != FS_OK) return r;

    struct sfs_inode node;
    r = read_inode(fs, ino, &node);
    if (r != FS_OK) return r;

    for (uint32_t k = 0; k < SFS_NDIRECT; ++k) {
        if (node.direct[k] != SFS_NO_BLOCK) {
            enum fs_result fr = bitmap_free_abs(fs, node.direct[k]);
            if (fr != FS_OK) return fr;
            node.direct[k] = SFS_NO_BLOCK;
        }
    }
    sfs_memset(&node, 0, SFS_INODE_SIZE); /* used = 0 */
    return write_inode(fs, ino, &node);
}

enum fs_result simplefs_size(struct simplefs *fs, uint32_t ino, uint32_t *size_out)
{
    if (!fs || !fs->mounted) return FS_ERR_INVAL;
    struct sfs_inode node;
    enum fs_result r = read_inode(fs, ino, &node);
    if (r != FS_OK) return r;
    if (!node.used) return FS_ERR_NOENT;
    if (size_out) *size_out = node.size;
    return FS_OK;
}

enum fs_result simplefs_read(struct simplefs *fs, uint32_t ino, uint32_t off,
                             void *buf, uint32_t n, uint32_t *n_out)
{
    if (n_out) *n_out = 0;
    if (!fs || !fs->mounted || !buf) return FS_ERR_INVAL;

    struct sfs_inode node;
    enum fs_result r = read_inode(fs, ino, &node);
    if (r != FS_OK) return r;
    if (!node.used) return FS_ERR_NOENT;

    if (off >= node.size) return FS_OK; /* nothing to read */
    uint32_t avail = node.size - off;
    if (n > avail) n = avail;

    uint8_t block[SFS_BLOCK_SIZE];
    uint8_t *out = (uint8_t *)buf;
    uint32_t done = 0;
    while (done < n) {
        uint32_t cur = off + done;
        uint32_t k = cur / SFS_BLOCK_SIZE;
        uint32_t boff = cur % SFS_BLOCK_SIZE;
        uint32_t chunk = SFS_BLOCK_SIZE - boff;
        if (chunk > n - done) chunk = n - done;

        if (node.direct[k] == SFS_NO_BLOCK) {
            sfs_memset(out + done, 0, chunk); /* sparse hole reads as zero */
        } else {
            r = rd_block(fs->dev, node.direct[k], block);
            if (r != FS_OK) return r;
            sfs_memcpy(out + done, block + boff, chunk);
        }
        done += chunk;
    }
    if (n_out) *n_out = done;
    return FS_OK;
}

enum fs_result simplefs_write(struct simplefs *fs, uint32_t ino, uint32_t off,
                              const void *buf, uint32_t n, uint32_t *n_out)
{
    if (n_out) *n_out = 0;
    if (!fs || !fs->mounted || !buf) return FS_ERR_INVAL;
    if (off >= SFS_MAX_FILE) return (n == 0) ? FS_OK : FS_ERR_RANGE;

    struct sfs_inode node;
    enum fs_result r = read_inode(fs, ino, &node);
    if (r != FS_OK) return r;
    if (!node.used) return FS_ERR_NOENT;

    if (n > SFS_MAX_FILE - off) n = SFS_MAX_FILE - off; /* clamp to max file */

    uint8_t block[SFS_BLOCK_SIZE];
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t done = 0;
    enum fs_result status = FS_OK;
    while (done < n) {
        uint32_t cur = off + done;
        uint32_t k = cur / SFS_BLOCK_SIZE;
        uint32_t boff = cur % SFS_BLOCK_SIZE;
        uint32_t chunk = SFS_BLOCK_SIZE - boff;
        if (chunk > n - done) chunk = n - done;

        int newly = 0;
        if (node.direct[k] == SFS_NO_BLOCK) {
            uint32_t absblk;
            r = bitmap_alloc(fs, &absblk);
            if (r != FS_OK) { status = r; break; } /* out of space: partial write */
            node.direct[k] = absblk;
            newly = 1;
        }

        if (newly && chunk < SFS_BLOCK_SIZE)
            sfs_memset(block, 0, SFS_BLOCK_SIZE); /* zero the unwritten remainder */
        else if (!newly) {
            r = rd_block(fs->dev, node.direct[k], block);
            if (r != FS_OK) return r;
        }
        sfs_memcpy(block + boff, src + done, chunk);
        r = wr_block(fs->dev, node.direct[k], block);
        if (r != FS_OK) return r;

        done += chunk;
    }

    if (off + done > node.size) node.size = off + done;
    r = write_inode(fs, ino, &node); /* persist size and direct[] */
    if (r != FS_OK) return r;

    if (n_out) *n_out = done;
    return status;
}

unsigned simplefs_list(struct simplefs *fs, fs_dirent_cb cb, void *ctx)
{
    if (!fs || !fs->mounted) return 0;
    unsigned count = 0;
    struct sfs_inode node;
    for (uint32_t ino = 0; ino < fs->sb.inode_count; ++ino) {
        if (read_inode(fs, ino, &node) != FS_OK) break;
        if (!node.used) continue;
        count++;
        if (cb && cb(node.name, node.size, ino, ctx))
            break;
    }
    return count;
}

/* ---- VFS adapter: expose SimpleFS through the generic vfs_fs_ops table ---- */

static enum fs_result v_create(void *fs, const char *name)
{ return simplefs_create((struct simplefs *)fs, name); }
static enum fs_result v_lookup(void *fs, const char *name, uint32_t *ino_out)
{ return simplefs_open((struct simplefs *)fs, name, ino_out); }
static enum fs_result v_read(void *fs, uint32_t ino, uint32_t off, void *buf,
                             uint32_t n, uint32_t *n_out)
{ return simplefs_read((struct simplefs *)fs, ino, off, buf, n, n_out); }
static enum fs_result v_write(void *fs, uint32_t ino, uint32_t off, const void *buf,
                              uint32_t n, uint32_t *n_out)
{ return simplefs_write((struct simplefs *)fs, ino, off, buf, n, n_out); }
static enum fs_result v_unlink(void *fs, const char *name)
{ return simplefs_unlink((struct simplefs *)fs, name); }
static enum fs_result v_size(void *fs, uint32_t ino, uint32_t *size_out)
{ return simplefs_size((struct simplefs *)fs, ino, size_out); }
static unsigned v_list(void *fs, fs_dirent_cb cb, void *ctx)
{ return simplefs_list((struct simplefs *)fs, cb, ctx); }

static const struct vfs_fs_ops g_simplefs_ops = {
    .create = v_create,
    .lookup = v_lookup,
    .read   = v_read,
    .write  = v_write,
    .unlink = v_unlink,
    .size   = v_size,
    .list   = v_list,
};

const struct vfs_fs_ops *simplefs_vfs_ops(void) { return &g_simplefs_ops; }

/* ===================================================================== */
/* Kernel glue: format/mount the RAM disk, run a boot self-test, print.    */
/* Excluded from the host unit-test build by SIMPLEFS_HOST_TEST.           */
/* ===================================================================== */
#ifndef SIMPLEFS_HOST_TEST

#include "serial.h"

static struct simplefs g_rootfs;

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

static void fs_fill(uint8_t *b, uint32_t n, uint64_t seed)
{
    for (uint32_t i = 0; i < n; ++i)
        b[i] = (uint8_t)((seed * 2654435761u + i * 40503u + 17u) & 0xff);
}

static int fs_eq(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) if (a[i] != b[i]) return 0;
    return 1;
}

void simplefs_selftest(void)
{
    struct block_device *dev = block_find("ram0");
    if (!dev) { serial_write("[SIMPLEFS][SELFTEST] FAIL: ram0 not found\r\n"); return; }

    enum fs_result r = simplefs_format(dev, 32);
    if (r != FS_OK) { serial_write("[SIMPLEFS][SELFTEST] FAIL: format\r\n"); return; }
    r = simplefs_mount(&g_rootfs, dev);
    if (r != FS_OK) { serial_write("[SIMPLEFS][SELFTEST] FAIL: mount\r\n"); return; }

    int ok = 1;

    /* 1. Small file within a single block. */
    const char msg[] = "Hello, SimpleFS! stored on ram0 via the block layer.\n";
    uint32_t msglen = (uint32_t)(sizeof msg - 1);
    uint32_t ino, got = 0;
    if (simplefs_create(&g_rootfs, "hello.txt") != FS_OK) ok = 0;
    if (simplefs_open(&g_rootfs, "hello.txt", &ino) != FS_OK) ok = 0;
    if (simplefs_write(&g_rootfs, ino, 0, msg, msglen, &got) != FS_OK || got != msglen) ok = 0;
    char rback[128];
    got = 0;
    if (simplefs_read(&g_rootfs, ino, 0, rback, sizeof rback, &got) != FS_OK) ok = 0;
    if (got != msglen || !fs_eq((const uint8_t *)msg, (const uint8_t *)rback, msglen)) ok = 0;
    if (!ok) { serial_write("[SIMPLEFS][SELFTEST] FAIL: small file round-trip\r\n"); return; }

    /* 2. Larger file spanning several blocks, written at a non-zero, non-aligned
     * offset to exercise read-modify-write and multi-block addressing. */
    static uint8_t wbig[2600];
    static uint8_t rbig[2600];
    fs_fill(wbig, sizeof wbig, 0xFEED);
    uint32_t bino, bgot = 0;
    if (simplefs_create(&g_rootfs, "big.bin") != FS_OK) ok = 0;
    if (simplefs_open(&g_rootfs, "big.bin", &bino) != FS_OK) ok = 0;
    if (simplefs_write(&g_rootfs, bino, 100, wbig, sizeof wbig, &bgot) != FS_OK ||
        bgot != sizeof wbig) ok = 0;
    uint32_t bsize = 0;
    if (simplefs_size(&g_rootfs, bino, &bsize) != FS_OK || bsize != 100 + sizeof wbig) ok = 0;
    bgot = 0;
    if (simplefs_read(&g_rootfs, bino, 100, rbig, sizeof rbig, &bgot) != FS_OK ||
        bgot != sizeof wbig || !fs_eq(wbig, rbig, sizeof wbig)) ok = 0;
    /* The hole [0,100) must read back as zero. */
    uint8_t hole[100];
    uint32_t hgot = 0;
    if (simplefs_read(&g_rootfs, bino, 0, hole, sizeof hole, &hgot) != FS_OK || hgot != 100) ok = 0;
    for (uint32_t i = 0; i < 100; ++i) if (hole[i] != 0) ok = 0;
    if (!ok) { serial_write("[SIMPLEFS][SELFTEST] FAIL: large file / sparse hole\r\n"); return; }

    /* 3. Directory listing and error cases. */
    if (simplefs_list(&g_rootfs, 0, 0) != 2) ok = 0;
    if (simplefs_create(&g_rootfs, "hello.txt") != FS_ERR_EXIST) ok = 0;
    if (simplefs_open(&g_rootfs, "nope", 0) != FS_ERR_NOENT) ok = 0;
    if (!ok) { serial_write("[SIMPLEFS][SELFTEST] FAIL: listing / errors\r\n"); return; }

    /* 4. Unlink frees the file; its blocks are reclaimed. */
    if (simplefs_unlink(&g_rootfs, "hello.txt") != FS_OK) ok = 0;
    if (simplefs_open(&g_rootfs, "hello.txt", 0) != FS_ERR_NOENT) ok = 0;
    if (simplefs_list(&g_rootfs, 0, 0) != 1) ok = 0;
    if (!ok) { serial_write("[SIMPLEFS][SELFTEST] FAIL: unlink\r\n"); return; }

    /* 5. Persistence: a fresh mount of the same device still sees big.bin. */
    struct simplefs again;
    if (simplefs_mount(&again, dev) != FS_OK) ok = 0;
    uint32_t aino, agot = 0;
    if (simplefs_open(&again, "big.bin", &aino) != FS_OK) ok = 0;
    if (simplefs_read(&again, aino, 100, rbig, sizeof rbig, &agot) != FS_OK ||
        agot != sizeof wbig || !fs_eq(wbig, rbig, sizeof wbig)) ok = 0;
    if (!ok) { serial_write("[SIMPLEFS][SELFTEST] FAIL: persistence across remount\r\n"); return; }

    serial_write("[SIMPLEFS][SELFTEST] PASS: formatted ram0, wrote/read ");
    put_dec(msglen + sizeof wbig);
    serial_write(" bytes across ");
    put_dec(simplefs_list(&again, 0, 0));
    serial_write(" file(s), persisted across remount\r\n");
}

#endif /* SIMPLEFS_HOST_TEST */
