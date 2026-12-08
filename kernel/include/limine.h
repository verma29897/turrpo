/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_LIMINE_H
#define TURRPO_LIMINE_H

#include <stdint.h>

#define LIMINE_COMMON_MAGIC_0 0xc7b1dd30df4c8b88ULL
#define LIMINE_COMMON_MAGIC_1 0x0a82e883a194f07bULL

/* ---- Memory map ---- */

enum {
    LIMINE_MEMMAP_USABLE                 = 0,
    LIMINE_MEMMAP_RESERVED               = 1,
    LIMINE_MEMMAP_ACPI_RECLAIMABLE       = 2,
    LIMINE_MEMMAP_ACPI_NVS               = 3,
    LIMINE_MEMMAP_BAD_MEMORY             = 4,
    LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE = 5,
    LIMINE_MEMMAP_KERNEL_AND_MODULES     = 6,
    LIMINE_MEMMAP_FRAMEBUFFER            = 7
};

struct limine_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct limine_memmap_response {
    uint64_t revision;
    uint64_t entry_count;
    struct limine_memmap_entry **entries;
};

struct limine_memmap_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_memmap_response *response;
};

#define LIMINE_MEMMAP_REQUEST_ID \
    { LIMINE_COMMON_MAGIC_0, LIMINE_COMMON_MAGIC_1, \
      0x67cf3d9d378a806fULL, 0xe304acdfc50c3c62ULL }

/* ---- Higher-half direct map ---- */

struct limine_hhdm_response {
    uint64_t revision;
    uint64_t offset;
};

struct limine_hhdm_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_hhdm_response *response;
};

#define LIMINE_HHDM_REQUEST_ID \
    { LIMINE_COMMON_MAGIC_0, LIMINE_COMMON_MAGIC_1, \
      0x48dcf1cb8ad2b852ULL, 0x63984e959a98244bULL }

/* ---- Accessors (defined in limine_requests.c) ---- */

/* Non-zero if the bootloader acknowledged our base-revision request. */
int limine_base_revision_supported(void);

/* The bootloader-filled memory map response, or NULL if absent. */
struct limine_memmap_response *limine_memmap(void);

/* Writes the HHDM offset to *offset_out and returns 1 if present, else 0. */
int limine_hhdm(uint64_t *offset_out);

#endif /* TURRPO_LIMINE_H */
