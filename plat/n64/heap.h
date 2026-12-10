/* SPDX-License-Identifier: MIT */
#ifndef D64_PLAT_N64_HEAP_H
#define D64_PLAT_N64_HEAP_H

#include <stddef.h>

void sys_heap_boot_pool_begin(int pool);
void sys_heap_boot_pool_end(void);
void *sys_heap_boot_alloc(int pool, size_t align, size_t bytes);
void sys_heap_freeze(void);
void sys_heap_report(void);

#endif
