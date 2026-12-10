/* SPDX-License-Identifier: MIT */
#ifndef D64_MEM_H
#define D64_MEM_H

#include <stdint.h>

enum { D64_IMAGE = 0, D64_FIXED = 1, D64_CARVE = 2 };

enum {
#define D64_POOL(id, kib, kind) D64_MEM_##id,
#include "d64/pools.def"
#undef D64_POOL
    D64_MEM_COUNT
};

enum {
#define D64_POOL(id, kib, kind) D64_BYTES_##id = (kib) * 1024u,
#include "d64/pools.def"
#undef D64_POOL
    D64_BYTES_END
};

#define D64_POOL_BYTES(id) ((uint32_t)D64_BYTES_##id)

typedef struct {
    void *base;
    uint32_t bytes;
} d64_mem_region_t;

typedef struct {
    const char *name;
    uint32_t kind;
    uint8_t *base;
    uint32_t budget;
    uint32_t used;
    uint32_t peak;
} d64_mem_stats_t;

void mem_boot_carve(const d64_mem_region_t *regions, unsigned count);
void mem_boot_carve_pak(const d64_mem_region_t *regions, unsigned count);
void mem_fixed(int id, void *base, uint32_t bytes);
void mem_library_claim(int id);
void mem_account(int id, uint32_t used);

int mem_is_booted(void);
int mem_has_pak(void);
uint32_t mem_budget(int id);
uint32_t mem_pak_bytes(void);
void *mem_pak_alloc(uint32_t bytes, uint32_t align);
void mem_pak_reset(void);

void *d64_mem_alloc(int id, uint32_t bytes);
void *d64_mem_alloc_aligned(int id, uint32_t bytes, uint32_t align);
void d64_mem_reset(int id);
void d64_mem_stats(int id, d64_mem_stats_t *out);
void d64_mem_log(void);

#endif
