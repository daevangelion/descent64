/* SPDX-License-Identifier: MIT */
/* Engine music service: probes flashcart SD .WAV tracks first (PCM / MS IMA-ADPCM),
 * falling back seamlessly to libn64midi GM MIDI from D64F MIDD/MIDB + 96 KiB midi pool. */
#include <string.h>
#include "d64/game.h"
#include "d64/io.h"
#include "d64/mem.h"
#include "d64/pack.h"
#include "d64/res.h"
#include "engine/core/fmt.h"
#include "engine/core/log.h"
#include "engine/snd/music.h"
#include "engine/snd/sd_music.h"

#define D64_MUSIC_RATE 11025u

static n64midi_t g_midi;
static d64_file_t g_midd_file;
static d64_file_t g_midb_file;
static uint32_t g_music_vol = 220u;
static int g_midi_ready;
static int g_sd_active;
static int g_cur_loop;
static char g_cur_song[32];
static char g_last_song_name[32];
static uint32_t g_last_level_idx;
static int g_last_is_level;
static int g_last_loop = 1;
static int g_last_valid;

static int pack_midi_read(void *user, int bank, uint32_t offset, void *dst, uint32_t size)
{
    const d64_file_t *f = (bank == 0) ? &g_midd_file : &g_midb_file;
    (void)user;
    if (!f->size || offset + size > f->size)
        return -1;
    return d64_io_read_sync(dst, f->offset + offset, size);
}

static void fold_song_lower(const char *src, char out[24])
{
    unsigned i = 0u;
    if (src) {
        while (src[i] && src[i] != '.' && i < 23u) {
            char c = src[i];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c + ('a' - 'A'));
            out[i++] = c;
        }
    }
    out[i] = '\0';
}

static int parse_game_track_num(const char *lc, uint32_t *out_num)
{
    if (strncmp(lc, "game", 4) != 0)
        return 0;
    if (lc[4] < '0' || lc[4] > '9' || lc[5] < '0' || lc[5] > '9' || lc[6] != '\0')
        return 0;
    {
        uint32_t v = (uint32_t)(lc[4] - '0') * 10u + (uint32_t)(lc[5] - '0');
        if (v < 1u || v > 22u)
            return 0;
        *out_num = v;
        return 1;
    }
}

static int try_open_sd_path(const char *path, int loop)
{
    if (sys_sd_music_open(path, D64_MUSIC_RATE, loop) == 0) {
        log_printf("sd_music: streaming %s\n", path);
        return 0;
    }
    return -1;
}

static int try_open_sd_dir_song(const char *dir, const char *lc, const char *alt_lc, int loop)
{
    char path[96];
    if (lc && lc[0]) {
        d64_snprintf(path, sizeof(path), "%s%s.wav", dir, lc);
        if (try_open_sd_path(path, loop) == 0)
            return 0;
    }
    if (alt_lc && alt_lc[0]) {
        d64_snprintf(path, sizeof(path), "%s%s.wav", dir, alt_lc);
        if (try_open_sd_path(path, loop) == 0)
            return 0;
    }
    return -1;
}

static int try_open_sd_dir_track(const char *dir, uint32_t track_num, int loop)
{
    char path[96];
    if (track_num == 0u)
        return -1;
    d64_snprintf(path, sizeof(path), "%strack%02u.wav", dir, (unsigned)track_num);
    return try_open_sd_path(path, loop);
}

static int try_open_sd_song_ex(const char *lc, const char *alt_lc, uint32_t track_num, int loop)
{
    uint32_t flags = d64_res_manifest()->flags;
    int is_d2 = (flags & D64_GAME_FLAG_D2) != 0u;
    int is_d1 = (flags & D64_GAME_FLAG_D1) != 0u;

    if (!g_d64_opts.music_on || g_d64_opts.music_source == D64_MUSIC_SRC_MIDI ||
        !sys_sd_music_present() || !lc || !lc[0])
        return -1;

    if (g_d64_opts.music_source == D64_MUSIC_SRC_SD_MIDI) {
        if (is_d2) {
            if (try_open_sd_dir_song("0:/descent64/music/d2_midi/", lc, alt_lc, loop) == 0)
                return 0;
        } else if (is_d1) {
            if (try_open_sd_dir_song("0:/descent64/music/d1/", lc, alt_lc, loop) == 0)
                return 0;
        }
        return try_open_sd_dir_song("0:/descent64/music/", lc, alt_lc, loop);
    }

    if (is_d2) {
        if (try_open_sd_dir_track("0:/descent64/music/d2/", track_num, loop) == 0)
            return 0;
        if (try_open_sd_dir_song("0:/descent64/music/d2/", lc, alt_lc, loop) == 0)
            return 0;
        if (try_open_sd_dir_song("0:/descent64/music/d2_midi/", lc, alt_lc, loop) == 0)
            return 0;
        if (try_open_sd_dir_song("0:/descent64/music/", lc, alt_lc, loop) == 0)
            return 0;
        return try_open_sd_dir_track("0:/descent64/music/", track_num, loop);
    }
    if (is_d1) {
        if (try_open_sd_dir_song("0:/descent64/music/d1/", lc, alt_lc, loop) == 0)
            return 0;
        if (try_open_sd_dir_track("0:/descent64/music/d1/", track_num, loop) == 0)
            return 0;
    }
    if (try_open_sd_dir_song("0:/descent64/music/", lc, alt_lc, loop) == 0)
        return 0;
    return try_open_sd_dir_track("0:/descent64/music/", track_num, loop);
}

static int try_open_sd_song(const char *lc, int loop)
{
    uint32_t flags = d64_res_manifest()->flags;
    uint32_t track_num = 0u;

    if (!lc || !lc[0])
        return -1;

    /* Determine optional Redbook track alias (track02..track24.wav). */
    if (flags & D64_GAME_FLAG_D2) {
        uint32_t gn = 0u;
        if (strcmp(lc, "descent") == 0 || strcmp(lc, "briefing") == 0 || strcmp(lc, "credits") == 0) {
            track_num = 2u;
        } else if (parse_game_track_num(lc, &gn)) {
            track_num = ((gn - 1u) % 7u) + 3u;
        }
    } else if (flags & D64_GAME_FLAG_D1) {
        uint32_t gn = 0u;
        if (strcmp(lc, "descent") == 0) {
            track_num = 2u;
        } else if (parse_game_track_num(lc, &gn)) {
            track_num = gn + 2u;
        }
    }
    return try_open_sd_song_ex(lc, NULL, track_num, loop);
}

void d64_music_init(void)
{
    uint8_t *row;
    d64_mem_stats_t st;

    g_midi_ready = 0;
    g_sd_active = 0;
    g_cur_loop = 1;
    g_cur_song[0] = '\0';
    g_last_song_name[0] = '\0';
    g_last_level_idx = 0u;
    g_last_is_level = 0;
    g_last_loop = 1;
    g_last_valid = 0;

    sys_sd_music_init();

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
    if (n64midi_init(&g_midi, row, st.budget, pack_midi_read, NULL, D64_MUSIC_RATE) != 0) {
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
    char lc[24];
    if (!song_name || !song_name[0])
        return -1;

    d64_snprintf(g_last_song_name, sizeof(g_last_song_name), "%s", song_name);
    g_last_is_level = 0;
    g_last_loop = loop;
    g_last_valid = 1;

    fold_song_lower(song_name, lc);
    if (!g_d64_opts.music_on) {
        sys_sd_music_close();
        g_sd_active = 0;
        g_cur_loop = loop;
        d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", lc);
        if (g_midi_ready)
            n64midi_stop(&g_midi);
        return 0;
    }
    if (!restart && g_cur_song[0] && strcmp(g_cur_song, lc) == 0 &&
        (g_sd_active ? (g_d64_opts.music_source != D64_MUSIC_SRC_MIDI && sys_sd_music_active())
                     : g_midi_ready)) {
        return 0;
    }

    if (try_open_sd_song(lc, loop) == 0) {
        if (g_midi_ready)
            n64midi_stop(&g_midi);
        g_sd_active = 1;
        g_cur_loop = loop;
        d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", lc);
        return 0;
    }

    sys_sd_music_close();
    g_sd_active = 0;
    g_cur_loop = loop;
    d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", lc);

    if (!g_midi_ready)
        return -1;
    return n64midi_play(&g_midi, song_name, loop, restart);
}

int d64_music_play_level(uint32_t level_idx)
{
    char song[16];
    uint32_t flags = d64_res_manifest()->flags;

    g_last_level_idx = level_idx;
    g_last_is_level = 1;
    g_last_loop = 1;
    g_last_valid = 1;

    if (!g_d64_opts.music_on) {
        sys_sd_music_close();
        g_sd_active = 0;
        g_cur_loop = 1;
        g_cur_song[0] = '\0';
        if (g_midi_ready)
            n64midi_stop(&g_midi);
        return 0;
    }

    {
        char lc[16], alt_lc[16];
        uint32_t gn  = (level_idx % 22u) + 1u;
        uint32_t gn4 = (level_idx % 4u) + 1u;
        uint32_t tn  = (flags & D64_GAME_FLAG_D2)
                           ? ((level_idx % 7u) + 3u)
                           : ((flags & D64_GAME_FLAG_D1) ? ((level_idx % 22u) + 3u) : 0u);
        d64_snprintf(lc, sizeof(lc), "game%02u", (unsigned)gn);
        alt_lc[0] = '\0';
        if ((flags & D64_GAME_FLAG_D2) && gn != gn4)
            d64_snprintf(alt_lc, sizeof(alt_lc), "game%02u", (unsigned)gn4);
        if (try_open_sd_song_ex(lc, alt_lc[0] ? alt_lc : NULL, tn, 1) == 0) {
            if (g_midi_ready)
                n64midi_stop(&g_midi);
            g_sd_active = 1;
            g_cur_loop = 1;
            d64_snprintf(g_cur_song, sizeof(g_cur_song), "GAME%02u",
                         (unsigned)((level_idx % 7u) + 1u));
            return 0;
        }
    }

    sys_sd_music_close();
    g_sd_active = 0;
    g_cur_loop = 1;
    if (!g_midi_ready)
        return -1;

    d64_snprintf(song, sizeof(song), "GAME%02u", (unsigned)((level_idx % 22u) + 1u));
    if (n64midi_play(&g_midi, song, 1, 1) == 0) {
        d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", song);
        return 0;
    }
    d64_snprintf(song, sizeof(song), "GAME%02u", (unsigned)((level_idx % 7u) + 1u));
    if (n64midi_play(&g_midi, song, 1, 1) == 0) {
        d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", song);
        return 0;
    }
    d64_snprintf(song, sizeof(song), "GAME%02u", (unsigned)((level_idx % 5u) + 1u));
    if (n64midi_play(&g_midi, song, 1, 1) == 0) {
        d64_snprintf(g_cur_song, sizeof(g_cur_song), "%s", song);
        return 0;
    }
    g_cur_song[0] = '\0';
    return n64midi_play_index(&g_midi, 0u, 1, 1);
}

int d64_music_play_index(uint32_t index, int loop, int restart)
{
    sys_sd_music_close();
    g_sd_active = 0;
    g_cur_song[0] = '\0';
    g_cur_loop = loop;
    if (!g_midi_ready)
        return -1;
    return n64midi_play_index(&g_midi, index, loop, restart);
}

void d64_music_stop(void)
{
    sys_sd_music_close();
    g_sd_active = 0;
    g_cur_song[0] = '\0';
    if (g_midi_ready)
        n64midi_stop(&g_midi);
}

void d64_music_volume(uint32_t vol_0_255)
{
    g_music_vol = (vol_0_255 > 255u) ? 255u : vol_0_255;
}

void d64_music_apply_options(void)
{
    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
    if (!g_d64_opts.music_on) {
        sys_sd_music_close();
        g_sd_active = 0;
        if (g_midi_ready)
            n64midi_stop(&g_midi);
        return;
    }
    if (g_sd_active && (g_d64_opts.music_source == D64_MUSIC_SRC_MIDI || g_last_valid)) {
        sys_sd_music_close();
        g_sd_active = 0;
    }
    if (!g_last_valid)
        return;
    if (g_last_is_level) {
        (void)d64_music_play_level(g_last_level_idx);
    } else if (g_last_song_name[0]) {
        if (d64_music_play(g_last_song_name, g_last_loop, 1) != 0 && g_midi_ready)
            (void)n64midi_play_index(&g_midi, 0u, g_last_loop, 1);
    }
}

void d64_music_cycle_mode(int dir)
{
    int st = !g_d64_opts.music_on
                 ? 3
                 : (g_d64_opts.music_source == D64_MUSIC_SRC_SD_MIDI
                        ? 1
                        : (g_d64_opts.music_source == D64_MUSIC_SRC_MIDI ? 2 : 0));
    int ns = (st + dir + 4) % 4;
    if (ns == 0) {
        g_d64_opts.music_on     = 1u;
        g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
    } else if (ns == 1) {
        g_d64_opts.music_on     = 1u;
        g_d64_opts.music_source = D64_MUSIC_SRC_SD_MIDI;
    } else if (ns == 2) {
        g_d64_opts.music_on     = 1u;
        g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
    } else {
        g_d64_opts.music_on     = 0u;
        g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
    }
    d64_music_apply_options();
}

const char *d64_music_mode_label(void)
{
    if (!g_d64_opts.music_on)
        return "OFF";
    if (g_d64_opts.music_source == D64_MUSIC_SRC_MIDI)
        return "MIDI ONLY";
    if (g_d64_opts.music_source == D64_MUSIC_SRC_SD_MIDI)
        return "SD: MIDI WAV";
    if (d64_res_manifest()->flags & D64_GAME_FLAG_D2)
        return "SD: REDBOOK";
    return "AUTO (SD)";
}

void d64_music_plan(uint32_t frames, uint32_t room, n64midi_job_t *job, uint32_t job_cap)
{
    if (!g_midi_ready || g_sd_active || !job)
        return;
    n64midi_plan(&g_midi, frames, room, g_music_vol, job, job_cap);
}

void d64_music_report(void)
{
    n64midi_stats_t s;
    if (!g_midi_ready)
        return;
    n64midi_stats(&g_midi, &s);
    log_printf("music: songs=%lu starts=%lu notes=%lu loops=%lu peak=%lu stolen=%lu playing=%u sd=%d\n",
               (unsigned long)s.songs, (unsigned long)s.starts,
               (unsigned long)s.notes, (unsigned long)s.loops,
               (unsigned long)s.peak, (unsigned long)s.stolen,
               (unsigned)s.playing, d64_music_sd_active());
}

int d64_music_available(void)
{
    return g_midi_ready || sys_sd_music_present();
}

int d64_music_midi_available(void)
{
    return g_midi_ready;
}

int d64_music_sd_active(void)
{
    return g_sd_active && sys_sd_music_active();
}

int d64_music_sd_mix(int16_t *out_stereo, uint32_t frames)
{
    if (!g_sd_active || !sys_sd_music_active())
        return -1;
    if (sys_sd_music_mix(out_stereo, frames, g_music_vol) == 0)
        return 0;

    /* Stream errored or ended: close cleanly and fall back immediately to GM MIDI. */
    sys_sd_music_close();
    g_sd_active = 0;
    if (g_cur_loop && g_midi_ready) {
        if (!g_cur_song[0] || n64midi_play(&g_midi, g_cur_song, g_cur_loop, 1) != 0)
            (void)n64midi_play_index(&g_midi, 0u, g_cur_loop, 1);
    }
    return -1;
}
