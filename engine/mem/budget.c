/* SPDX-License-Identifier: MIT */
/* Boot-time static pool carve & strict budget accounting (pools.def). */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "d64/mem.h"
#include "engine/core/sys.h"
#include "engine/core/log.h"

static d64_mem_stats_t pools[] = {
#define D64_POOL(id, kib, kind) { #id, D64_##kind, NULL, (kib) * 1024u, 0, 0 },
#include "d64/pools.def"
#undef D64_POOL
};

static uint8_t library_owned[D64_MEM_COUNT];
static int booted;

/* Optional 8 MiB Expansion Pak extra carve room (up to 2 regions). */
static d64_mem_region_t pak_regions[2];
static uint32_t pak_used[2];
static unsigned pak_count;
static uint32_t pak_total;

static d64_mem_stats_t *get_pool(int id)
{
    if (id < 0 || id >= D64_MEM_COUNT)
        sys_error("memory: invalid pool %d", id);
    return &pools[id];
}

int mem_is_booted(void)
{
    return booted;
}

int mem_has_pak(void)
{
    return pak_count > 0;
}

uint32_t mem_budget(int id)
{
    return get_pool(id)->budget;
}

uint32_t mem_pak_bytes(void)
{
    return pak_total;
}

void mem_boot_carve(const d64_mem_region_t *regions, unsigned count)
{
    uintptr_t at[4];
    uint32_t left[4];
    uint8_t *assigned[D64_MEM_COUNT];
    unsigned r;
    int i;

    if (booted)
        sys_error("memory: duplicate mem_boot_carve");
    if (!regions || !count || count > 4u)
        sys_error("memory: invalid carve region list");
    for (r = 0; r < count; ++r) {
        at[r] = (uintptr_t)regions[r].base;
        left[r] = regions[r].bytes;
        if (!at[r] || (at[r] & 4095u))
            sys_error("memory: carve region %u alignment", r);
    }

    /* First-fit decreasing across bank-separated regions so Bank 2 fb
     * never causes fragmentation regardless of pools.def declaration order. */
    uint8_t placed[D64_MEM_COUNT];
    memset(placed, 0, sizeof(placed));
    for (i = 0; i < D64_MEM_COUNT; ++i)
        assigned[i] = NULL;
    for (;;) {
        int next = -1;
        for (i = 0; i < D64_MEM_COUNT; ++i) {
            if (pools[i].kind != D64_CARVE || placed[i])
                continue;
            if (next < 0 || pools[i].budget > pools[next].budget)
                next = i;
        }
        if (next < 0)
            break;
        placed[next] = 1;
        unsigned pick = count;
        for (r = 0; r < count; ++r) {
            if (pools[next].budget <= left[r]) {
                if (pick == count || left[r] < left[pick])
                    pick = r;
            }
        }
        if (pick == count)
            sys_error("pool %s overflow during carve (%lu B)",
                      pools[next].name, (unsigned long)pools[next].budget);
        assigned[next] = (uint8_t *)at[pick];
        at[pick] += pools[next].budget;
        left[pick] -= pools[next].budget;
    }

    for (i = 0; i < D64_MEM_COUNT; ++i) {
        if (pools[i].kind == D64_CARVE)
            pools[i].base = assigned[i];
    }
    booted = 1;
}

void mem_boot_carve_pak(const d64_mem_region_t *regions, unsigned count)
{
    unsigned r;
    if (!booted || !regions || !count || count > 2u)
        sys_error("memory: invalid Pak carve");
    pak_total = 0;
    for (r = 0; r < count; ++r) {
        if (!regions[r].base || ((uintptr_t)regions[r].base & 4095u))
            sys_error("memory: Pak region %u alignment", r);
        pak_regions[r] = regions[r];
        pak_used[r] = 0;
        pak_total += regions[r].bytes;
    }
    pak_count = count;
}

void *mem_pak_alloc(uint32_t bytes, uint32_t align)
{
    unsigned r;
    if (!pak_count || !bytes)
        return NULL;
    if (align < 16u)
        align = 16u;
    for (r = 0; r < pak_count; ++r) {
        uint32_t cur = (pak_used[r] + (align - 1u)) & ~(align - 1u);
        if (bytes <= pak_regions[r].bytes && cur <= pak_regions[r].bytes - bytes) {
            pak_used[r] = cur + bytes;
            return (uint8_t *)pak_regions[r].base + cur;
        }
    }
    return NULL;
}

void mem_pak_reset(void)
{
    for (unsigned r = 0; r < pak_count; ++r)
        pak_used[r] = 0;
}

void mem_fixed(int id, void *base, uint32_t bytes)
{
    d64_mem_stats_t *p = get_pool(id);
    if (p->kind == D64_CARVE)
        sys_error("pool %s is carved, not fixed", p->name);
    if (bytes > p->budget)
        sys_error("pool %s overflow (%lu > %lu)", p->name,
                  (unsigned long)bytes, (unsigned long)p->budget);
    p->base = (uint8_t *)base;
    p->used = bytes;
    p->peak = bytes;
}

void mem_library_claim(int id)
{
    d64_mem_stats_t *p = get_pool(id);
    if (!booted || p->kind != D64_CARVE || p->used || library_owned[id])
        sys_error("pool %s invalid library claim", p->name);
    library_owned[id] = 1;
}

void mem_account(int id, uint32_t used)
{
    d64_mem_stats_t *p = get_pool(id);
    if (used > p->budget)
        sys_error("pool %s overflow (%lu > %lu)", p->name,
                  (unsigned long)used, (unsigned long)p->budget);
    p->used = used;
    if (used > p->peak)
        p->peak = used;
}

void *d64_mem_alloc_aligned(int id, uint32_t bytes, uint32_t align)
{
    d64_mem_stats_t *p = get_pool(id);
    uint32_t off;
    if (!booted || p->kind != D64_CARVE || library_owned[id])
        sys_error("pool %s invalid alloc", p->name);
    if (align < 16u)
        align = 16u;
    if (align & (align - 1u))
        sys_error("pool %s invalid align %lu", p->name, (unsigned long)align);
    off = (p->used + (align - 1u)) & ~(align - 1u);
    if (bytes > p->budget || off > p->budget - bytes)
        sys_error("pool %s overflow: need %lu at %lu of %lu",
                  p->name, (unsigned long)bytes, (unsigned long)off,
                  (unsigned long)p->budget);
    p->used = off + bytes;
    if (p->used > p->peak)
        p->peak = p->used;
    return p->base + off;
}

void *d64_mem_alloc(int id, uint32_t bytes)
{
    return d64_mem_alloc_aligned(id, bytes, 16u);
}

void d64_mem_reset(int id)
{
    d64_mem_stats_t *p = get_pool(id);
    if (!booted || p->kind != D64_CARVE || library_owned[id])
        sys_error("pool %s invalid reset", p->name);
    p->used = 0;
}

void d64_mem_stats(int id, d64_mem_stats_t *out)
{
    *out = *get_pool(id);
}

void d64_mem_log(void)
{
    for (int i = 0; i < D64_MEM_COUNT; ++i) {
        d64_mem_stats_t *p = &pools[i];
        log_printf("pool: %s base=%08lx size=%lu used=%lu peak=%lu kind=%lu\n",
                   p->name, (unsigned long)(uintptr_t)p->base,
                   (unsigned long)p->budget, (unsigned long)p->used,
                   (unsigned long)p->peak, (unsigned long)p->kind);
    }
    if (pak_count) {
        log_printf("pool: pak_extra regions=%u total=%lu used0=%lu used1=%lu\n",
                   pak_count, (unsigned long)pak_total,
                   (unsigned long)pak_used[0],
                   (unsigned long)(pak_count > 1 ? pak_used[1] : 0u));
    }
    log_flush();
}
