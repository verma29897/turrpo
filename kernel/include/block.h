/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_BLOCK_H
#define TURRPO_BLOCK_H

#include <stdint.h>

#define BLOCK_MAX_DEVICES 8

enum block_result {
    BLOCK_OK = 0,
    BLOCK_ERR_PARAM,   /* null device/buffer, or zero-length request */
    BLOCK_ERR_RANGE,   /* [lba, lba+count) is outside the device */
    BLOCK_ERR_IO,      /* the backend driver reported a failure */
    BLOCK_ERR_NOSPACE, /* device registry is full */
    BLOCK_ERR_EXISTS   /* a device with that name is already registered */
};

struct block_device;

/* Backend driver operations. lba/count are already validated by the block layer
 * when these are called: the driver may assume [lba, lba+count) is in range and
 * that buf is non-null. Each returns 0 on success, non-zero on I/O failure. */
struct block_ops {
    int (*read)(struct block_device *dev, uint64_t lba, uint64_t count, void *buf);
    int (*write)(struct block_device *dev, uint64_t lba, uint64_t count, const void *buf);
};

struct block_stats {
    uint64_t reads;        /* successful block_read calls */
    uint64_t writes;       /* successful block_write calls */
    uint64_t read_blocks;  /* blocks transferred by successful reads */
    uint64_t write_blocks; /* blocks transferred by successful writes */
    uint64_t errors;       /* requests rejected or failed */
};

struct block_device {
    const char             *name;
    uint32_t                block_size;  /* bytes per block (sector), e.g. 512 */
    uint64_t                block_count; /* number of blocks on the device */
    const struct block_ops *ops;
    void                   *backend;     /* driver private data */
    struct block_stats      stats;
};

/* ---- generic block layer (validated dispatch + registry) ---- */

void block_device_init(struct block_device *dev, const char *name,
                       uint32_t block_size, uint64_t block_count,
                       const struct block_ops *ops, void *backend);

/* Validated I/O. Checks the device, the buffer, and that the whole range lies
 * within the device before dispatching to the backend; updates stats. */
enum block_result block_read(struct block_device *dev, uint64_t lba,
                             uint64_t count, void *buf);
enum block_result block_write(struct block_device *dev, uint64_t lba,
                              uint64_t count, const void *buf);

uint64_t    block_capacity_bytes(const struct block_device *dev);
const char *block_strerror(enum block_result r);

/* Device registry. */
enum block_result    block_register(struct block_device *dev);
unsigned             block_device_count(void);
struct block_device *block_get(unsigned index);        /* NULL if out of range */
struct block_device *block_find(const char *name);     /* NULL if not found */
void                 block_registry_reset(void);       /* clears the table */

/* ---- RAM disk backend ---- */

struct ramdisk {
    uint8_t            *backing; /* block_size * block_count bytes, caller-owned */
    uint64_t            bytes;
    struct block_device dev;
};

/* Wire `rd` as a block device named `name` over `backing`, which must be at
 * least block_size*block_count bytes. Does not register it. */
void ramdisk_init(struct ramdisk *rd, const char *name, void *backing,
                  uint32_t block_size, uint64_t block_count);

/* ---- write-through LRU block cache ---- */

struct block_cache_line {
    uint64_t lba;
    uint64_t lru;   /* access clock; larger = more recently used */
    int      valid;
    uint8_t *data;  /* block_size bytes inside the caller's arena */
};

struct block_cache_stats {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint64_t writethroughs;
};

struct block_cache {
    struct block_device     *dev;
    uint32_t                 block_size;
    unsigned                 nlines;
    struct block_cache_line *lines; /* caller-owned table, >= nlines entries */
    uint64_t                 clock;
    struct block_cache_stats stats;
};

/* Carve `arena`/`arena_bytes` into single-block cache lines (one device block
 * each) recorded in `lines` (caller storage for at least `nlines` entries). The
 * usable line count is min(nlines, arena_bytes/block_size). Returns that count,
 * or 0 if nothing fits. Fully associative, LRU eviction, write-through. */
unsigned block_cache_init(struct block_cache *c, struct block_device *dev,
                          struct block_cache_line *lines, unsigned nlines,
                          void *arena, uint64_t arena_bytes);

/* Read or write exactly one block through the cache. */
enum block_result block_cache_read(struct block_cache *c, uint64_t lba, void *buf);
enum block_result block_cache_write(struct block_cache *c, uint64_t lba, const void *buf);

/* ---- kernel glue (excluded from the host build by BLOCK_HOST_TEST) ---- */

void block_init(void);     /* allocate a RAM disk + cache, register, self-test */
void block_selftest(void); /* prints [BLOCK][SELFTEST] PASS or FAIL */

#endif /* TURRPO_BLOCK_H */
