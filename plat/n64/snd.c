/* SPDX-License-Identifier: MIT */
/* Allocation-free N64 audio output: 8-voice 3D stereo IMA-ADPCM/PCM DSFX mixer + libn64midi (11,025 Hz stereo). */
#include <libdragon.h>
#include <stdint.h>
#include <string.h>
#include "d64/game.h"
#include "d64/mem.h"
#include "d64/pack.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/snd/music.h"
#include "engine/snd/sd_music.h"
#include "n64midi/mix.h"
#include "plat/n64/heap.h"

#define SND_VOICES 8
#define SND_RATE   11025

static const int16_t k_ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int8_t k_ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

typedef struct {
    const uint8_t *data;
    uint32_t count;
    uint32_t pos_q8;
    uint32_t step_q8;
    uint32_t decoded_pos;
    uint32_t age;
    int32_t  pred;
    int8_t   idx;
    uint8_t  is_adpcm;
    uint8_t  vol;
    uint8_t  gain_l;
    uint8_t  gain_r;
    uint8_t  active;
} voice_t;

static voice_t voices[SND_VOICES];
static const uint8_t *sfx_base;
static const d64_sfx_hdr_t *sfx_hdr;
static int audio_ready;
static uint32_t voice_gen;
static uint32_t job_seq;
static uint8_t midi_job_buf[N64MIDI_JOB_MAX] __attribute__((aligned(16)));

void sys_snd_init(const uint8_t *base, const d64_sfx_hdr_t *hdr)
{
    sfx_base = base;
    sfx_hdr = hdr;
    if (!audio_ready) {
        memset(voices, 0, sizeof(voices));
        voice_gen = 0u;
        sys_heap_boot_pool_begin(D64_MEM_audio);
        audio_init(SND_RATE, 4);
        n64midi_rsp_init();
        sys_heap_boot_pool_end();
        sys_sd_music_init();
        audio_ready = 1;
    }
    if (hdr) {
        log_printf("snd: DSFX bound count=%lu bytes=%lu voices=%u rate=%uHz (+libn64midi RSP)\n",
                   (unsigned long)hdr->count, (unsigned long)hdr->total_bytes,
                   (unsigned)SND_VOICES, (unsigned)SND_RATE);
    }
}

void sys_snd_play_3d(unsigned sfx_id, uint8_t vol, int8_t pan)
{
    const d64_sfx_entry_t *entries;
    const d64_sfx_entry_t *e;
    int pick = -1, i;
    int32_t p_clamped, l_pan, r_pan;

    if (!audio_ready || !g_d64_opts.sfx_on || !sfx_base || !sfx_hdr ||
        sfx_id >= sfx_hdr->count || vol == 0u)
        return;

    entries = (const d64_sfx_entry_t *)(sfx_base + sizeof(*sfx_hdr));
    e = &entries[sfx_id];
    if (!e->sample_count)
        return;

    for (i = 0; i < SND_VOICES; ++i) {
        if (!voices[i].active) {
            pick = i;
            break;
        }
    }
    if (pick < 0) {
        /* Steal quietest voice (oldest on tie). */
        pick = 0;
        for (i = 1; i < SND_VOICES; ++i) {
            if (voices[i].vol < voices[pick].vol ||
                (voices[i].vol == voices[pick].vol && voices[i].age < voices[pick].age)) {
                pick = i;
            }
        }
    }

    p_clamped = (int32_t)pan;
    if (p_clamped < -127) p_clamped = -127;
    else if (p_clamped > 127) p_clamped = 127;

    l_pan = (p_clamped <= 0) ? 255 : (255 - p_clamped * 2);
    r_pan = (p_clamped >= 0) ? 255 : (255 + p_clamped * 2);
    if (l_pan < 32) l_pan = 32;
    if (r_pan < 32) r_pan = 32;

    voices[pick].data        = sfx_base + e->data_off;
    voices[pick].count       = e->sample_count;
    voices[pick].pos_q8      = 0u;
    voices[pick].step_q8     = (e->rate_hz * 256u) / SND_RATE;
    if (!voices[pick].step_q8)
        voices[pick].step_q8 = 256u;
    voices[pick].decoded_pos = 0u;
    voices[pick].pred        = 0;
    voices[pick].idx         = 0;
    voices[pick].is_adpcm    = (e->flags & D64_SFX_FLAG_ADPCM) ? 1u : 0u;
    voices[pick].vol         = vol;
    voices[pick].gain_l      = (uint8_t)(((uint32_t)vol * (uint32_t)l_pan) >> 8);
    voices[pick].gain_r      = (uint8_t)(((uint32_t)vol * (uint32_t)r_pan) >> 8);
    voices[pick].age         = ++voice_gen;
    voices[pick].active      = 1u;
}

void sys_snd_play(unsigned sfx_id)
{
    sys_snd_play_3d(sfx_id, 255u, 0);
}

static inline void voice_adpcm_step(voice_t *vc, uint32_t sample_idx)
{
    uint8_t byte = vc->data[sample_idx >> 1];
    uint8_t nib = (sample_idx & 1u) ? (uint8_t)((byte >> 4) & 0x0fu) : (uint8_t)(byte & 0x0fu);
    int32_t step = k_ima_step_table[(uint8_t)vc->idx];
    int32_t diff = step >> 3;
    int32_t ni;
    if (nib & 1u) diff += step >> 2;
    if (nib & 2u) diff += step >> 1;
    if (nib & 4u) diff += step;
    if (nib & 8u) vc->pred -= diff;
    else          vc->pred += diff;
    if (vc->pred > 32767)       vc->pred = 32767;
    else if (vc->pred < -32768) vc->pred = -32768;
    ni = (int32_t)vc->idx + (int32_t)k_ima_index_table[nib];
    if (ni < 0)       ni = 0;
    else if (ni > 88) ni = 88;
    vc->idx = (int8_t)ni;
}

void sys_snd_frame(void)
{
    if (!audio_ready)
        return;
    while (audio_can_write()) {
        int16_t *buf = audio_write_begin();
        int frames = audio_get_buffer_length();
        int done = 0;
        while (done < frames) {
            int chunk = frames - done;
            int16_t midi_pcm[N64MIDI_MIX_MAX * 2];
            int i, v;
            if (chunk > (int)N64MIDI_MIX_MAX)
                chunk = (int)N64MIDI_MIX_MAX;
            if (d64_music_sd_active() && d64_music_sd_mix(midi_pcm, (uint32_t)chunk) == 0) {
                /* SD WAV stereo PCM already scaled by music volume into midi_pcm[]. */
            } else if (d64_music_midi_available()) {
                n64midi_job_t *job = (n64midi_job_t *)(void *)midi_job_buf;
                n64midi_job_begin(job, ++job_seq, (uint32_t)chunk);
                d64_music_plan((uint32_t)chunk, N64MIDI_VOICES, job, sizeof(midi_job_buf));
                n64midi_mix_exec(job, midi_pcm);
            } else {
                memset(midi_pcm, 0, (size_t)chunk * 4u);
            }
            for (i = 0; i < chunk; ++i) {
                int32_t ml = midi_pcm[i * 2 + 0];
                int32_t mr = midi_pcm[i * 2 + 1];
                for (v = 0; v < SND_VOICES; ++v) {
                    voice_t *vc = &voices[v];
                    uint32_t target_idx;
                    int32_t sample16;
                    if (!vc->active)
                        continue;
                    target_idx = vc->pos_q8 >> 8;
                    if (target_idx >= vc->count) {
                        vc->active = 0u;
                        continue;
                    }
                    if (vc->is_adpcm) {
                        while (vc->decoded_pos <= target_idx) {
                            voice_adpcm_step(vc, vc->decoded_pos);
                            vc->decoded_pos++;
                        }
                        sample16 = vc->pred;
                    } else {
                        sample16 = (int32_t)((const int8_t *)vc->data)[target_idx] << 8;
                    }
                    ml += (sample16 * (int32_t)vc->gain_l) >> 9;
                    mr += (sample16 * (int32_t)vc->gain_r) >> 9;
                    vc->pos_q8 += vc->step_q8;
                }
                if (ml > 32767) ml = 32767; else if (ml < -32768) ml = -32768;
                if (mr > 32767) mr = 32767; else if (mr < -32768) mr = -32768;
                buf[(done + i) * 2 + 0] = (int16_t)ml;
                buf[(done + i) * 2 + 1] = (int16_t)mr;
            }
            done += chunk;
        }
        audio_write_end();
    }
}
