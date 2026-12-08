/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "block.h"

/* Small freestanding memory helpers (byte loops, matching heap.c's approach so
 * the compiler does not turn them into libcalls to an absent libc). */
static void blk_memcpy(void *dst, const void *src, uint64_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static int blk_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* ---- generic block layer ---- */

void block_device_init(struct block_device *dev, const char *name,
                       uint32_t block_size, uint64_t block_count,
                       const struct block_ops *ops, void *backend)
{
    dev->name = name;
    dev->block_size = block_size;
    dev->block_count = block_count;
    dev->ops = ops;
    dev->backend = backend;
    dev->stats.reads = 0;
    dev->stats.writes = 0;
    dev->stats.read_blocks = 0;
    dev->stats.write_blocks = 0;
    dev->stats.errors = 0;
}

/* Validate [lba, lba+count) against the device. Overflow-safe: because lba is
 * first checked < block_count, block_count-lba does not underflow, and the sum
 * lba+count is bounded by block_count so it cannot wrap. */
static enum block_result block_check(const struct block_device *dev,
                                     uint64_t lba, uint64_t count,
                                     const void *buf)
{
    if (!dev || !dev->ops || !buf || count == 0)
        return BLOCK_ERR_PARAM;
    if (lba >= dev->block_count || count > dev->block_count - lba)
        return BLOCK_ERR_RANGE;
    return BLOCK_OK;
}

enum block_result block_read(struct block_device *dev, uint64_t lba,
                             uint64_t count, void *buf)
{
    enum block_result r = block_check(dev, lba, count, buf);
    if (r != BLOCK_OK) { if (dev) dev->stats.errors++; return r; }
    if (!dev->ops->read) { dev->stats.errors++; return BLOCK_ERR_IO; }
    if (dev->ops->read(dev, lba, count, buf) != 0) {
        dev->stats.errors++;
        return BLOCK_ERR_IO;
    }
    dev->stats.reads++;
    dev->stats.read_blocks += count;
    return BLOCK_OK;
}

enum block_result block_write(struct block_device *dev, uint64_t lba,
                              uint64_t count, const void *buf)
{
    enum block_result r = block_check(dev, lba, count, buf);
    if (r != BLOCK_OK) { if (dev) dev->stats.errors++; return r; }
    if (!dev->ops->write) { dev->stats.errors++; return BLOCK_ERR_IO; }
    if (dev->ops->write(dev, lba, count, buf) != 0) {
        dev->stats.errors++;
        return BLOCK_ERR_IO;
    }
    dev->stats.writes++;
    dev->stats.write_blocks += count;
    return BLOCK_OK;
}

uint64_t block_capacity_bytes(const struct block_device *dev)
{
    if (!dev) return 0;
    return (uint64_t)dev->block_size * dev->block_count;
}

const char *block_strerror(enum block_result r)
{
    switch (r) {
    case BLOCK_OK:          return "ok";
    case BLOCK_ERR_PARAM:   return "invalid parameter";
    case BLOCK_ERR_RANGE:   return "block out of range";
    case BLOCK_ERR_IO:      return "backend I/O error";
    case BLOCK_ERR_NOSPACE: return "device registry full";
    case BLOCK_ERR_EXISTS:  return "device name already registered";
    }
    return "unknown";
}

/* ---- device registry ---- */

static struct block_device *g_devs[BLOCK_MAX_DEVICES];
static unsigned g_dev_count;

enum block_result block_register(struct block_device *dev)
{
    if (!dev || !dev->name || !dev->ops)
        return BLOCK_ERR_PARAM;
    if (block_find(dev->name))
        return BLOCK_ERR_EXISTS;
    if (g_dev_count >= BLOCK_MAX_DEVICES)
        return BLOCK_ERR_NOSPACE;
    g_devs[g_dev_count++] = dev;
    return BLOCK_OK;
}

unsigned block_device_count(void) { return g_dev_count; }

struct block_device *block_get(unsigned index)
{
    return index < g_dev_count ? g_devs[index] : 0;
}

struct block_device *block_find(const char *name)
{
    if (!name) return 0;
    for (unsigned i = 0; i < g_dev_count; ++i)
        if (blk_streq(g_devs[i]->name, name))
            return g_devs[i];
    return 0;
}

void block_registry_reset(void)
{
    for (unsigned i = 0; i < BLOCK_MAX_DEVICES; ++i)
        g_devs[i] = 0;
    g_dev_count = 0;
}

/* ---- RAM disk backend ---- */

static int ramdisk_read(struct block_device *dev, uint64_t lba, uint64_t count,
                        void *buf)
{
    struct ramdisk *rd = (struct ramdisk *)dev->backend;
    uint64_t off = lba * dev->block_size;
    uint64_t len = count * dev->block_size;
    blk_memcpy(buf, rd->backing + off, len);
    return 0;
}

static int ramdisk_write(struct block_device *dev, uint64_t lba, uint64_t count,
                         const void *buf)
{
    struct ramdisk *rd = (struct ramdisk *)dev->backend;
    uint64_t off = lba * dev->block_size;
    uint64_t len = count * dev->block_size;
    blk_memcpy(rd->backing + off, buf, len);
    return 0;
}

static const struct block_ops ramdisk_ops = {
    .read = ramdisk_read,
    .write = ramdisk_write,
};

void ramdisk_init(struct ramdisk *rd, const char *name, void *backing,
                  uint32_t block_size, uint64_t block_count)
{
    rd->backing = (uint8_t *)backing;
    rd->bytes = (uint64_t)block_size * block_count;
    block_device_init(&rd->dev, name, block_size, block_count,
                      &ramdisk_ops, rd);
}

/* ---- write-through LRU block cache ---- */

unsigned block_cache_init(struct block_cache *c, struct block_device *dev,
                          struct block_cache_line *lines, unsigned nlines,
                          void *arena, uint64_t arena_bytes)
{
    c->dev = dev;
    c->block_size = dev ? dev->block_size : 0;
    c->lines = lines;
    c->clock = 0;
    c->stats.hits = 0;
    c->stats.misses = 0;
    c->stats.evictions = 0;
    c->stats.writethroughs = 0;
    c->nlines = 0;
    if (!dev || c->block_size == 0 || !lines || !arena)
        return 0;

    uint64_t by_arena = arena_bytes / c->block_size;
    unsigned usable = nlines;
    if (by_arena < usable) usable = (unsigned)by_arena;

    uint8_t *base = (uint8_t *)arena;
    for (unsigned i = 0; i < usable; ++i) {
        lines[i].lba = 0;
        lines[i].lru = 0;
        lines[i].valid = 0;
        lines[i].data = base + (uint64_t)i * c->block_size;
    }
    c->nlines = usable;
    return usable;
}

/* Return the line currently holding `lba`, or NULL. */
static struct block_cache_line *cache_lookup(struct block_cache *c, uint64_t lba)
{
    for (unsigned i = 0; i < c->nlines; ++i)
        if (c->lines[i].valid && c->lines[i].lba == lba)
            return &c->lines[i];
    return 0;
}

/* Pick a line to (re)use: first an invalid one, else the least-recently-used.
 * Counts an eviction when a valid line is displaced. */
static struct block_cache_line *cache_victim(struct block_cache *c)
{
    struct block_cache_line *lru = 0;
    for (unsigned i = 0; i < c->nlines; ++i) {
        if (!c->lines[i].valid)
            return &c->lines[i];
        if (!lru || c->lines[i].lru < lru->lru)
            lru = &c->lines[i];
    }
    if (lru && lru->valid)
        c->stats.evictions++;
    return lru;
}

enum block_result block_cache_read(struct block_cache *c, uint64_t lba, void *buf)
{
    if (!c || c->nlines == 0 || !buf)
        return BLOCK_ERR_PARAM;

    struct block_cache_line *ln = cache_lookup(c, lba);
    if (ln) {
        blk_memcpy(buf, ln->data, c->block_size);
        ln->lru = ++c->clock;
        c->stats.hits++;
        return BLOCK_OK;
    }

    c->stats.misses++;
    ln = cache_victim(c);
    if (!ln) return BLOCK_ERR_PARAM;
    enum block_result r = block_read(c->dev, lba, 1, ln->data);
    if (r != BLOCK_OK) { ln->valid = 0; return r; }
    ln->lba = lba;
    ln->valid = 1;
    ln->lru = ++c->clock;
    blk_memcpy(buf, ln->data, c->block_size);
    return BLOCK_OK;
}

enum block_result block_cache_write(struct block_cache *c, uint64_t lba,
                                    const void *buf)
{
    if (!c || c->nlines == 0 || !buf)
        return BLOCK_ERR_PARAM;

    /* Write through first; only cache the block once the device has it. */
    enum block_result r = block_write(c->dev, lba, 1, buf);
    if (r != BLOCK_OK)
        return r;
    c->stats.writethroughs++;

    struct block_cache_line *ln = cache_lookup(c, lba);
    if (!ln) {
        ln = cache_victim(c);
        if (!ln) return BLOCK_OK; /* wrote to device; just not cached */
        ln->lba = lba;
        ln->valid = 1;
    }
    blk_memcpy(ln->data, buf, c->block_size);
    ln->lru = ++c->clock;
    return BLOCK_OK;
}

/* ===================================================================== */
/* Kernel glue: allocates real memory, registers a RAM disk, runs a boot   */
/* self-test, and prints results. Excluded from the host unit-test build.  */
/* ===================================================================== */
#ifndef BLOCK_HOST_TEST

#include "serial.h"
#include "heap.h"

static int blk_memeq(const void *a, const void *b, uint64_t n)
{
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (uint64_t i = 0; i < n; ++i)
        if (x[i] != y[i]) return 0;
    return 1;
}

/* Boot RAM disk geometry: 512-byte sectors, 512 sectors = 256 KiB. */
#define BLK_BOOT_BSIZE 512u
#define BLK_BOOT_COUNT 512u
#define BLK_CACHE_LINES 16u

static struct ramdisk          g_ram0;
static struct block_cache      g_ram0_cache;
static struct block_cache_line g_ram0_lines[BLK_CACHE_LINES];

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

/* Fill a block-sized buffer with a byte pattern derived from `seed`. */
static void fill_pattern(uint8_t *buf, uint32_t n, uint64_t seed)
{
    for (uint32_t i = 0; i < n; ++i)
        buf[i] = (uint8_t)((seed * 1103515245u + i * 12345u + 7u) & 0xff);
}

void block_selftest(void)
{
    struct block_device *dev = block_find("ram0");
    if (!dev) {
        serial_write("[BLOCK][SELFTEST] FAIL: ram0 not registered\r\n");
        return;
    }

    uint32_t bs = dev->block_size;
    uint8_t *wbuf = (uint8_t *)kmalloc(bs);
    uint8_t *rbuf = (uint8_t *)kmalloc(bs);
    if (!wbuf || !rbuf) {
        serial_write("[BLOCK][SELFTEST] FAIL: scratch alloc\r\n");
        return;
    }

    int ok = 1;

    /* 1. Direct write/read round-trip over a spread of blocks. */
    const uint64_t probe[] = { 0, 1, 7, 42, BLK_BOOT_COUNT - 1 };
    for (unsigned i = 0; i < sizeof probe / sizeof probe[0]; ++i) {
        fill_pattern(wbuf, bs, probe[i] + 1);
        if (block_write(dev, probe[i], 1, wbuf) != BLOCK_OK) ok = 0;
        for (uint32_t b = 0; b < bs; ++b) rbuf[b] = 0;
        if (block_read(dev, probe[i], 1, rbuf) != BLOCK_OK) ok = 0;
        if (!blk_memeq(wbuf, rbuf, bs)) ok = 0;
    }
    if (!ok) { serial_write("[BLOCK][SELFTEST] FAIL: ramdisk round-trip\r\n"); return; }

    /* 2. Bounds and parameter validation must be rejected. */
    if (block_read(dev, BLK_BOOT_COUNT, 1, rbuf) != BLOCK_ERR_RANGE) ok = 0;   /* past end */
    if (block_read(dev, BLK_BOOT_COUNT - 1, 2, rbuf) != BLOCK_ERR_RANGE) ok = 0;/* straddles end */
    if (block_read(dev, 0, 0, rbuf) != BLOCK_ERR_PARAM) ok = 0;                 /* zero count */
    if (block_read(dev, 0, 1, 0) != BLOCK_ERR_PARAM) ok = 0;                    /* null buffer */
    if (!ok) { serial_write("[BLOCK][SELFTEST] FAIL: validation\r\n"); return; }

    /* 3. Cache: write-through visibility and hit/miss behaviour. */
    uint64_t arena_bytes = (uint64_t)BLK_CACHE_LINES * bs;
    void *arena = kmalloc(arena_bytes);
    if (!arena) { serial_write("[BLOCK][SELFTEST] FAIL: cache arena alloc\r\n"); return; }
    unsigned nlines = block_cache_init(&g_ram0_cache, dev, g_ram0_lines,
                                       BLK_CACHE_LINES, arena, arena_bytes);
    if (nlines != BLK_CACHE_LINES) { serial_write("[BLOCK][SELFTEST] FAIL: cache init\r\n"); return; }

    /* Write a block through the cache, then read the raw device: write-through
     * means the device already holds the new data. */
    fill_pattern(wbuf, bs, 0xBEEF);
    if (block_cache_write(&g_ram0_cache, 100, wbuf) != BLOCK_OK) ok = 0;
    for (uint32_t b = 0; b < bs; ++b) rbuf[b] = 0;
    if (block_read(dev, 100, 1, rbuf) != BLOCK_OK) ok = 0;
    if (!blk_memeq(wbuf, rbuf, bs)) ok = 0;
    if (!ok) { serial_write("[BLOCK][SELFTEST] FAIL: write-through\r\n"); return; }

    /* First read of block 100 is a hit (just written); a fresh block is a miss
     * then a hit on the second read. */
    uint64_t miss0 = g_ram0_cache.stats.misses;
    uint64_t hit0  = g_ram0_cache.stats.hits;
    if (block_cache_read(&g_ram0_cache, 100, rbuf) != BLOCK_OK) ok = 0;
    if (!blk_memeq(wbuf, rbuf, bs)) ok = 0;
    if (g_ram0_cache.stats.hits != hit0 + 1) ok = 0;     /* hit */
    if (block_cache_read(&g_ram0_cache, 200, rbuf) != BLOCK_OK) ok = 0; /* miss */
    if (block_cache_read(&g_ram0_cache, 200, rbuf) != BLOCK_OK) ok = 0; /* hit */
    if (g_ram0_cache.stats.misses != miss0 + 1) ok = 0;
    if (!ok) { serial_write("[BLOCK][SELFTEST] FAIL: cache hit/miss\r\n"); return; }

    /* 4. Eviction: touch more distinct blocks than the cache has lines, then
     * confirm every block still reads back correctly (through re-fetch). */
    for (uint64_t lba = 0; lba < BLK_CACHE_LINES * 3; ++lba) {
        fill_pattern(wbuf, bs, lba + 1);
        if (block_cache_write(&g_ram0_cache, lba, wbuf) != BLOCK_OK) ok = 0;
    }
    for (uint64_t lba = 0; lba < BLK_CACHE_LINES * 3; ++lba) {
        fill_pattern(wbuf, bs, lba + 1);
        if (block_cache_read(&g_ram0_cache, lba, rbuf) != BLOCK_OK) ok = 0;
        if (!blk_memeq(wbuf, rbuf, bs)) ok = 0;
    }
    if (g_ram0_cache.stats.evictions == 0) ok = 0; /* must have evicted */
    if (!ok) { serial_write("[BLOCK][SELFTEST] FAIL: eviction\r\n"); return; }

    serial_write("[BLOCK][SELFTEST] PASS: dev=ram0 ");
    put_dec(bs);
    serial_write("x");
    put_dec(dev->block_count);
    serial_write(" (");
    put_dec(block_capacity_bytes(dev) >> 10);
    serial_write(" KiB), cache ");
    put_dec(nlines);
    serial_write(" lines, hits=");
    put_dec(g_ram0_cache.stats.hits);
    serial_write(" misses=");
    put_dec(g_ram0_cache.stats.misses);
    serial_write(" evictions=");
    put_dec(g_ram0_cache.stats.evictions);
    serial_write("\r\n");
}

void block_init(void)
{
    serial_write("[BLOCK] Initializing block storage layer\r\n");
    block_registry_reset();

    uint64_t backing_bytes = (uint64_t)BLK_BOOT_BSIZE * BLK_BOOT_COUNT;
    void *backing = kzalloc(backing_bytes);
    if (!backing) {
        serial_write("[BLOCK][FATAL] RAM disk backing allocation failed\r\n");
        return;
    }

    ramdisk_init(&g_ram0, "ram0", backing, BLK_BOOT_BSIZE, BLK_BOOT_COUNT);
    enum block_result r = block_register(&g_ram0.dev);
    if (r != BLOCK_OK) {
        serial_write("[BLOCK][FATAL] ram0 register: ");
        serial_write(block_strerror(r));
        serial_write("\r\n");
        return;
    }

    serial_write("[BLOCK] registered ram0 (");
    put_dec(block_capacity_bytes(&g_ram0.dev) >> 10);
    serial_write(" KiB RAM disk), ");
    put_dec(block_device_count());
    serial_write(" device(s)\r\n");

    block_selftest();
}

#endif /* BLOCK_HOST_TEST */
