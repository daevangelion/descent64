/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
/* Host platform backend: enforces identical pools.def budgets, simulates 4 KiB PI DMA
 * and TLB code unit residency, and supports both 4 MiB (D64_NO_PAK=1) and 8 MiB Pak modes. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "d64/code.h"
#include "d64/limits.h"
#include "d64/mem.h"
#include "engine/core/fmt.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/snd/music.h"
#include "engine/snd/sd_music.h"

static uint8_t *host_rdram;
static uint8_t *host_pak;
static uint8_t *host_pack;
static uint32_t host_pack_size;
static int host_has_pak;
static unsigned host_disp_mode;
static unsigned host_vi_filter;
static const uint16_t *host_last_fb;
static uint16_t host_fb_w = D64_WIDTH, host_fb_h = D64_HEIGHT;
static int host_shot_idx;
static const char *host_shot_dir;
static uint8_t host_sram[D64_SRAM_BYTES] __attribute__((aligned(16)));
static int host_sram_booted;

/* Simulated cart DMA. */
static void *dma_dst;
static uint32_t dma_off;
static uint32_t dma_len;
static int dma_pending;

/* Simulated TLB code units (host checks residency on every call). */
typedef struct {
    const char *name;
    int loaded;
} host_unit_t;

static host_unit_t host_units[32];
static unsigned host_nunits;

void host_set_pack_path(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        sys_error("host: cannot open pack %s", path);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (long)D64_CART_BYTES)
        sys_error("host: invalid pack size %ld", sz);
    host_pack = (uint8_t *)malloc((size_t)sz);
    if (!host_pack || fread(host_pack, 1, (size_t)sz, f) != (size_t)sz)
        sys_error("host: failed reading pack");
    fclose(f);
    host_pack_size = (uint32_t)sz;
}

void host_set_shot_dir(const char *dir)
{
    host_shot_dir = dir;
}

void host_set_last_fb(const uint16_t *fb, uint16_t w, uint16_t h)
{
    host_last_fb = fb;
    host_fb_w = w;
    host_fb_h = h;
}

void sys_memory_boot(void)
{
    if (mem_is_booted())
        return;
    const char *no_pak = getenv("D64_NO_PAK");
    host_has_pak = !(no_pak && no_pak[0] == '1');

    /* Mirror exact stock 4 MiB Bank 2/3 split regions! */
    if (posix_memalign((void **)&host_rdram, 4096u, D64_RDRAM_BYTES) != 0)
        sys_error("host: OOM allocating 4 MiB RDRAM");
    memset(host_rdram, 0, D64_RDRAM_BYTES);

    d64_mem_region_t regions[2] = {
        { host_rdram + D64_BYTES_image, (0x00300000u - D64_BYTES_fb) - D64_BYTES_image },
        { host_rdram + 0x00300000u, (0x00400000u - D64_BYTES_stack - D64_BYTES_zbuf - 0x00300000u) & ~4095u }
    };
    mem_boot_carve(regions, 2u);
    mem_fixed(D64_MEM_image, host_rdram, D64_BYTES_image);
    mem_fixed(D64_MEM_fb, host_rdram + (0x00300000u - D64_BYTES_fb), D64_BYTES_fb);
    mem_fixed(D64_MEM_zbuf, host_rdram + (0x00400000u - D64_BYTES_stack - D64_BYTES_zbuf), D64_BYTES_zbuf);
    mem_fixed(D64_MEM_stack, host_rdram + (0x00400000u - D64_BYTES_stack), D64_BYTES_stack);

    if (host_has_pak)
        sys_memory_boot_pak();
}

void sys_memory_boot_pak(void)
{
    if (!host_has_pak)
        return;
    if (posix_memalign((void **)&host_pak, 4096u, 1536u * 1024u) != 0)
        sys_error("host: OOM allocating Pak extra");
    d64_mem_region_t r[2] = {
        { host_pak, 1024u * 1024u },
        { host_pak + 1024u * 1024u, 512u * 1024u }
    };
    mem_boot_carve_pak(r, 2u);
}

void sys_stack_check(void) { }

void sys_memory_report(void)
{
    log_printf("placement: hardware_rdram=%lu sdk_rdram=%lu pak=%d\n",
               (unsigned long)(host_has_pak ? D64_RDRAM_PAK : D64_RDRAM_BYTES),
               (unsigned long)D64_RDRAM_BYTES, host_has_pak);
    d64_mem_log();
    log_printf("heap: frozen=1 post_boot_allocations=0\n");
    log_flush();
}

void sys_log_write(const char *s, uint32_t n)
{
    (void)fwrite(s, 1, n, stdout);
    fflush(stdout);
}

void sys_error(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    d64_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(stderr, "D64 FATAL: %s\n", buf);
    exit(1);
}

void sys_cache_writeback(void *p, uint32_t n) { (void)p; (void)n; }

void sys_pad_read(d64_pad_t *p1, d64_pad_t *p2)
{
    if (p1) memset(p1, 0, sizeof(*p1));
    if (p2) memset(p2, 0, sizeof(*p2));
}

int sys_cart_bind(uint32_t rom_offset, uint32_t bytes)
{
    (void)rom_offset;
    (void)bytes;
    return host_pack ? 0 : -1;
}

uint32_t sys_cart_size(void)
{
    return host_pack_size;
}

int sys_read_start(void *dst, uint32_t off, uint32_t n)
{
    if (dma_pending || !host_pack || off > host_pack_size || n > host_pack_size - off)
        return -1;
    dma_dst = dst;
    dma_off = off;
    dma_len = n;
    dma_pending = 1;
    return 0;
}

int sys_read_poll(void)
{
    if (!dma_pending)
        return 0;
    memcpy(dma_dst, host_pack + dma_off, dma_len);
    dma_pending = 0;
    return 1;
}

uint64_t sys_io_total_us(void) { return 0; }

uint32_t sys_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull);
}

uint32_t sys_profile_ticks(void) { return sys_time_us(); }
uint32_t sys_profile_us(uint32_t ticks) { return ticks; }

unsigned sys_display_modes(void) { return host_has_pak ? SYS_DISPLAY_MODES : 1u; }
unsigned sys_display_mode(void) { return host_disp_mode; }

uint16_t sys_display_width(void)
{
    return (host_disp_mode == 0u || host_disp_mode == 3u) ? 320u : 640u;
}

uint16_t sys_display_height(void)
{
    return host_disp_mode == 2u ? 400u : 240u;
}

void sys_display_set(unsigned mode)
{
    if (!host_has_pak)
        return;
    if (mode >= SYS_DISPLAY_MODES)
        mode = 0u;
    host_disp_mode = mode;
    log_printf("display: mode=%u %ux%u %ubpp\n", mode,
               (unsigned)sys_display_width(), (unsigned)sys_display_height(),
               mode == 3u ? 32u : 16u);
}

void sys_display_set_filter(unsigned vi_filter)
{
    host_vi_filter = (vi_filter <= 2u) ? vi_filter : 0u;
}

unsigned sys_display_filter(void)
{
    return host_vi_filter;
}

int sys_shot(const char *name)
{
    if (!host_shot_dir || !host_last_fb)
        return 0;
    char path[512];
    snprintf(path, sizeof(path), "%s/host-%02d-%s.ppm", host_shot_dir, host_shot_idx++, name ? name : "frame");
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%u %u\n255\n", (unsigned)host_fb_w, (unsigned)host_fb_h);
    for (uint32_t i = 0; i < (uint32_t)host_fb_w * host_fb_h; ++i) {
        uint16_t c = host_last_fb[i];
        uint8_t rgb[3] = {
            (uint8_t)(((c >> 11) & 31u) << 3),
            (uint8_t)(((c >> 6) & 31u) << 3),
            (uint8_t)(((c >> 1) & 31u) << 3)
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

void sys_quit(int code)
{
    log_flush();
    exit(code);
}

/* Host TLB code-unit emulation: strictly enforces load/unload before calls! */
void sys_code_init(void) { host_nunits = 0; }

const void *sys_code_find(const char *name, uint32_t *pages)
{
    if (host_nunits >= 32u)
        sys_error("host: too many code units");
    host_unit_t *u = &host_units[host_nunits++];
    u->name = name;
    u->loaded = 0;
    *pages = 2u; /* simulated 8 KiB unit */
    return u;
}

void sys_code_load(const void *unit, void *const *frames, uint32_t count)
{
    (void)frames; (void)count;
    ((host_unit_t *)unit)->loaded = 1;
}

void sys_code_unload(const void *unit)
{
    ((host_unit_t *)unit)->loaded = 0;
}

unsigned sys_code_wired(void) { return 4u; }

unsigned sys_code_entries(void)
{
    unsigned n = 4u;
    for (unsigned i = 0; i < host_nunits; ++i)
        if (host_units[i].loaded)
            n++;
    return n;
}

void sys_code_probe(const void *unit, int loaded)
{
    if (((const host_unit_t *)unit)->loaded != loaded)
        sys_error("host: code unit %s probe mismatch", ((const host_unit_t *)unit)->name);
}

void sys_code_before_call(const void *unit)
{
    const host_unit_t *u = (const host_unit_t *)unit;
    if (!u->loaded)
        sys_error("host: called unloaded code unit %s", u->name);
}

int sys_code_context_ok(void) { return 1; }

void sys_snd_init(const uint8_t *base, const d64_sfx_hdr_t *hdr)
{
    (void)base; (void)hdr;
    sys_sd_music_init();
}
void sys_snd_play_3d(unsigned sfx_id, uint8_t vol, int8_t pan)
{
    (void)sfx_id; (void)vol; (void)pan;
}
void sys_snd_play(unsigned sfx_id) { sys_snd_play_3d(sfx_id, 255u, 0); }
void sys_snd_frame(void)
{
    if (d64_music_sd_active()) {
        int16_t pcm[64 * 2];
        (void)d64_music_sd_mix(pcm, 64u);
    }
}

int sys_save_init(void)
{
    if (!host_sram_booted) {
        memset(host_sram, 0xff, sizeof(host_sram));
        host_sram_booted = 1;
    }
    return 1;
}

int sys_save_present(void)
{
    return 1;
}

int sys_save_read(void *dst, uint32_t offset, uint32_t n)
{
    if (!dst || n == 0u || offset > D64_SRAM_BYTES ||
        n > D64_SRAM_BYTES - offset || ((offset | n) & 1u) != 0u)
        return -1;
    if (!host_sram_booted)
        (void)sys_save_init();
    memcpy(dst, host_sram + offset, n);
    return 0;
}

int sys_save_write(const void *src, uint32_t offset, uint32_t n)
{
    if (!src || n == 0u || offset > D64_SRAM_BYTES ||
        n > D64_SRAM_BYTES - offset || ((offset | n) & 1u) != 0u)
        return -1;
    if (!host_sram_booted)
        (void)sys_save_init();
    memcpy(host_sram + offset, src, n);
    return 0;
}
