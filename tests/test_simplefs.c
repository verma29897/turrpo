/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "simplefs.h"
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

#define BS  512u

static void fill(uint8_t *b, uint32_t n, uint64_t seed)
{
    for (uint32_t i = 0; i < n; ++i)
        b[i] = (uint8_t)((seed * 2654435761u + i * 40503u + 17u) & 0xff);
}

/* Make a RAM disk of `nblocks` 512-byte blocks. Caller frees *backing. */
static void make_disk(struct ramdisk *rd, uint8_t **backing, uint32_t nblocks)
{
    *backing = calloc(nblocks, BS);
    ramdisk_init(rd, "t0", *backing, BS, nblocks);
}

static void test_format_mount(void)
{
    printf("[test] format + mount, superblock validation\n");
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 256);

    /* Mounting an unformatted disk fails on the magic. */
    struct simplefs fs;
    CHECK(simplefs_mount(&fs, &rd.dev) == FS_ERR_INVAL, "unformatted mount rejected");

    CHECK(simplefs_format(&rd.dev, 32) == FS_OK, "format ok");
    CHECK(simplefs_mount(&fs, &rd.dev) == FS_OK, "mount ok");
    CHECK(fs.sb.magic == SFS_MAGIC, "magic set");
    CHECK(fs.sb.inode_count == 32, "inode count");
    CHECK(fs.sb.inode_start < fs.sb.bitmap_start, "regions ordered (inode<bitmap)");
    CHECK(fs.sb.bitmap_start < fs.sb.data_start, "regions ordered (bitmap<data)");
    CHECK(fs.data_blocks > 0, "has data blocks");
    free(backing);
}

static void test_non512_rejected(void)
{
    printf("[test] format rejects non-512 block size\n");
    uint8_t *backing = calloc(64, 1024);
    struct ramdisk rd;
    ramdisk_init(&rd, "t0", backing, 1024, 64);
    CHECK(simplefs_format(&rd.dev, 8) == FS_ERR_INVAL, "1024-byte sectors rejected");
    free(backing);
}

static void test_small_file(void)
{
    printf("[test] small file create/write/read round-trip\n");
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 256);
    simplefs_format(&rd.dev, 32);
    struct simplefs fs; simplefs_mount(&fs, &rd.dev);

    const char *msg = "the quick brown fox";
    uint32_t len = (uint32_t)strlen(msg);
    uint32_t ino, got = 0;
    CHECK(simplefs_create(&fs, "a.txt") == FS_OK, "create");
    CHECK(simplefs_open(&fs, "a.txt", &ino) == FS_OK, "open");
    CHECK(simplefs_write(&fs, ino, 0, msg, len, &got) == FS_OK && got == len, "write");

    char buf[64]; got = 0;
    CHECK(simplefs_read(&fs, ino, 0, buf, sizeof buf, &got) == FS_OK, "read");
    CHECK(got == len && memcmp(buf, msg, len) == 0, "data round-trips");

    uint32_t sz = 0;
    CHECK(simplefs_size(&fs, ino, &sz) == FS_OK && sz == len, "size matches");

    /* Partial read from an offset. */
    got = 0;
    CHECK(simplefs_read(&fs, ino, 4, buf, 5, &got) == FS_OK && got == 5, "offset read length");
    CHECK(memcmp(buf, msg + 4, 5) == 0, "offset read data");

    /* Read past EOF returns 0 bytes. */
    got = 99;
    CHECK(simplefs_read(&fs, ino, len + 10, buf, 8, &got) == FS_OK && got == 0, "read past EOF");
    free(backing);
}

static void test_multiblock_and_overwrite(void)
{
    printf("[test] multi-block write at unaligned offset, sparse hole, overwrite\n");
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 256);
    simplefs_format(&rd.dev, 32);
    struct simplefs fs; simplefs_mount(&fs, &rd.dev);

    static uint8_t w[2600], r[2600];
    fill(w, sizeof w, 1234);
    uint32_t ino, got = 0;
    simplefs_create(&fs, "big");
    simplefs_open(&fs, "big", &ino);
    CHECK(simplefs_write(&fs, ino, 100, w, sizeof w, &got) == FS_OK && got == sizeof w, "unaligned multi-block write");

    uint32_t sz = 0;
    simplefs_size(&fs, ino, &sz);
    CHECK(sz == 100 + sizeof w, "size extends to end of write");

    got = 0;
    CHECK(simplefs_read(&fs, ino, 100, r, sizeof r, &got) == FS_OK && got == sizeof w, "read back length");
    CHECK(memcmp(w, r, sizeof w) == 0, "multi-block data round-trips");

    /* The gap [0,100) is a hole: reads as zero. */
    uint8_t hole[100]; uint32_t hg = 0;
    memset(hole, 0xaa, sizeof hole);
    CHECK(simplefs_read(&fs, ino, 0, hole, sizeof hole, &hg) == FS_OK && hg == 100, "hole read length");
    int zero = 1; for (int i = 0; i < 100; ++i) if (hole[i]) zero = 0;
    CHECK(zero, "hole reads as zero");

    /* Overwrite a slice that straddles a block boundary. */
    uint8_t ov[700]; fill(ov, sizeof ov, 777);
    got = 0;
    CHECK(simplefs_write(&fs, ino, 400, ov, sizeof ov, &got) == FS_OK && got == sizeof ov, "overwrite");
    got = 0;
    CHECK(simplefs_read(&fs, ino, 400, r, sizeof ov, &got) == FS_OK && memcmp(ov, r, sizeof ov) == 0, "overwrite read back");
    /* Data before and after the overwritten region is untouched. */
    got = 0;
    simplefs_read(&fs, ino, 100, r, 300, &got); /* original w[0..300) */
    CHECK(memcmp(r, w, 300) == 0, "pre-overwrite region intact");
    free(backing);
}

struct names { char v[40][SFS_NAME_MAX]; unsigned n; };
static int collect(const char *name, uint32_t size, uint32_t ino, void *ctx)
{
    (void)size; (void)ino;
    struct names *ns = (struct names *)ctx;
    if (ns->n < 40) { strncpy(ns->v[ns->n], name, SFS_NAME_MAX - 1); ns->v[ns->n][SFS_NAME_MAX-1] = 0; ns->n++; }
    return 0;
}

static void test_listing_and_errors(void)
{
    printf("[test] listing, unlink, and error cases\n");
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 256);
    simplefs_format(&rd.dev, 32);
    struct simplefs fs; simplefs_mount(&fs, &rd.dev);

    CHECK(simplefs_create(&fs, "one") == FS_OK, "create one");
    CHECK(simplefs_create(&fs, "two") == FS_OK, "create two");
    CHECK(simplefs_create(&fs, "one") == FS_ERR_EXIST, "duplicate rejected");
    CHECK(simplefs_open(&fs, "ghost", 0) == FS_ERR_NOENT, "missing open rejected");

    char longname[40];
    memset(longname, 'x', sizeof longname); longname[39] = 0;
    CHECK(simplefs_create(&fs, longname) == FS_ERR_NAMETOOLONG, "long name rejected");

    struct names ns = { .n = 0 };
    CHECK(simplefs_list(&fs, collect, &ns) == 2, "two entries listed");
    int saw_one = 0, saw_two = 0;
    for (unsigned i = 0; i < ns.n; ++i) {
        if (strcmp(ns.v[i], "one") == 0) saw_one = 1;
        if (strcmp(ns.v[i], "two") == 0) saw_two = 1;
    }
    CHECK(saw_one && saw_two, "listed names correct");

    CHECK(simplefs_unlink(&fs, "one") == FS_OK, "unlink one");
    CHECK(simplefs_open(&fs, "one", 0) == FS_ERR_NOENT, "unlinked file gone");
    CHECK(simplefs_list(&fs, 0, 0) == 1, "one entry after unlink");
    CHECK(simplefs_unlink(&fs, "one") == FS_ERR_NOENT, "double unlink rejected");
    free(backing);
}

static void test_space_exhaustion_and_reuse(void)
{
    printf("[test] inode and data-block exhaustion, then block reuse\n");
    /* Small disk, few inodes. */
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 16);
    CHECK(simplefs_format(&rd.dev, 4) == FS_OK, "format tiny disk");
    struct simplefs fs; simplefs_mount(&fs, &rd.dev);
    uint32_t data_blocks = fs.data_blocks;
    CHECK(data_blocks > 0 && data_blocks < 16, "sane data-block count");

    /* Inode exhaustion: 4 inodes total. */
    CHECK(simplefs_create(&fs, "f0") == FS_OK, "inode 0");
    CHECK(simplefs_create(&fs, "f1") == FS_OK, "inode 1");
    CHECK(simplefs_create(&fs, "f2") == FS_OK, "inode 2");
    CHECK(simplefs_create(&fs, "f3") == FS_OK, "inode 3");
    CHECK(simplefs_create(&fs, "f4") == FS_ERR_NOSPACE, "inode table full");

    /* Data exhaustion: fill all data blocks via one file. */
    uint32_t ino, got = 0;
    simplefs_open(&fs, "f0", &ino);
    uint32_t fillbytes = data_blocks * BS;
    uint8_t *big = malloc(fillbytes);
    fill(big, fillbytes, 55);
    CHECK(simplefs_write(&fs, ino, 0, big, fillbytes, &got) == FS_OK && got == fillbytes, "fill all data blocks");

    /* The next allocation must fail (partial write, NOSPACE). */
    uint32_t ino1, g1 = 7;
    simplefs_open(&fs, "f1", &ino1);
    uint8_t blk[BS]; fill(blk, BS, 9);
    CHECK(simplefs_write(&fs, ino1, 0, blk, BS, &g1) == FS_ERR_NOSPACE && g1 == 0, "out of data space");

    /* Freeing f0 reclaims its blocks; now f1 can be written. */
    CHECK(simplefs_unlink(&fs, "f0") == FS_OK, "unlink frees blocks");
    g1 = 0;
    CHECK(simplefs_write(&fs, ino1, 0, blk, BS, &g1) == FS_OK && g1 == BS, "reused reclaimed block");
    uint8_t rblk[BS]; uint32_t rg = 0;
    simplefs_read(&fs, ino1, 0, rblk, BS, &rg);
    CHECK(rg == BS && memcmp(blk, rblk, BS) == 0, "reused block holds correct data");

    free(big);
    free(backing);
}

static void test_range_and_persistence(void)
{
    printf("[test] offset range limit and persistence across remount\n");
    struct ramdisk rd; uint8_t *backing;
    make_disk(&rd, &backing, 256);
    simplefs_format(&rd.dev, 32);
    struct simplefs fs; simplefs_mount(&fs, &rd.dev);

    uint32_t ino, got = 7;
    simplefs_create(&fs, "p.bin");
    simplefs_open(&fs, "p.bin", &ino);

    uint8_t one = 0x5a;
    CHECK(simplefs_write(&fs, ino, SFS_MAX_FILE, &one, 1, &got) == FS_ERR_RANGE && got == 0, "write beyond max file rejected");

    /* Write up to the maximum file size at the last byte. */
    got = 0;
    CHECK(simplefs_write(&fs, ino, SFS_MAX_FILE - 1, &one, 1, &got) == FS_OK && got == 1, "write at last byte ok");

    static uint8_t payload[1500], check[1500];
    fill(payload, sizeof payload, 0xABCD);
    got = 0;
    simplefs_write(&fs, ino, 0, payload, sizeof payload, &got);

    /* Remount: the file and its contents persist on the device. */
    struct simplefs fs2;
    CHECK(simplefs_mount(&fs2, &rd.dev) == FS_OK, "remount ok");
    uint32_t ino2, g2 = 0;
    CHECK(simplefs_open(&fs2, "p.bin", &ino2) == FS_OK, "file present after remount");
    CHECK(simplefs_read(&fs2, ino2, 0, check, sizeof check, &g2) == FS_OK && g2 == sizeof check, "read after remount");
    CHECK(memcmp(payload, check, sizeof payload) == 0, "data persisted across remount");
    uint32_t sz = 0;
    simplefs_size(&fs2, ino2, &sz);
    CHECK(sz == SFS_MAX_FILE, "size persisted (grew to max)");
    free(backing);
}

int main(void)
{
    test_format_mount();
    test_non512_rejected();
    test_small_file();
    test_multiblock_and_overwrite();
    test_listing_and_errors();
    test_space_exhaustion_and_reuse();
    test_range_and_persistence();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
