/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "limine.h"
#include <stdint.h>

/* Limine protocol markers and requests. The start/base-revision/end markers
 * identify the image as a Limine-protocol kernel; the memory-map and HHDM
 * requests ask the bootloader to describe physical memory and the higher-half
 * direct map. All objects live in the .limine_requests section so the loader
 * can discover them, and are declared volatile because the bootloader writes
 * their response pointers before control reaches the kernel. */

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_requests_start_marker[4] = {
    0xf6b8f4b39de7d1ae,
    0xfab91a6940fcb9cf,
    0x785c6ed015d3e316,
    0x181e920a7852b9d9
};

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[3] = {
    0xf9562b2d5c95a6c8,
    0x6a7b384944536bdc,
    3
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_requests_end_marker[2] = {
    0xadc0e0531bb10d03,
    0x9572709f31764c62
};

/* The bootloader sets limine_base_revision[2] to 0 when it supports the
 * requested revision; a non-zero value means it did not. */
int limine_base_revision_supported(void)
{
    return limine_base_revision[2] == 0;
}

struct limine_memmap_response *limine_memmap(void)
{
    return (struct limine_memmap_response *)memmap_request.response;
}

int limine_hhdm(uint64_t *offset_out)
{
    struct limine_hhdm_response *r =
        (struct limine_hhdm_response *)hhdm_request.response;
    if (!r) return 0;
    if (offset_out) *offset_out = r->offset;
    return 1;
}
