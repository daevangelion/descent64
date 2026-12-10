/* SPDX-License-Identifier: MIT */
/* Pure C99 RIFF .WAV (PCM + MS IMA-ADPCM) streaming decoder shared by N64 and host. */
#include <string.h>
#include "engine/snd/sd_wav.h"

static const int16_t k_wav_ima_step[89] = {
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

static const int8_t k_wav_ima_idx[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static uint16_t rd_u16_le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t rd_s16_le(const uint8_t *p)
{
    return (int16_t)rd_u16_le(p);
}

static uint32_t rd_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int read_exact(const d64_sd_reader_t *r, void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    uint32_t got = 0u;
    while (got < n) {
        int rc = r->read(r->user, p + got, n - got);
        if (rc <= 0)
            return -1;
        got += (uint32_t)rc;
    }
    return 0;
}

static int16_t ima_decode_nibble(int32_t *pred, int8_t *idx, uint8_t nib)
{
    int32_t step = k_wav_ima_step[(uint8_t)(*idx)];
    int32_t diff = step >> 3;
    int32_t p = *pred;
    int32_t ni;

    if (nib & 1u) diff += step >> 2;
    if (nib & 2u) diff += step >> 1;
    if (nib & 4u) diff += step;
    if (nib & 8u) p -= diff;
    else          p += diff;
    if (p > 32767)       p = 32767;
    else if (p < -32768) p = -32768;

    ni = (int32_t)(*idx) + (int32_t)k_wav_ima_idx[nib & 0x0fu];
    if (ni < 0)       ni = 0;
    else if (ni > 88) ni = 88;

    *pred = p;
    *idx = (int8_t)ni;
    return (int16_t)p;
}

/* Read `n` bytes from buffered `data` chunk. Returns bytes copied (< n on data-chunk EOF or error). */
static uint32_t stream_read_data(d64_sd_wav_t *w, uint8_t *dst, uint32_t n)
{
    uint32_t copied = 0u;
    while (copied < n) {
        uint32_t avail = w->buf_len - w->buf_pos;
        if (avail > 0u) {
            uint32_t take = n - copied;
            if (take > avail)
                take = avail;
            memcpy(dst + copied, w->buf + w->buf_pos, take);
            w->buf_pos += take;
            copied += take;
            continue;
        }
        if (w->data_read >= w->data_size)
            break;
        {
            uint32_t rem = w->data_size - w->data_read;
            uint32_t want = (rem < w->buf_cap) ? rem : w->buf_cap;
            int rc = w->reader.read(w->reader.user, w->buf, want);
            if (rc < 0) {
                w->err = 1u;
                break;
            }
            if (rc == 0) {
                w->data_read = w->data_size;
                break;
            }
            w->buf_pos = 0u;
            w->buf_len = (uint32_t)rc;
            w->data_read += (uint32_t)rc;
        }
    }
    return copied;
}

static int stream_rewind_data(d64_sd_wav_t *w)
{
    if (w->reader.seek(w->reader.user, w->data_offset) != 0) {
        w->err = 1u;
        return -1;
    }
    w->buf_pos = 0u;
    w->buf_len = 0u;
    w->data_read = 0u;
    w->adpcm_block_rem = 0u;
    w->adpcm_fifo_pos = 0u;
    w->adpcm_fifo_len = 0u;
    return 0;
}

static int decode_pcm_frame(d64_sd_wav_t *w, int16_t *out_l, int16_t *out_r)
{
    uint8_t raw[4];
    uint32_t fbytes = (uint32_t)w->channels * (uint32_t)(w->bits_per_sample >> 3);
    if (stream_read_data(w, raw, fbytes) < fbytes)
        return 0;

    if (w->bits_per_sample == 8u) {
        int16_t l = (int16_t)(((int32_t)raw[0] - 128) << 8);
        int16_t r = (w->channels == 2u) ? (int16_t)(((int32_t)raw[1] - 128) << 8) : l;
        *out_l = l;
        *out_r = r;
    } else {
        int16_t l = rd_s16_le(raw);
        int16_t r = (w->channels == 2u) ? rd_s16_le(raw + 2) : l;
        *out_l = l;
        *out_r = r;
    }
    return 1;
}

static int decode_ima_frame(d64_sd_wav_t *w, int16_t *out_l, int16_t *out_r)
{
    for (;;) {
        if (w->adpcm_fifo_pos < w->adpcm_fifo_len) {
            *out_l = w->adpcm_fifo_l[w->adpcm_fifo_pos];
            *out_r = w->adpcm_fifo_r[w->adpcm_fifo_pos];
            w->adpcm_fifo_pos++;
            return 1;
        }

        if (w->adpcm_block_rem == 0u) {
            /* Start a new MS IMA-ADPCM block: 4-byte header per channel. */
            uint8_t hdr[8];
            uint32_t hlen = (uint32_t)w->channels * 4u;
            if (stream_read_data(w, hdr, hlen) < hlen)
                return 0;

            for (uint16_t ch = 0u; ch < w->channels; ++ch) {
                uint8_t sidx = hdr[ch * 4u + 2u];
                if (sidx > 88u)
                    sidx = 88u;
                w->adpcm_pred[ch] = (int32_t)rd_s16_le(hdr + ch * 4u);
                w->adpcm_idx[ch]  = (int8_t)sidx;
            }
            if (w->channels == 1u) {
                w->adpcm_pred[1] = w->adpcm_pred[0];
                w->adpcm_idx[1]  = w->adpcm_idx[0];
            }
            w->adpcm_block_rem = (w->block_align > hlen) ? ((uint32_t)w->block_align - hlen) : 0u;
            w->adpcm_fifo_l[0] = (int16_t)w->adpcm_pred[0];
            w->adpcm_fifo_r[0] = (int16_t)w->adpcm_pred[1];
            w->adpcm_fifo_pos  = 0u;
            w->adpcm_fifo_len  = 1u;
            continue;
        }

        if (w->channels == 2u) {
            /* Stereo MS IMA-ADPCM: 4 bytes (8 samples) Left, then 4 bytes (8 samples) Right. */
            if (w->adpcm_block_rem < 8u) {
                uint8_t skip[8];
                (void)stream_read_data(w, skip, w->adpcm_block_rem);
                w->adpcm_block_rem = 0u;
                continue;
            }
            uint8_t words[8];
            if (stream_read_data(w, words, 8u) < 8u)
                return 0;
            w->adpcm_block_rem -= 8u;
            for (unsigned i = 0u; i < 4u; ++i) {
                w->adpcm_fifo_l[i * 2u + 0u] = ima_decode_nibble(&w->adpcm_pred[0], &w->adpcm_idx[0], (uint8_t)(words[i] & 0x0fu));
                w->adpcm_fifo_l[i * 2u + 1u] = ima_decode_nibble(&w->adpcm_pred[0], &w->adpcm_idx[0], (uint8_t)((words[i] >> 4) & 0x0fu));
                w->adpcm_fifo_r[i * 2u + 0u] = ima_decode_nibble(&w->adpcm_pred[1], &w->adpcm_idx[1], (uint8_t)(words[4u + i] & 0x0fu));
                w->adpcm_fifo_r[i * 2u + 1u] = ima_decode_nibble(&w->adpcm_pred[1], &w->adpcm_idx[1], (uint8_t)((words[4u + i] >> 4) & 0x0fu));
            }
            w->adpcm_fifo_pos = 0u;
            w->adpcm_fifo_len = 8u;
        } else {
            /* Mono MS IMA-ADPCM: sequential bytes, low nibble first. */
            uint32_t take = (w->adpcm_block_rem < 4u) ? w->adpcm_block_rem : 4u;
            uint8_t bytes[4];
            if (stream_read_data(w, bytes, take) < take)
                return 0;
            w->adpcm_block_rem -= take;
            for (uint32_t i = 0u; i < take; ++i) {
                int16_t s0 = ima_decode_nibble(&w->adpcm_pred[0], &w->adpcm_idx[0], (uint8_t)(bytes[i] & 0x0fu));
                int16_t s1 = ima_decode_nibble(&w->adpcm_pred[0], &w->adpcm_idx[0], (uint8_t)((bytes[i] >> 4) & 0x0fu));
                w->adpcm_fifo_l[i * 2u + 0u] = s0;
                w->adpcm_fifo_r[i * 2u + 0u] = s0;
                w->adpcm_fifo_l[i * 2u + 1u] = s1;
                w->adpcm_fifo_r[i * 2u + 1u] = s1;
            }
            w->adpcm_fifo_pos = 0u;
            w->adpcm_fifo_len = (uint8_t)(take * 2u);
        }
    }
}

static int wav_next_input_frame(d64_sd_wav_t *w, int16_t *out_l, int16_t *out_r)
{
    for (int attempt = 0; attempt < 2; ++attempt) {
        int ok = (w->format_tag == D64_WAV_FMT_IMA_ADPCM)
                     ? decode_ima_frame(w, out_l, out_r)
                     : decode_pcm_frame(w, out_l, out_r);
        if (ok)
            return 1;
        if (w->err || !w->loop || attempt > 0) {
            w->eof = 1u;
            return 0;
        }
        if (stream_rewind_data(w) != 0) {
            w->eof = 1u;
            return 0;
        }
    }
    w->eof = 1u;
    return 0;
}

int d64_sd_wav_open(d64_sd_wav_t *w, const d64_sd_reader_t *reader,
                    uint8_t *buf, uint32_t buf_cap, uint32_t out_rate, int loop)
{
    uint8_t hdr[12];
    uint32_t pos = 12u;
    uint32_t riff_end;
    int have_fmt = 0, have_data = 0;

    if (!w)
        return -1;
    memset(w, 0, sizeof(*w));
    if (!reader || !reader->read || !reader->seek || !buf || buf_cap < 256u || out_rate == 0u)
        return -1;

    if (reader->seek(reader->user, 0u) != 0)
        return -1;
    if (read_exact(reader, hdr, 12u) != 0)
        return -1;
    if (memcmp(hdr + 0, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0)
        return -1;

    riff_end = rd_u32_le(hdr + 4) + 8u;
    if (riff_end < 20u)
        return -1;

    for (unsigned chunks = 0u; chunks < 64u && pos + 8u <= riff_end; ++chunks) {
        uint8_t ckh[8];
        uint32_t ck_size;
        uint32_t next_pos;

        if (reader->seek(reader->user, pos) != 0)
            return -1;
        if (read_exact(reader, ckh, 8u) != 0)
            break;
        ck_size = rd_u32_le(ckh + 4);
        pos += 8u;
        next_pos = pos + ck_size + (ck_size & 1u);
        if (next_pos < pos)
            return -1;

        if (memcmp(ckh, "fmt ", 4) == 0 && ck_size >= 16u) {
            uint8_t fmt[16];
            if (read_exact(reader, fmt, 16u) != 0)
                return -1;
            w->format_tag      = rd_u16_le(fmt + 0);
            w->channels        = rd_u16_le(fmt + 2);
            w->sample_rate     = rd_u32_le(fmt + 4);
            w->block_align     = rd_u16_le(fmt + 12);
            w->bits_per_sample = rd_u16_le(fmt + 14);
            have_fmt = 1;
        } else if (memcmp(ckh, "data", 4) == 0) {
            w->data_offset = pos;
            w->data_size   = ck_size;
            have_data = 1;
            if (have_fmt)
                break;
        }
        pos = next_pos;
    }

    if (!have_fmt || !have_data || w->data_size == 0u)
        return -1;
    if (w->channels != 1u && w->channels != 2u)
        return -1;
    if (w->sample_rate < 8000u || w->sample_rate > 48000u)
        return -1;

    if (w->format_tag == D64_WAV_FMT_PCM) {
        if (w->bits_per_sample != 8u && w->bits_per_sample != 16u)
            return -1;
        if (w->block_align == 0u)
            w->block_align = (uint16_t)(w->channels * (w->bits_per_sample >> 3));
    } else if (w->format_tag == D64_WAV_FMT_IMA_ADPCM) {
        if (w->bits_per_sample != 4u || w->block_align < (uint16_t)(4u * w->channels))
            return -1;
    } else {
        return -1;
    }

    w->reader   = *reader;
    w->buf      = buf;
    w->buf_cap  = buf_cap;
    w->out_rate = out_rate;
    w->step_q16 = (uint32_t)(((uint64_t)w->sample_rate << 16) / (uint64_t)out_rate);
    if (w->step_q16 == 0u)
        w->step_q16 = 65536u;
    w->loop     = loop ? 1u : 0u;

    if (stream_rewind_data(w) != 0)
        return -1;

    w->active = 1u;
    return 0;
}

void d64_sd_wav_close(d64_sd_wav_t *w)
{
    if (!w)
        return;
    w->active = 0u;
    w->eof = 1u;
}

static uint32_t wav_render_internal(d64_sd_wav_t *w, int16_t *stereo,
                                    uint32_t frames, uint32_t vol_0_255, int additive)
{
    uint32_t i;
    int32_t vol;

    if (!w || !stereo || frames == 0u)
        return 0u;
    if (!w->active || w->err || w->eof) {
        if (!additive)
            memset(stereo, 0, (size_t)frames * 4u);
        return 0u;
    }

    vol = (vol_0_255 > 255u) ? 255 : (int32_t)vol_0_255;

    if (!w->have_cur) {
        if (!wav_next_input_frame(w, &w->cur_l, &w->cur_r)) {
            w->active = 0u;
            if (!additive)
                memset(stereo, 0, (size_t)frames * 4u);
            return 0u;
        }
        w->have_cur = 1u;
    }
    if (!w->have_next) {
        if (wav_next_input_frame(w, &w->next_l, &w->next_r)) {
            w->have_next = 1u;
        } else {
            w->next_l = w->cur_l;
            w->next_r = w->cur_r;
        }
    }

    for (i = 0u; i < frames; ++i) {
        int32_t frac = (int32_t)(w->phase_q16 & 0xffffu);
        int32_t sl = (int32_t)w->cur_l + (((int32_t)(w->next_l - w->cur_l) * frac) >> 16);
        int32_t sr = (int32_t)w->cur_r + (((int32_t)(w->next_r - w->cur_r) * frac) >> 16);

        sl = (sl * vol) >> 8;
        sr = (sr * vol) >> 8;

        if (additive) {
            sl += (int32_t)stereo[i * 2u + 0u];
            sr += (int32_t)stereo[i * 2u + 1u];
        }
        if (sl > 32767)       sl = 32767;
        else if (sl < -32768) sl = -32768;
        if (sr > 32767)       sr = 32767;
        else if (sr < -32768) sr = -32768;

        stereo[i * 2u + 0u] = (int16_t)sl;
        stereo[i * 2u + 1u] = (int16_t)sr;

        w->phase_q16 += w->step_q16;
        while (w->phase_q16 >= 65536u) {
            w->phase_q16 -= 65536u;
            if (!w->have_next) {
                w->have_cur = 0u;
                w->active = 0u;
                w->eof = 1u;
                ++i;
                if (!additive && i < frames)
                    memset(stereo + i * 2u, 0, (size_t)(frames - i) * 4u);
                return i;
            }
            w->cur_l = w->next_l;
            w->cur_r = w->next_r;
            if (wav_next_input_frame(w, &w->next_l, &w->next_r)) {
                w->have_next = 1u;
            } else {
                w->have_next = 0u;
                w->next_l = w->cur_l;
                w->next_r = w->cur_r;
            }
        }
    }
    return frames;
}

uint32_t d64_sd_wav_decode(d64_sd_wav_t *w, int16_t *out_stereo,
                           uint32_t frames, uint32_t vol_0_255)
{
    return wav_render_internal(w, out_stereo, frames, vol_0_255, 0);
}

uint32_t d64_sd_wav_mix_add(d64_sd_wav_t *w, int16_t *io_stereo,
                            uint32_t frames, uint32_t vol_0_255)
{
    return wav_render_internal(w, io_stereo, frames, vol_0_255, 1);
}
