/* SPDX-License-Identifier: MIT */
/* Explicit RDRAM bank-separated surfaces via libdragon rba_ld ABI.
 * Stock 4 MiB: fb0 & fb1 in Bank 2 (0x802B5000), zbuf in Bank 3 (0x803CA800).
 * Expansion Pak 8 MiB: 3x 640x400 FBs in Banks 4-5 (0x80480000), Z in Bank 7 (0x80700000). */
#include <libdragon.h>
#include <rba_ld.h>
#include "d64/limits.h"
#include "d64/mem.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/surfaces.h"

static unsigned framebuffer_count;
static int z_allocated;
int sys_display_pak;

uintptr_t sys_stack_base(void)
{
    return 0x80400000u - D64_BYTES_stack;
}

uintptr_t sys_z_base(void)
{
    return sys_stack_base() - D64_POOL_BYTES(zbuf);
}

uintptr_t sys_fb_base(void)
{
    return 0x80300000u - D64_POOL_BYTES(fb);
}

int rba_ld_init(const rba_ld_config_t *cfg)
{
    (void)cfg;
    sys_memory_boot();
    return 0;
}

bool rba_ld_ready(void)
{
    return mem_is_booted();
}

void *rba_ld_alloc_surface(size_t bytes)
{
    uintptr_t base;
    if (sys_display_pak) {
        if (bytes > D64_PAK_FB_STRIDE || framebuffer_count >= 3u)
            sys_error("pool fb invalid pak surface alloc %lu (%u)",
                      (unsigned long)bytes, framebuffer_count);
        base = D64_PAK_FB0 + framebuffer_count * D64_PAK_FB_STRIDE;
    } else {
        if (bytes != D64_WIDTH * D64_HEIGHT * 2u || framebuffer_count >= 2u)
            sys_error("pool fb invalid stock surface alloc %lu (%u)",
                      (unsigned long)bytes, framebuffer_count);
        base = sys_fb_base() + framebuffer_count * bytes;
    }
    ++framebuffer_count;
    data_cache_hit_invalidate((void *)base, bytes);
    log_printf("placement: fb%u=%08lx bytes=%lu bank=%lu\n",
               framebuffer_count - 1u, (unsigned long)base,
               (unsigned long)bytes, (unsigned long)((base & 0x1fffffffu) >> 20));
    return UncachedAddr((void *)base);
}

void *rba_ld_alloc_z(size_t bytes)
{
    uintptr_t base;
    if (z_allocated)
        sys_error("pool zbuf duplicate allocation");
    if (sys_display_pak) {
        if (bytes > D64_PAK_FB_STRIDE)
            sys_error("pool zbuf invalid pak alloc %lu", (unsigned long)bytes);
        base = D64_PAK_Z;
    } else {
        if (bytes != D64_POOL_BYTES(zbuf))
            sys_error("pool zbuf invalid stock alloc %lu", (unsigned long)bytes);
        base = sys_z_base();
    }
    z_allocated = 1;
    data_cache_hit_invalidate((void *)base, bytes);
    log_printf("placement: z=%08lx bytes=%lu bank=%lu\n",
               (unsigned long)base, (unsigned long)bytes,
               (unsigned long)((base & 0x1fffffffu) >> 20));
    return UncachedAddr((void *)base);
}

void *rba_ld_alloc_stream(size_t bytes)
{
    sys_error("pool io unassigned bank stream %lu", (unsigned long)bytes);
}

void rba_ld_free(void *ptr)
{
    sys_error("fixed pool surface free %p", ptr);
}

void rba_ld_dump(void)
{
    log_printf("placement: fixed surfaces fb=%u z=%d pak=%d\n",
               framebuffer_count, z_allocated, sys_display_pak);
}

void sys_memory_boot_pak(void)
{
    d64_mem_region_t room[2];
    if (sys_hardware_rdram != D64_RDRAM_PAK)
        return;
    room[0].base = (void *)D64_PAK_ROOM0_BASE;
    room[0].bytes = D64_PAK_ROOM0_SIZE;
    room[1].base = (void *)D64_PAK_ROOM1_BASE;
    room[1].bytes = D64_PAK_ROOM1_SIZE;
    mem_boot_carve_pak(room, 2u);
}

void sys_display_boot(void)
{
    static const resolution_t boot_pak = { .width = 640, .height = 400, .interlaced = INTERLACE_FULL };
    static const resolution_t mode_320 = { .width = 320, .height = 240, .interlaced = INTERLACE_OFF };
    surface_t *z;
    int pak = (sys_hardware_rdram == D64_RDRAM_PAK);

    sys_display_pak = pak;
    if (pak) {
        /* Allocate triple 640x400 buffers & Bank-7 Z in Pak, then start in crisp 320x240
         * (zero reallocation when user switches to 640x240 or 640x400 via display_change). */
        display_init(boot_pak, DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_DISABLED);
        display_change(mode_320, DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_DISABLED);
        sys_memory_boot_pak();
    } else {
        display_init(mode_320, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    }

    z = display_get_zbuf();
    if (framebuffer_count != (unsigned)(2 + pak) || !z_allocated ||
        (uintptr_t)CachedAddr(z->buffer) != (pak ? D64_PAK_Z : sys_z_base()))
        sys_error("fixed surface placement mismatch");

    mem_fixed(D64_MEM_fb, (void *)sys_fb_base(), D64_POOL_BYTES(fb));
    mem_fixed(D64_MEM_zbuf, (void *)sys_z_base(), D64_POOL_BYTES(zbuf));
    log_printf("display: boot rdram=%luMB mode=%lux%lu bufs=%u\n",
               (unsigned long)(sys_hardware_rdram / (1024u * 1024u)),
               (unsigned long)display_get_width(),
               (unsigned long)display_get_height(),
               (unsigned)(2 + pak));
}
