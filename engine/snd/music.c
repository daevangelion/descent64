/* SPDX-License-Identifier: MIT */
/* Engine MIDI music service: binds libn64midi to D64F MIDD/MIDB + static 96 KiB midi pool. */
#include <string.h>
#include "d64/io.h"
#include "d64/mem.h"
#include "d64/pack.h"
#include "d64/res.h"
#include "engine/core/log.h"
#include "engine/snd/music.h"

static n64midi_t g_midi;
static d64_file_t g_midd_file;
static d64_file_t g_midb_file;
static uint32_t g_music_vol = 220u;
static int g_midi_ready;

static int pack_midi_read(void *user, int bank, uint32_t offset, void *dst, uint32_t size)
{
    const d64_file_t *f = (bank == 0) ? &g_midd_file : &g_midb_file;
    (void)user;
    if (!f->size || offset + size > f->size)
        return -1;
    return d64_io_read_sync(dst, f->offset + offset, size);
}

void d64_music_init(void)
{
    uint8_t *row;
    d64_mem_stats_t st;

    g_midi_ready = 0;
    if (d64_res_find(D64_FID_MIDD, &g_midd_file) != 0 ||
        d64_res_find(D64_FID_MIDB, &g_midb_file) != 0) {
        log_printf("music: no MIDD/MIDB in pack (MIDI disabled)\n");
        return;
    }

    d64_mem_stats(D64_MEM_midi, &st);
    if (st.budget < 32u) {
        log_printf("music: midi pool too small (%lu)\n", (unsigned long)st.budget);
        return;
    }
    d64_mem_reset(D64_MEM_midi);
    row = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_midi, st.budget, 16u);
    if (n64midi_init(&g_midi, row, st.budget, pack_midi_read, NULL, 11025u) != 0) {
        log_printf("music: MIDD invalid or exceeds %luB midi pool\n", (unsigned long)st.budget);
        return;
    }
    g_midi_ready = 1;
    log_printf("music: libn64midi ready songs=%lu row=%lu/%lu\n",
               (unsigned long)g_midi.songs,
               (unsigned long)g_midi.row_bytes,
               (unsigned long)st.budget);
}

int d64_music_play(const char *song_name, int loop, int restart)
{
    if (!g_midi_ready || !song_name)
        return -1;
    return n64midi_play(&g_midi, song_name, loop, restart);
}

int d64_music_play_index(uint32_t index, int loop, int restart)
{
    if (!g_midi_ready)
        return -1;
    return n64midi_play_index(&g_midi, index, loop, restart);
}

void d64_music_stop(void)
{
    if (g_midi_ready)
        n64midi_stop(&g_midi);
}

void d64_music_volume(uint32_t vol_0_255)
{
    g_music_vol = (vol_0_255 > 255u) ? 255u : vol_0_255;
}

void d64_music_plan(uint32_t frames, uint32_t room, n64midi_job_t *job, uint32_t job_cap)
{
    if (!g_midi_ready || !job)
        return;
    n64midi_plan(&g_midi, frames, room, g_music_vol, job, job_cap);
}

void d64_music_report(void)
{
    n64midi_stats_t s;
    if (!g_midi_ready)
        return;
    n64midi_stats(&g_midi, &s);
    log_printf("music: songs=%lu starts=%lu notes=%lu loops=%lu peak=%lu stolen=%lu playing=%u\n",
               (unsigned long)s.songs, (unsigned long)s.starts,
               (unsigned long)s.notes, (unsigned long)s.loops,
               (unsigned long)s.peak, (unsigned long)s.stolen,
               (unsigned)s.playing);
}

int d64_music_available(void)
{
    return g_midi_ready;
}
