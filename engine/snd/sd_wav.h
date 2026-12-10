/* SPDX-License-Identifier: MIT */
/* Pure C99 RIFF .WAV (PCM + MS IMA-ADPCM) streaming decoder shared by N64 and host. */
#ifndef D64_ENGINE_SND_SD_WAV_H
#define D64_ENGINE_SND_SD_WAV_H

#include <stdint.h>

#define D64_WAV_FMT_PCM       0x0001u
#define D64_WAV_FMT_IMA_ADPCM 0x0011u
#define D64_SD_WAV_BUF_SIZE   16384u

typedef struct {
    void *user;
    /* Read up to `bytes` into `dst`. Returns >0 bytes read, 0 on EOF, <0 on error. */
    int (*read)(void *user, void *dst, uint32_t bytes);
    /* Seek to absolute byte `offset` from start of file. Returns 0 on success, <0 on error. */
    int (*seek)(void *user, uint32_t offset);
} d64_sd_reader_t;

typedef struct {
    d64_sd_reader_t reader;
    uint8_t *buf;
    uint32_t buf_cap;
    uint32_t buf_pos;
    uint32_t buf_len;

    uint16_t format_tag;
    uint16_t channels;
    uint16_t bits_per_sample;
    uint16_t block_align;
    uint32_t sample_rate;
    uint32_t out_rate;

    uint32_t data_offset;
    uint32_t data_size;
    uint32_t data_read;

    uint32_t phase_q16;
    uint32_t step_q16;
    int16_t  cur_l;
    int16_t  cur_r;
    int16_t  next_l;
    int16_t  next_r;
    uint8_t  have_cur;
    uint8_t  have_next;

    uint32_t adpcm_block_rem;
    int32_t  adpcm_pred[2];
    int8_t   adpcm_idx[2];
    int16_t  adpcm_fifo_l[8];
    int16_t  adpcm_fifo_r[8];
    uint8_t  adpcm_fifo_pos;
    uint8_t  adpcm_fifo_len;

    uint8_t  loop;
    uint8_t  active;
    uint8_t  eof;
    uint8_t  err;
} d64_sd_wav_t;

/* Parse RIFF/WAVE header and prepare streaming into caller-provided `buf` (`buf_cap >= 256`).
 * Returns 0 on success, -1 on unsupported or malformed WAV. */
int d64_sd_wav_open(d64_sd_wav_t *w, const d64_sd_reader_t *reader,
                    uint8_t *buf, uint32_t buf_cap, uint32_t out_rate, int loop);

/* Mark decoder inactive and clear state (does not close caller's underlying reader). */
void d64_sd_wav_close(d64_sd_wav_t *w);

/* Decode `frames` stereo 16-bit PCM frames into `out_stereo` scaled by `vol_0_255`.
 * Zero-fills any remaining frames on EOF/error. Returns frames decoded (>0 while active). */
uint32_t d64_sd_wav_decode(d64_sd_wav_t *w, int16_t *out_stereo,
                           uint32_t frames, uint32_t vol_0_255);

/* Additively mix `frames` decoded stereo 16-bit frames into `io_stereo` with int16 saturation. */
uint32_t d64_sd_wav_mix_add(d64_sd_wav_t *w, int16_t *io_stereo,
                            uint32_t frames, uint32_t vol_0_255);

#endif
