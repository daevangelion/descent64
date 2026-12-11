/* SPDX-License-Identifier: MIT */
/* Engine music service: optional flashcart SD .WAV streaming with seamless libn64midi GM fallback. */
#ifndef D64_ENGINE_SND_MUSIC_H
#define D64_ENGINE_SND_MUSIC_H

#include <stdint.h>
#include "n64midi/midi.h"

void d64_music_init(void);
int  d64_music_play(const char *song_name, int loop, int restart);
int  d64_music_play_level(uint32_t level_idx);
int  d64_music_play_index(uint32_t index, int loop, int restart);
void d64_music_stop(void);
void d64_music_volume(uint32_t vol_0_255);
void d64_music_apply_options(void);
void d64_music_cycle_mode(int dir);
const char *d64_music_mode_label(void);
void d64_music_plan(uint32_t frames, uint32_t room, n64midi_job_t *job, uint32_t job_cap);
void d64_music_report(void);
int  d64_music_available(void);
int  d64_music_midi_available(void);
int  d64_music_sd_active(void);
int  d64_music_sd_mix(int16_t *out_stereo, uint32_t frames);

#endif
