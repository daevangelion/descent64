/* SPDX-License-Identifier: MIT */
/* Host SD music streaming backend: maps "0:/descent64/music/" to $D64_SD_MUSIC_DIR
 * and feeds the exact shared engine/snd/sd_wav.c decoder for deterministic host testing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "d64/mem.h"
#include "engine/core/log.h"
#include "engine/snd/sd_music.h"
#include "engine/snd/sd_wav.h"

static const char *g_host_sd_dir;
static uint8_t *g_sd_buf;
static FILE *g_sd_fp;
static d64_sd_wav_t g_sd_wav;
static int g_sd_inited;

static int host_reader_read(void *user, void *dst, uint32_t bytes)
{
    size_t n;
    (void)user;
    if (!g_sd_fp)
        return -1;
    n = fread(dst, 1u, (size_t)bytes, g_sd_fp);
    if (n == 0u && ferror(g_sd_fp))
        return -1;
    return (int)n;
}

static int host_reader_seek(void *user, uint32_t offset)
{
    (void)user;
    if (!g_sd_fp)
        return -1;
    return (fseek(g_sd_fp, (long)offset, SEEK_SET) == 0) ? 0 : -1;
}

void sys_sd_music_init(void)
{
    const char *env;
    if (g_sd_inited)
        return;
    g_sd_inited = 1;
    g_sd_fp = NULL;
    g_sd_buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_audio, D64_SD_WAV_BUF_SIZE, 16u);

    env = getenv("D64_SD_MUSIC_DIR");
    if (env && env[0]) {
        g_host_sd_dir = env;
        log_printf("sd_music: host dir enabled (%s, buf=%uB)\n",
                   g_host_sd_dir, (unsigned)D64_SD_WAV_BUF_SIZE);
    } else {
        g_host_sd_dir = NULL;
        log_printf("sd_music: no flashcart SD, using GM MIDI\n");
    }
}

int sys_sd_music_present(void)
{
    return (g_host_sd_dir != NULL && g_host_sd_dir[0] != '\0');
}

void sys_sd_music_close(void)
{
    d64_sd_wav_close(&g_sd_wav);
    if (g_sd_fp) {
        fclose(g_sd_fp);
        g_sd_fp = NULL;
    }
}

int sys_sd_music_open(const char *path, uint32_t out_rate, int loop)
{
    static const char k_prefix[] = "0:/descent64/music/";
    const size_t plen = sizeof(k_prefix) - 1u;
    char host_path[512];
    const char *rel;
    d64_sd_reader_t reader;

    sys_sd_music_close();
    if (!sys_sd_music_present() || !g_sd_buf || !path)
        return -1;

    if (strncmp(path, k_prefix, plen) == 0)
        rel = path + plen;
    else
        rel = path;

    if (snprintf(host_path, sizeof(host_path), "%s/%s", g_host_sd_dir, rel) >= (int)sizeof(host_path))
        return -1;

    g_sd_fp = fopen(host_path, "rb");
    if (!g_sd_fp)
        return -1;

    reader.user = NULL;
    reader.read = host_reader_read;
    reader.seek = host_reader_seek;
    if (d64_sd_wav_open(&g_sd_wav, &reader, g_sd_buf, D64_SD_WAV_BUF_SIZE, out_rate, loop) != 0) {
        sys_sd_music_close();
        return -1;
    }
    return 0;
}

int sys_sd_music_active(void)
{
    return g_sd_fp != NULL && g_sd_wav.active && !g_sd_wav.err && !g_sd_wav.eof;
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
