/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "block.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("  FAIL (line %d): %s\n", __LINE__, (msg));             \
        }                                                                  \
    } while (0)

#define BS 512u
#define NB 64u /* blocks on the test RAM disk */

/* A failure-injecting backend: forwards to a RAM disk but can be told to fail. */
struct faildev { struct ramdisk rd; int fail; };

static struct faildev *g_fd;

static int fail_read(struct block_device *dev, uint64_t lba, uint64_t count, void *buf)
{
    if (g_fd->fail) return -1;
    (void)dev;
    memcpy(buf, g_fd->rd.backing + lba * BS, count * BS);
    return 0;
}
static int fail_write(struct block_device *dev, uint64_t lba, uint64_t count, const void *buf)
{
    if (g_fd->fail) return -1;
    (void)dev;
    memcpy(g_fd->rd.backing + lba * BS, buf, count * BS);
    return 0;
}
static const struct block_ops fail_ops = { .read = fail_read, .write = fail_write };

static void fill(uint8_t *b, uint64_t seed)
{
    for (uint32_t i = 0; i < BS; ++i)
        b[i] = (uint8_t)((seed * 2654435761u + i) & 0xff);
}

static void test_ramdisk_roundtrip(void)
{
    printf("[test] RAM disk write/read round-trip and stats\n");
    uint8_t *backing = calloc(NB, BS);
    struct ramdisk rd;
    ramdisk_init(&rd, "t0", backing, BS, NB);

    CHECK(block_capacity_bytes(&rd.dev) == (uint64_t)BS * NB, "capacity bytes");

    uint8_t w[BS], r[BS];
    fill(w, 123);
    CHECK(block_write(&rd.dev, 5, 1, w) == BLOCK_OK, "write ok");
    memset(r, 0, BS);
    CHECK(block_read(&rd.dev, 5, 1, r) == BLOCK_OK, "read ok");
    CHECK(memcmp(w, r, BS) == 0, "data round-trips");

    /* Multi-block transfer. */
    uint8_t w2[BS * 3], r2[BS * 3];
    for (int i = 0; i < 3; ++i) fill(w2 + i * BS, 900 + i);
    CHECK(block_write(&rd.dev, 10, 3, w2) == BLOCK_OK, "multi-block write");
    CHECK(block_read(&rd.dev, 10, 3, r2) == BLOCK_OK, "multi-block read");
    CHECK(memcmp(w2, r2, BS * 3) == 0, "multi-block round-trips");

    CHECK(rd.dev.stats.writes == 2, "write count");
    CHECK(rd.dev.stats.reads == 2, "read count");
    CHECK(rd.dev.stats.read_blocks == 4, "read block count");
    CHECK(rd.dev.stats.write_blocks == 4, "write block count");
    free(backing);
}

static void test_validation(void)
{
    printf("[test] request validation (range, overflow, params)\n");
    uint8_t *backing = calloc(NB, BS);
    struct ramdisk rd;
    ramdisk_init(&rd, "t0", backing, BS, NB);
    uint8_t b[BS];

    CHECK(block_read(&rd.dev, NB, 1, b) == BLOCK_ERR_RANGE, "lba == count rejected");
    CHECK(block_read(&rd.dev, NB + 10, 1, b) == BLOCK_ERR_RANGE, "lba past end rejected");
    CHECK(block_read(&rd.dev, NB - 1, 2, b) == BLOCK_ERR_RANGE, "straddling end rejected");
    CHECK(block_read(&rd.dev, 0, 0, b) == BLOCK_ERR_PARAM, "zero count rejected");
    CHECK(block_read(&rd.dev, 0, 1, NULL) == BLOCK_ERR_PARAM, "null buffer rejected");
    CHECK(block_read(NULL, 0, 1, b) == BLOCK_ERR_PARAM, "null device rejected");
    /* Overflow: a huge count must not wrap past the range check. */
    CHECK(block_read(&rd.dev, 1, 0xffffffffffffffffULL, b) == BLOCK_ERR_RANGE, "count overflow rejected");
    /* The last few blocks (right at the boundary) are valid. */
    CHECK(block_read(&rd.dev, NB - 1, 1, b) == BLOCK_OK, "last block valid");
    /* Six rejections land on this device; the null-device call has no counter
     * to charge, so it is not counted here. */
    CHECK(rd.dev.stats.errors == 6, "errors counted");
    free(backing);
}

static void test_registry(void)
{
    printf("[test] device registry: register/find/get/limits\n");
    block_registry_reset();
    CHECK(block_device_count() == 0, "empty after reset");
    CHECK(block_find("nope") == NULL, "find on empty");
    CHECK(block_get(0) == NULL, "get on empty");

    static struct ramdisk disks[BLOCK_MAX_DEVICES + 2];
    static uint8_t backing[BLOCK_MAX_DEVICES + 2][BS];
    static const char *names[] = { "d0","d1","d2","d3","d4","d5","d6","d7","d8","d9" };

    for (unsigned i = 0; i < BLOCK_MAX_DEVICES; ++i) {
        ramdisk_init(&disks[i], names[i], backing[i], BS, 1);
        CHECK(block_register(&disks[i].dev) == BLOCK_OK, "register within capacity");
    }
    CHECK(block_device_count() == BLOCK_MAX_DEVICES, "count at capacity");

    /* Duplicate name rejected. */
    ramdisk_init(&disks[BLOCK_MAX_DEVICES], "d0", backing[BLOCK_MAX_DEVICES], BS, 1);
    CHECK(block_register(&disks[BLOCK_MAX_DEVICES].dev) == BLOCK_ERR_EXISTS, "duplicate name rejected");

    /* One more distinct name overflows the table. */
    ramdisk_init(&disks[BLOCK_MAX_DEVICES + 1], "dX", backing[BLOCK_MAX_DEVICES + 1], BS, 1);
    CHECK(block_register(&disks[BLOCK_MAX_DEVICES + 1].dev) == BLOCK_ERR_NOSPACE, "registry full rejected");

    CHECK(block_find("d3") == &disks[3].dev, "find returns the device");
    CHECK(block_get(0) == &disks[0].dev, "get by index");
    CHECK(block_get(BLOCK_MAX_DEVICES) == NULL, "get out of range");
    block_registry_reset();
    CHECK(block_device_count() == 0, "empty after second reset");
}

static void test_cache_hit_miss_writethrough(void)
{
    printf("[test] cache hit/miss and write-through\n");
    uint8_t *backing = calloc(NB, BS);
    struct ramdisk rd;
    ramdisk_init(&rd, "t0", backing, BS, NB);

    enum { LINES = 4 };
    struct block_cache_line lines[LINES];
    uint8_t arena[LINES * BS];
    struct block_cache c;
    unsigned n = block_cache_init(&c, &rd.dev, lines, LINES, arena, sizeof arena);
    CHECK(n == LINES, "cache init uses all lines");

    uint8_t w[BS], r[BS];
    fill(w, 55);
    /* Write-through: device holds the data immediately. */
    CHECK(block_cache_write(&c, 3, w) == BLOCK_OK, "cache write");
    CHECK(block_read(&rd.dev, 3, 1, r) == BLOCK_OK, "raw device read");
    CHECK(memcmp(w, r, BS) == 0, "write-through visible on device");
    CHECK(c.stats.writethroughs == 1, "write-through counted");

    /* Read of the just-written block is a hit. */
    CHECK(block_cache_read(&c, 3, r) == BLOCK_OK, "cached read");
    CHECK(memcmp(w, r, BS) == 0, "cached read data");
    CHECK(c.stats.hits == 1 && c.stats.misses == 0, "hit, no miss");

    /* First read of a fresh block misses, second hits. */
    fill(w, 99);
    block_write(&rd.dev, 9, 1, w); /* seed the device behind the cache */
    CHECK(block_cache_read(&c, 9, r) == BLOCK_OK, "miss read");
    CHECK(memcmp(w, r, BS) == 0, "miss read fetched correct data");
    CHECK(c.stats.misses == 1, "one miss");
    CHECK(block_cache_read(&c, 9, r) == BLOCK_OK, "second read");
    CHECK(c.stats.hits == 2, "second read is a hit");
    free(backing);
}

static void test_cache_eviction_lru(void)
{
    printf("[test] cache LRU eviction keeps data correct\n");
    uint8_t *backing = calloc(NB, BS);
    struct ramdisk rd;
    ramdisk_init(&rd, "t0", backing, BS, NB);

    enum { LINES = 4 };
    struct block_cache_line lines[LINES];
    uint8_t arena[LINES * BS];
    struct block_cache c;
    block_cache_init(&c, &rd.dev, lines, LINES, arena, sizeof arena);

    uint8_t w[BS], r[BS];
    /* Write 16 distinct blocks through a 4-line cache: evictions must happen. */
    for (uint64_t lba = 0; lba < 16; ++lba) {
        fill(w, lba + 1);
        CHECK(block_cache_write(&c, lba, w) == BLOCK_OK, "write through cache");
    }
    CHECK(c.stats.evictions > 0, "eviction occurred");

    /* Every block still reads back correctly (served from cache or re-fetched). */
    int all_ok = 1;
    for (uint64_t lba = 0; lba < 16; ++lba) {
        fill(w, lba + 1);
        if (block_cache_read(&c, lba, r) != BLOCK_OK) all_ok = 0;
        if (memcmp(w, r, BS) != 0) all_ok = 0;
    }
    CHECK(all_ok, "all blocks correct after eviction churn");

    /* LRU ordering: fill exactly LINES blocks, re-touch line 0 so it is MRU,
     * then insert one more. The evicted block must be lba 1 (the true LRU),
     * so lba 0 is still a hit and lba 1 is a miss. */
    block_cache_init(&c, &rd.dev, lines, LINES, arena, sizeof arena);
    for (uint64_t lba = 0; lba < LINES; ++lba) { fill(w, lba + 1); block_cache_write(&c, lba, w); }
    block_cache_read(&c, 0, r);           /* touch 0 -> MRU */
    fill(w, 100); block_cache_write(&c, LINES, w); /* a 5th block forces one eviction */
    uint64_t hb = c.stats.hits, mb = c.stats.misses;
    CHECK(block_cache_read(&c, 0, r) == BLOCK_OK && c.stats.hits == hb + 1, "recently used block 0 retained");
    CHECK(block_cache_read(&c, 1, r) == BLOCK_OK && c.stats.misses == mb + 1, "LRU block 1 was evicted");
    free(backing);
}

static void test_cache_io_error(void)
{
    printf("[test] cache propagates backend I/O errors\n");
    static struct faildev fd;
    g_fd = &fd;
    uint8_t *backing = calloc(NB, BS);
    fd.rd.backing = backing;
    fd.rd.bytes = (uint64_t)BS * NB;
    fd.fail = 0;
    block_device_init(&fd.rd.dev, "fail0", BS, NB, &fail_ops, &fd);

    enum { LINES = 2 };
    struct block_cache_line lines[LINES];
    uint8_t arena[LINES * BS];
    struct block_cache c;
    block_cache_init(&c, &fd.rd.dev, lines, LINES, arena, sizeof arena);

    uint8_t w[BS], r[BS];
    fill(w, 7);
    CHECK(block_cache_write(&c, 1, w) == BLOCK_OK, "write ok while healthy");

    fd.fail = 1;
    CHECK(block_cache_write(&c, 2, w) == BLOCK_ERR_IO, "write-through surfaces IO error");
    CHECK(block_cache_read(&c, 20, r) == BLOCK_ERR_IO, "miss read surfaces IO error");
    /* A cached block still reads from memory even while the device is failing. */
    CHECK(block_cache_read(&c, 1, r) == BLOCK_OK, "cached block served despite device failure");
    CHECK(memcmp(w, r, BS) == 0, "cached data intact");
    free(backing);
}

int main(void)
{
    test_ramdisk_roundtrip();
    test_validation();
    test_registry();
    test_cache_hit_miss_writethrough();
    test_cache_eviction_lru();
    test_cache_io_error();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
