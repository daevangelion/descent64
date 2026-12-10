/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_MEM_POOL_H
#define D64_ENGINE_MEM_POOL_H

#include <stdint.h>

typedef struct {
    int pool;
    uint8_t *base;
    uint32_t slot_bytes;
    uint32_t count;
    uint32_t used;
    uint32_t cursor;
    uint32_t *bits;
} mem_slots_t;

void mem_slots_init(mem_slots_t *s, int pool, uint32_t slot, uint32_t *bits, uint32_t words);
void *mem_slots_take(mem_slots_t *s, uint32_t count, uint32_t align);
void *mem_slots_take_offset(mem_slots_t *s, uint32_t count, uint32_t align, uint32_t offset);
void mem_slots_release(mem_slots_t *s, void *base, uint32_t count);

#endif
