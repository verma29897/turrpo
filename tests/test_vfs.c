/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "vfs.h"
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

#define BS 512u

static struct ramdisk g_rd;
static uint8_t *g_backing;
static struct simplefs g_fs;

static void setup(uint32_t nblocks)
{
    g_backing = calloc(nblocks, BS);
    ramdisk_init(&g_rd, "ram0", g_backing, BS, nblocks);
    simplefs_format(&g_rd.dev, 32);
    simplefs_mount(&g_fs, &g_rd.dev);
    vfs_reset();
    vfs_mount("/", &g_rd.dev, simplefs_vfs_ops(), &g_fs);
}

static void teardown(void) { vfs_reset(); free(g_backing); }

static void test_mount_table(void)
{
    printf("[test] mount table: mount/dup/unmount\n");
    vfs_reset();
    g_backing = calloc(64, BS);
    ramdisk_init(&g_rd, "ram0", g_backing, BS, 64);
    simplefs_format(&g_rd.dev, 16);
    simplefs_mount(&g_fs, &g_rd.dev);

    CHECK(vfs_mount("/", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == 0, "mount root");
    CHECK(vfs_mount("/", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == -FS_ERR_EXIST, "dup mount rejected");
    CHECK(vfs_mount(NULL, &g_rd.dev, simplefs_vfs_ops(), &g_fs) == -FS_ERR_INVAL, "null name rejected");

    /* Fill the remaining mount slots, then overflow. */
    CHECK(vfs_mount("a", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == 0, "mount a");
    CHECK(vfs_mount("b", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == 0, "mount b");
    CHECK(vfs_mount("c", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == 0, "mount c");
    CHECK(vfs_mount("d", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == -FS_ERR_NOSPACE, "mount table full");

    CHECK(vfs_unmount("a") == 0, "unmount a");
    CHECK(vfs_mount("d", &g_rd.dev, simplefs_vfs_ops(), &g_fs) == 0, "slot reused after unmount");
    CHECK(vfs_unmount("ghost") == -FS_ERR_NOENT, "unmount missing rejected");
    teardown();
}

static void test_file_io(void)
{
    printf("[test] create/open/write/seek/read/size/close via fds\n");
    setup(256);

    const char *msg = "hello via vfs";
    int len = (int)strlen(msg);

    CHECK(vfs_create("f.txt") == 0, "create");
    CHECK(vfs_create("f.txt") == -FS_ERR_EXIST, "duplicate create rejected");
    int fd = vfs_open("f.txt");
    CHECK(fd >= 0, "open returns fd");
    CHECK(vfs_write(fd, msg, (uint32_t)len) == len, "write returns byte count");

    /* Position advanced; a read here is at EOF. */
    char buf[64];
    CHECK(vfs_read(fd, buf, sizeof buf) == 0, "read at EOF returns 0");

    CHECK(vfs_seek(fd, 0) == 0, "seek to start");
    CHECK(vfs_read(fd, buf, sizeof buf) == len, "read full length");
    CHECK(memcmp(buf, msg, len) == 0, "data matches");

    /* Sequential reads advance the position. */
    CHECK(vfs_seek(fd, 0) == 0, "seek start again");
    CHECK(vfs_read(fd, buf, 5) == 5, "first chunk");
    CHECK(memcmp(buf, msg, 5) == 0, "first chunk data");
    CHECK(vfs_read(fd, buf, 5) == 5, "second chunk");
    CHECK(memcmp(buf, msg + 5, 5) == 0, "second chunk advances position");

    uint32_t sz = 0;
    CHECK(vfs_size(fd, &sz) == 0 && sz == (uint32_t)len, "size via fd");
    CHECK(vfs_close(fd) == 0, "close");
    CHECK(vfs_read(fd, buf, 1) == -FS_ERR_INVAL, "closed fd unusable");
    teardown();
}

static void test_fd_exhaustion_and_errors(void)
{
    printf("[test] fd table exhaustion and error paths\n");
    setup(256);

    CHECK(vfs_open("missing") == -FS_ERR_NOENT, "open missing");
    CHECK(vfs_read(-1, (void *)"", 1) == -FS_ERR_INVAL, "negative fd");
    CHECK(vfs_read(99, (void *)"", 1) == -FS_ERR_INVAL, "out-of-range fd");

    /* Open the same file up to the fd limit, then overflow. */
    vfs_create("x");
    int fds[VFS_MAX_OPEN];
    for (int i = 0; i < VFS_MAX_OPEN; ++i) {
        fds[i] = vfs_open("x");
        CHECK(fds[i] >= 0, "open within fd limit");
    }
    CHECK(vfs_open("x") == -FS_ERR_NOSPACE, "fd table full");
    CHECK(vfs_close(fds[0]) == 0, "close one");
    CHECK(vfs_open("x") >= 0, "fd reused after close");
    teardown();
}

static int count_cb(const char *name, uint32_t size, uint32_t ino, void *ctx)
{
    (void)name; (void)size; (void)ino;
    (*(int *)ctx)++;
    return 0;
}

static void test_unlink_and_list(void)
{
    printf("[test] unlink and listing through the VFS\n");
    setup(256);

    vfs_create("a"); vfs_create("b"); vfs_create("c");
    int n = 0;
    CHECK(vfs_list(count_cb, &n) == 3, "three files listed");
    CHECK(n == 3, "callback invoked per file");

    CHECK(vfs_unlink("b") == 0, "unlink b");
    CHECK(vfs_open("b") == -FS_ERR_NOENT, "b gone");
    CHECK(vfs_list(0, 0) == 2, "two files remain");

    /* Data written through the VFS is readable after unmount/remount of the fs. */
    int fd = vfs_open("a");
    const char *d = "persist";
    vfs_write(fd, d, 7);
    vfs_close(fd);

    vfs_unmount("/");
    struct simplefs again;
    simplefs_mount(&again, &g_rd.dev);
    vfs_mount("/", &g_rd.dev, simplefs_vfs_ops(), &again);
    int fd2 = vfs_open("a");
    CHECK(fd2 >= 0, "file present after remount");
    char rb[16];
    CHECK(vfs_read(fd2, rb, sizeof rb) == 7 && memcmp(rb, d, 7) == 0, "data persisted via VFS");
    teardown();
}

int main(void)
{
    test_mount_table();
    test_file_io();
    test_fd_exhaustion_and_errors();
    test_unlink_and_list();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
