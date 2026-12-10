/* SPDX-License-Identifier: MIT */
/* Platform interface for optional zero-heap SD card streaming WAV music. */
#ifndef D64_ENGINE_SND_SD_MUSIC_H
#define D64_ENGINE_SND_SD_MUSIC_H

#include <stdint.h>

/* Initialize flashcart SD / host SD music backend (carves 16 KiB stream buffer from D64_MEM_audio). */
void sys_sd_music_init(void);

/* Returns 1 if SD card / host SD music directory is mounted and available, 0 otherwise. */
int  sys_sd_music_present(void);

/* Open a WAV file by virtual SD path (e.g. "0:/descent64/music/d2/track03.wav").
 * Returns 0 on success, -1 if not found or unsupported/malformed WAV. */
int  sys_sd_music_open(const char *path, uint32_t out_rate, int loop);

/* Close any active SD WAV stream cleanly. */
void sys_sd_music_close(void);

/* Returns 1 if an SD WAV stream is currently open and active. */
int  sys_sd_music_active(void);

/* Decode `frames` stereo 16-bit PCM frames scaled by `vol_0_255` into `out_stereo`.
 * Returns 0 on success, -1 on read error or end-of-stream (auto-closes stream). */
int  sys_sd_music_mix(int16_t *out_stereo, uint32_t frames, uint32_t vol_0_255);

#endif
