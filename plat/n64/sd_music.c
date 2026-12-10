/* SPDX-License-Identifier: MIT */
/* Zero-heap, zero-FILE N64 flashcart SD music backend via direct libcart + ChaN FatFs.
 * Supports SummerCart64, EverDrive-64, and 64Drive (FAT16/FAT32/exFAT) without pulling
 * newlib FILE/fopen/printf or libdragon fat_mount into the cart ELF. */
#include <libdragon.h>
#include <libcart/cart.h>
#include <fatfs/ff.h>
#include <fatfs/diskio.h>
#include <stdint.h>
#include <string.h>
#include "d64/mem.h"
#include "engine/core/log.h"
#include "engine/snd/sd_music.h"
#include "engine/snd/sd_wav.h"
#include "plat/n64/heap.h"

static FATFS g_sd_fs;
static FIL g_sd_fil;
static uint8_t g_sd_sec[512] __attribute__((aligned(16)));
static uint8_t *g_sd_buf;
static d64_sd_wav_t g_sd_wav;
static int g_sd_inited;
static int g_sd_card_ready;
static int g_sd_mounted;
static int g_sd_file_open;

/* Minimal 5-function ChaN FatFs diskio bridge over libcart (read-only), linked via --wrap
 * so libdragon's fat.o / newlib filesystem glue is never referenced or retained. */
DSTATUS __wrap_disk_initialize(BYTE pdrv);
DSTATUS __wrap_disk_status(BYTE pdrv);
DRESULT __wrap_disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT __wrap_disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count);
DRESULT __wrap_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
DWORD   __wrap_get_fattime(void);

DSTATUS __wrap_disk_initialize(BYTE pdrv)
{
    if (pdrv != 0u || !g_sd_card_ready)
        return (DSTATUS)(STA_NOINIT | STA_NODISK);
    return 0u;
}

DSTATUS __wrap_disk_status(BYTE pdrv)
{
    if (pdrv != 0u || !g_sd_card_ready)
        return (DSTATUS)(STA_NOINIT | STA_NODISK);
    return 0u;
}

DRESULT __wrap_disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0u || !g_sd_card_ready || !buff)
        return RES_NOTRDY;
    if (count == 0u)
        return RES_OK;
    if (sector > (LBA_t)0xffffffffu)
        return RES_PARERR;

    if (((uintptr_t)buff & 15u) == 0u) {
        uint32_t bytes = (uint32_t)count * 512u;
        int rc;
        data_cache_hit_writeback_invalidate(buff, bytes);
        rc = cart_card_rd_dram(buff, (uint32_t)sector, (uint32_t)count);
        data_cache_hit_writeback_invalidate(buff, bytes);
        return (rc == 0) ? RES_OK : RES_ERROR;
    }

    for (UINT i = 0u; i < count; ++i) {
        int rc;
        data_cache_hit_writeback_invalidate(g_sd_sec, sizeof(g_sd_sec));
        rc = cart_card_rd_dram(g_sd_sec, (uint32_t)(sector + (LBA_t)i), 1u);
        data_cache_hit_writeback_invalidate(g_sd_sec, sizeof(g_sd_sec));
        if (rc != 0)
            return RES_ERROR;
        memcpy(buff + i * 512u, g_sd_sec, sizeof(g_sd_sec));
    }
    return RES_OK;
}

DRESULT __wrap_disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    (void)pdrv;
    (void)buff;
    (void)sector;
    (void)count;
    return RES_WRPRT;
}

DRESULT __wrap_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != 0u || !g_sd_card_ready)
        return RES_NOTRDY;
    if (cmd == CTRL_SYNC)
        return RES_OK;
    if (cmd == GET_SECTOR_SIZE && buff) {
        *(WORD *)buff = 512u;
        return RES_OK;
    }
    if (cmd == GET_BLOCK_SIZE && buff) {
        *(DWORD *)buff = 1u;
        return RES_OK;
    }
    return RES_PARERR;
}

DWORD __wrap_get_fattime(void)
{
    /* Fixed constant timestamp (2025-01-01 00:00:00); read-only FS never writes. */
    return ((DWORD)(2025u - 1980u) << 25) | ((DWORD)1u << 21) | ((DWORD)1u << 16);
}

static int fatfs_reader_read(void *user, void *dst, uint32_t bytes)
{
    UINT br = 0u;
    FRESULT fr;
    (void)user;
    if (!g_sd_file_open)
        return -1;
    fr = f_read(&g_sd_fil, dst, (UINT)bytes, &br);
    if (fr != FR_OK)
        return -1;
    return (int)br;
}

static int fatfs_reader_seek(void *user, uint32_t offset)
{
    (void)user;
    if (!g_sd_file_open)
        return -1;
    return (f_lseek(&g_sd_fil, (FSIZE_t)offset) == FR_OK) ? 0 : -1;
}

void sys_sd_music_init(void)
{
    if (g_sd_inited)
        return;
    g_sd_inited = 1;
    g_sd_card_ready = 0;
    g_sd_mounted = 0;
    g_sd_file_open = 0;

    /* Carve 16 KiB stream buffer from D64_MEM_audio before heap freeze. */
    g_sd_buf = (uint8_t *)sys_heap_boot_alloc(D64_MEM_audio, 16u, D64_SD_WAV_BUF_SIZE);

    if (cart_init() < 0) {
        log_printf("sd_music: no flashcart SD, using GM MIDI\n");
        return;
    }
    if (cart_card_init() != 0) {
        log_printf("sd_music: no flashcart SD, using GM MIDI\n");
        return;
    }
    g_sd_card_ready = 1;

    if (f_mount(&g_sd_fs, "0:", 1) != FR_OK) {
        g_sd_card_ready = 0;
        log_printf("sd_music: no flashcart SD, using GM MIDI\n");
        return;
    }
    g_sd_mounted = 1;
    log_printf("sd_music: flashcart SD mounted (cart=%d buf=%uB)\n",
               cart_type, (unsigned)D64_SD_WAV_BUF_SIZE);
}

int sys_sd_music_present(void)
{
    return g_sd_mounted;
}

void sys_sd_music_close(void)
{
    d64_sd_wav_close(&g_sd_wav);
    if (g_sd_file_open) {
        (void)f_close(&g_sd_fil);
        g_sd_file_open = 0;
    }
}

int sys_sd_music_open(const char *path, uint32_t out_rate, int loop)
{
    d64_sd_reader_t reader;
    sys_sd_music_close();
    if (!g_sd_mounted || !g_sd_buf || !path || !path[0])
        return -1;
    if (f_open(&g_sd_fil, path, FA_READ) != FR_OK)
        return -1;
    g_sd_file_open = 1;

    reader.user = NULL;
    reader.read = fatfs_reader_read;
    reader.seek = fatfs_reader_seek;
    if (d64_sd_wav_open(&g_sd_wav, &reader, g_sd_buf, D64_SD_WAV_BUF_SIZE, out_rate, loop) != 0) {
        sys_sd_music_close();
        return -1;
    }
    return 0;
}

int sys_sd_music_active(void)
{
    return g_sd_file_open && g_sd_wav.active && !g_sd_wav.err && !g_sd_wav.eof;
}

int sys_sd_music_mix(int16_t *out_stereo, uint32_t frames, uint32_t vol_0_255)
{
    uint32_t got;
    if (!sys_sd_music_active())
        return -1;
    got = d64_sd_wav_decode(&g_sd_wav, out_stereo, frames, vol_0_255);
    if (g_sd_wav.err || (got == 0u && g_sd_wav.eof)) {
        sys_sd_music_close();
        return -1;
    }
    return 0;
}
