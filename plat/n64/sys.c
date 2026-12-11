/* SPDX-License-Identifier: MIT */
/* N64 platform sys implementation: 2-region Bank-2/3 stock carve, PI DMA, joypads, harness. */
#include <libdragon.h>
#include <sram.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include "d64/io.h"
#include "d64/limits.h"
#include "d64/mem.h"
#include "engine/core/fmt.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/fatal.h"
#include "plat/n64/harness.h"
#include "plat/n64/heap.h"
#include "plat/n64/surfaces.h"

extern char __bss_end[];
extern void rompak_walk(bool (*cb)(void *, const char *, pi_addr_t, size_t), void *);

uint32_t sys_hardware_rdram;

static uint64_t dma_ticket;
static uint64_t dma_started;
static uint64_t dma_total_us;
static int dma_active;
static uint32_t cart_base;
static uint32_t cart_size;
static uint32_t rom_extent;
static uint32_t rom_pack_off;
static uint32_t rom_pack_size;
static surface_t *last_surface;
static int sram_ready;

static bool extent_cb(void *ctx, const char *name, pi_addr_t addr, size_t bytes)
{
    uint32_t *end = (uint32_t *)ctx;
    if (addr < 0x10000000u || bytes > D64_CART_BYTES) {
        *end = UINT32_MAX;
        return false;
    }
    uint32_t off = (uint32_t)(addr - 0x10000000u);
    if (off > D64_CART_BYTES - bytes) {
        *end = UINT32_MAX;
        return false;
    }
    if (name) {
        size_t len = strlen(name);
        if (len >= 5u && !strcmp(name + len - 5u, ".pack")) {
            rom_pack_off = off;
            rom_pack_size = (uint32_t)bytes;
        }
    }
    if (off + (uint32_t)bytes > *end)
        *end = off + (uint32_t)bytes;
    return true;
}

static uint32_t rom_content_extent(void)
{
    if (!rom_extent) {
        uint32_t end = 0;
        rompak_walk(extent_cb, &end);
        if (end == UINT32_MAX)
            return 0;
        rom_extent = end;
    }
    return rom_extent;
}

void sys_stack_check(void)
{
    volatile uint32_t *guard = (volatile uint32_t *)(sys_stack_base() + 64u);
    for (unsigned i = 0; i < 16u; ++i) {
        if (guard[i] != 0x7374616bu)
            sys_error("pool stack guard corrupted");
    }
}

void sys_boot_ctors(void)
{
    typedef void (*ctor_t)(void);
    extern ctor_t __CTOR_LIST__[], __CTOR_END__[];
    volatile uint32_t *guard = (volatile uint32_t *)(sys_stack_base() + 64u);
    sys_fatal_install();
    for (unsigned i = 0; i < 16u; ++i)
        guard[i] = 0x7374616bu;

    unsigned count = (unsigned)(((uintptr_t)__CTOR_END__ - (uintptr_t)__CTOR_LIST__) / sizeof(ctor_t));
    if (count < 2u || (uintptr_t)__CTOR_LIST__[0] != UINT32_MAX || __CTOR_LIST__[count - 1u])
        sys_error("invalid C constructor sentinels");
    for (unsigned i = count - 1u; i > 1u; ) {
        --i;
        if (!__CTOR_LIST__[i])
            sys_error("empty constructor entry");
        __CTOR_LIST__[i]();
    }
}

void sys_memory_boot(void)
{
    if (mem_is_booted())
        return;

    uintptr_t sp;
    __asm__ volatile("move %0, $sp" : "=r"(sp));
    if (get_memory_size() != D64_RDRAM_BYTES || sp < sys_stack_base() || sp >= 0x80400000u)
        sys_error("pool stack placement outside stock RDRAM");

    /* Two 4 KiB-aligned carved regions around Bank-2 fixed framebuffers:
     *   Region 0: [align_up(__bss_end, 4096) .. 0x802B5000)  (Banks 0..2 below fb)
     *   Region 1: [0x80300000 .. align_down(sys_z_base, 4096)) (Bank 3 below zbuf)
     */
    uintptr_t r0_base = ((uintptr_t)__bss_end + 4095u) & ~(uintptr_t)4095u;
    uintptr_t r0_end  = sys_fb_base();
    uintptr_t r1_base = 0x80300000u;
    uintptr_t r1_end  = sys_z_base() & ~(uintptr_t)4095u;

    if (r0_base >= r0_end)
        sys_error("image overlaps Bank 2 framebuffers");

    d64_mem_region_t regions[2] = {
        { (void *)r0_base, (uint32_t)(r0_end - r0_base) },
        { (void *)r1_base, (uint32_t)(r1_end - r1_base) }
    };
    mem_boot_carve(regions, 2u);
    mem_fixed(D64_MEM_stack, (void *)sys_stack_base(), D64_BYTES_stack);
    mem_fixed(D64_MEM_image, (void *)0x80000000u, (uint32_t)((uintptr_t)__bss_end - 0x80000000u));
}

void sys_memory_report(void)
{
    uintptr_t sp;
    __asm__ volatile("move %0, $sp" : "=r"(sp));
    sys_stack_check();
    if (sp < sys_stack_base() || sp >= 0x80400000u)
        sys_error("pool stack overflow");
    log_printf("placement: hardware_rdram=%lu sdk_rdram=%lu pak=%d vi_late=%lu\n",
               (unsigned long)sys_hardware_rdram, (unsigned long)get_memory_size(),
               sys_display_pak, (unsigned long)sys_vi_late);
    d64_mem_log();
    sys_heap_report();
    log_flush();
}

void sys_log_write(const char *s, uint32_t n)
{
    (void)write(2, s, n);
}

void sys_sdk_log_write(const char *s, uint32_t n)
{
    if (!(C0_STATUS() & C0_STATUS_EXL))
        (void)write(2, s, n);
}

void sys_error(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    int n = d64_vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0)
        d64_snprintf(line, sizeof(line), "FATAL: %s", fmt ? fmt : "");
    sys_fatal_message(line, (uint32_t)(uintptr_t)__builtin_return_address(0));
}

void sys_cache_writeback(void *p, uint32_t n)
{
    if (p && n)
        data_cache_hit_writeback(p, n);
}

void sys_pad_read(d64_pad_t *p1, d64_pad_t *p2)
{
    joypad_poll();
    if (p1) {
        joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_1);
        p1->buttons = in.btn.raw;
        p1->stick_x = in.stick_x;
        p1->stick_y = in.stick_y;
    }
    if (p2) {
        joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_2);
        p2->buttons = in.btn.raw;
        p2->stick_x = in.stick_x;
        p2->stick_y = in.stick_y;
    }
}

int sys_cart_bind(uint32_t rom_offset, uint32_t bytes)
{
    uint32_t extent;
    if (dma_active || d64_io_pending() || !bytes || (rom_offset & 1u) ||
        bytes > D64_CART_BYTES)
        return -1;
    extent = rom_content_extent();
    if (rom_pack_off && rom_pack_size) {
        rom_offset = rom_pack_off;
        bytes = rom_pack_size;
    }
    if (bytes > D64_CART_BYTES || rom_offset > D64_CART_BYTES - bytes)
        return -1;
    if (extent && (bytes > extent || rom_offset > extent - bytes))
        return -1;
    cart_base = 0x10000000u + rom_offset;
    cart_size = bytes;
    return 0;
}

uint32_t sys_cart_size(void)
{
    uint32_t ext = rom_content_extent();
    if (rom_pack_size)
        return rom_pack_size;
    if (ext > D64_PACK_OFFSET)
        return ext - D64_PACK_OFFSET;
    return D64_CART_BYTES - D64_PACK_OFFSET;
}

int sys_read_start(void *dst, uint32_t off, uint32_t n)
{
    if (dma_active || !n || n > D64_IO_PIECE || n > cart_size || off > cart_size - n)
        return -1;
    data_cache_hit_writeback_invalidate(dst, n);
    dma_started = get_ticks();
    dma_ticket = dma_read_async(dst, cart_base + off, n);
    dma_active = 1;
    return 0;
}

int sys_read_poll(void)
{
    if (!dma_active || !dma_finished(dma_ticket))
        return 0;
    dma_total_us += TICKS_TO_US(get_ticks() - dma_started);
    dma_active = 0;
    return 1;
}

uint64_t sys_io_total_us(void)
{
    return dma_total_us;
}

uint32_t sys_time_us(void)
{
    return (uint32_t)TICKS_TO_US(get_ticks());
}

uint32_t sys_profile_ticks(void)
{
    return TICKS_READ();
}

uint32_t sys_profile_us(uint32_t ticks)
{
    return (uint32_t)TICKS_TO_US((uint64_t)ticks);
}

unsigned sys_display_modes(void)
{
    return sys_display_pak ? SYS_DISPLAY_MODES : 1u;
}

unsigned sys_display_mode(void)
{
    uint32_t w = display_get_width();
    uint32_t h = display_get_height();
    uint32_t bpp = display_get_bitdepth();
    if (w == 640u && h == 400u)
        return 2u;
    if (w == 640u)
        return 1u;
    if (bpp == 4u)
        return 3u;
    return 0u;
}

uint16_t sys_display_width(void)
{
    return (uint16_t)display_get_width();
}

uint16_t sys_display_height(void)
{
    return (uint16_t)display_get_height();
}

void sys_set_last_surface(surface_t *s)
{
    last_surface = s;
}

int sys_shot(const char *name)
{
    (void)name;
    if (!last_surface || !th_present())
        return 1;
    th_screenshot(last_surface->buffer, (int)last_surface->width,
                  (int)last_surface->height, (int)display_get_bitdepth());
    return 0;
}

void sys_quit(int code)
{
    log_flush();
    th_exit(code);
    for (;;)
        __asm__ volatile("nop");
}

int sys_save_init(void)
{
    int sz;
    sram_init();
    sz = sram_detect();
    sram_ready = (sz >= (int)D64_SRAM_BYTES) ? 1 : 0;
    return sram_ready;
}

int sys_save_present(void)
{
    return sram_ready;
}

int sys_save_read(void *dst, uint32_t offset, uint32_t n)
{
    int got;
    if (!sram_ready || !dst || n == 0u || offset > D64_SRAM_BYTES ||
        n > D64_SRAM_BYTES - offset || ((offset | n) & 1u) != 0u)
        return -1;
    while (dma_active)
        (void)sys_read_poll();
    got = sram_read(dst, (size_t)offset, (size_t)n);
    return (got == (int)n) ? 0 : -1;
}

int sys_save_write(const void *src, uint32_t offset, uint32_t n)
{
    int put;
    if (!sram_ready || !src || n == 0u || offset > D64_SRAM_BYTES ||
        n > D64_SRAM_BYTES - offset || ((offset | n) & 1u) != 0u)
        return -1;
    while (dma_active)
        (void)sys_read_poll();
    put = sram_write(src, (size_t)offset, (size_t)n);
    return (put == (int)n) ? 0 : -1;
}
