/* SPDX-License-Identifier: MIT */
/*
 * d64_midi_cook.c — Pure C99 HMP -> SMF -> libn64midi MIDD/MIDB music cooker.
 *
 * Implements strictly from:
 *   - docs/formats/hmp-midi.md
 *   - docs/formats/gmbk-wasm-patcher.md
 */
#include "d64_midi_cook.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MIDI_NO_LOOP   0xFFFFFFFFu
#define MIDI_MAX_SONGS 12u
#define MIDI_MAX_TRKS  32u

/* --- Dynamic byte buffer --- */
typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} mbuf_t;

static void mbuf_free(mbuf_t *b)
{
    free(b->data);
    b->data = NULL;
    b->len  = 0;
    b->cap  = 0;
}

static int mbuf_reserve(mbuf_t *b, size_t extra)
{
    if (b->len + extra <= b->cap)
        return 0;
    size_t nc = b->cap ? b->cap * 2u : 1024u;
    while (nc < b->len + extra)
        nc *= 2u;
    uint8_t *nd = (uint8_t *)realloc(b->data, nc);
    if (!nd)
        return -1;
    b->data = nd;
    b->cap  = nc;
    return 0;
}

static int mbuf_push(mbuf_t *b, const void *src, size_t n)
{
    if (n == 0u) return 0;
    if (mbuf_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

static int mbuf_push_u8(mbuf_t *b, uint8_t v)
{
    return mbuf_push(b, &v, 1u);
}

static int mbuf_push_be16(mbuf_t *b, uint16_t v)
{
    uint8_t tmp[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xffu) };
    return mbuf_push(b, tmp, 2u);
}

static int mbuf_push_be32(mbuf_t *b, uint32_t v)
{
    uint8_t tmp[4] = {
        (uint8_t)(v >> 24), (uint8_t)(v >> 16),
        (uint8_t)(v >> 8),  (uint8_t)(v & 0xffu)
    };
    return mbuf_push(b, tmp, 4u);
}

static int mbuf_push_zeros(mbuf_t *b, size_t n)
{
    if (n == 0u) return 0;
    if (mbuf_reserve(b, n) != 0) return -1;
    memset(b->data + b->len, 0, n);
    b->len += n;
    return 0;
}

static int mbuf_push_vlq(mbuf_t *b, uint32_t v)
{
    uint8_t tmp[5];
    int n = 0;
    tmp[n++] = (uint8_t)(v & 0x7fu);
    v >>= 7;
    while (v > 0u && n < 5) {
        tmp[n++] = (uint8_t)(0x80u | (v & 0x7fu));
        v >>= 7;
    }
    for (int i = n - 1; i >= 0; --i) {
        if (mbuf_push_u8(b, tmp[i]) != 0)
            return -1;
    }
    return 0;
}

/* --- Endian readers & helpers --- */
static uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t pad16_u32(uint32_t n)
{
    return (n + 15u) & ~15u;
}

static uint32_t b64a_span_bytes(uint32_t nsamples)
{
    uint32_t nframes = (nsamples + 15u) >> 4;
    return pad16_u32(nframes * 9u);
}

/* ============================================================================
 * 1. B64A 4-Bit ADPCM Encoder (fixed 2nd-order predictors, 9 B / 16 samples)
 * ============================================================================ */

static const int32_t k_b64a_filt[5][2] = {
    {   0,   0 },
    {  60,   0 },
    { 115, -52 },
    {  98, -55 },
    { 122, -60 }
};

static int64_t asr64(int64_t x, int s)
{
    return x >= 0 ? (x >> s) : ~((~x) >> s);
}

static int32_t clamp16(int64_t x)
{
    if (x < -32768) return -32768;
    if (x > 32767)  return 32767;
    return (int32_t)x;
}

static size_t b64a_encode_4bit(const int16_t *pcm, uint32_t nsamples, uint8_t *out)
{
    uint32_t nframes = (nsamples + 15u) >> 4;
    int32_t h1 = 0, h2 = 0;

    for (uint32_t f = 0; f < nframes; ++f) {
        int32_t x[16], q[16], best_q[16];
        uint32_t rem = nsamples - f * 16u;
        uint32_t m = rem < 16u ? rem : 16u;
        for (uint32_t i = 0; i < 16u; ++i)
            x[i] = pcm[f * 16u + (i < m ? i : (m > 0u ? m - 1u : 0u))];

        uint64_t best_err = UINT64_MAX;
        int best_filt = 0, best_shift = 0;
        int32_t best_h1 = h1, best_h2 = h2;
        memset(best_q, 0, sizeof(best_q));

        for (int filt = 0; filt < 5; ++filt) {
            int32_t k0 = k_b64a_filt[filt][0];
            int32_t k1 = k_b64a_filt[filt][1];
            for (int shift = 0; shift <= 12; ++shift) {
                int32_t step = (int32_t)1 << (12 - shift);
                int32_t a1 = h1, a2 = h2;
                uint64_t err = 0;
                uint32_t i;
                for (i = 0; i < 16u; ++i) {
                    int32_t pred = (int32_t)asr64((int64_t)a1 * k0 + (int64_t)a2 * k1 + 32, 6);
                    int32_t e = x[i] - pred;
                    int32_t r = (e >= 0) ? ((e + step / 2) / step) : -((-e + step / 2) / step);
                    if (r < -8) r = -8;
                    if (r > 7)  r = 7;
                    int32_t y = clamp16((int64_t)pred + asr64((int64_t)r << 12, shift));
                    if (i < m) {
                        int64_t d = (int64_t)x[i] - (int64_t)y;
                        err += (uint64_t)(d * d);
                        if (err >= best_err)
                            break;
                    }
                    q[i] = r;
                    a2 = a1;
                    a1 = y;
                }
                if (i == 16u && err < best_err) {
                    best_err   = err;
                    best_filt  = filt;
                    best_shift = shift;
                    best_h1    = a1;
                    best_h2    = a2;
                    memcpy(best_q, q, sizeof(best_q));
                }
            }
        }

        uint8_t *fr = out + (size_t)f * 9u;
        fr[0] = (uint8_t)((best_filt << 4) | best_shift);
        for (int i = 0; i < 8; ++i) {
            uint8_t hi = (uint8_t)(best_q[i * 2 + 0] & 0x0f);
            uint8_t lo = (uint8_t)(best_q[i * 2 + 1] & 0x0f);
            fr[1 + i] = (uint8_t)((hi << 4) | lo);
        }
        h1 = best_h1;
        h2 = best_h2;
    }

    size_t raw_bytes = (size_t)nframes * 9u;
    size_t aligned   = (raw_bytes + 15u) & ~15u;
    if (aligned > raw_bytes)
        memset(out + raw_bytes, 0, aligned - raw_bytes);
    return aligned;
}

/* ============================================================================
 * 2. HMP -> Clean Stripped SMF Converter (docs/formats/hmp-midi.md)
 * ============================================================================ */

static int is_kept_cc(uint8_t cc)
{
    switch (cc) {
    case 6: case 7: case 10: case 11: case 38: case 64:
    case 100: case 101: case 120: case 121: case 123:
        return 1;
    default:
        return 0;
    }
}

static uint32_t read_hmp_vlq(const uint8_t *buf, size_t *pos, size_t end)
{
    uint32_t val = 0;
    unsigned shift = 0;
    while (*pos < end) {
        uint8_t b = buf[(*pos)++];
        val |= (uint32_t)(b & 0x7fu) << shift;
        if (b & 0x80u)
            return val;
        shift += 7u;
        if (shift > 28u)
            break;
    }
    return val;
}

static uint32_t read_smf_vlq(const uint8_t *buf, size_t *pos, size_t end)
{
    uint32_t val = 0;
    for (int i = 0; i < 4 && *pos < end; ++i) {
        uint8_t b = buf[(*pos)++];
        val = (val << 7) | (uint32_t)(b & 0x7fu);
        if (!(b & 0x80u))
            return val;
    }
    return val;
}

static int hmp_to_stripped_smf(const uint8_t *data, size_t len,
                               uint32_t thin_cc_ticks, int drop_pan,
                               uint8_t **out_smf, size_t *out_len)
{
    *out_smf = NULL;
    *out_len = 0;
    if (!data || len < 0x40u || memcmp(data, "HMIMIDIP", 8) != 0)
        return -1;

    int is_v2 = (len >= 14u && memcmp(data, "HMIMIDIP013195", 14) == 0);
    uint32_t ntracks = rd_le32(data + 0x30u);
    uint32_t tps     = rd_le32(data + 0x38u);
    if (tps == 0u || tps > 4096u)
        tps = 120u;
    if (ntracks > MIDI_MAX_TRKS)
        ntracks = MIDI_MAX_TRKS;

    size_t pos = is_v2 ? 0x388u : 0x308u;
    if (pos + 12u > len)
        return -1;

    mbuf_t trk_bufs[MIDI_MAX_TRKS];
    memset(trk_bufs, 0, sizeof(trk_bufs));
    uint32_t out_ntrks = 0;

    for (uint32_t ti = 0; ti < ntracks; ++ti) {
        if (pos + 12u > len)
            break;
        uint32_t chunk_len = rd_le32(data + pos + 4u);
        if (chunk_len < 12u || chunk_len > len - pos)
            break;
        size_t tstart = pos + 12u;
        size_t tend   = pos + chunk_len;
        pos = tend;

        /* Device table at 0x80 (32 tracks x 5 u32_le): keep GM (0xA000) or empty mask. */
        int keep_gm = 1;
        if (ti > 0u && 0x80u + (size_t)ti * 20u + 20u <= len) {
            int any_dev = 0, has_gm = 0;
            for (int d = 0; d < 5; ++d) {
                uint32_t dev = rd_le32(data + 0x80u + (size_t)ti * 20u + (size_t)d * 4u);
                if (dev != 0u) {
                    any_dev = 1;
                    if (dev == 0xA000u)
                        has_gm = 1;
                }
            }
            if (any_dev && !has_gm)
                keep_gm = 0;
        }

        if (!keep_gm && ti > 0u)
            continue;

        mbuf_t *tb = &trk_bufs[out_ntrks];
        if (ti == 0u) {
            /* Set tempo = 1,000,000 us/quarter (60 BPM) with division = tps -> exact 1/tps sec per tick. */
            static const uint8_t k_tempo[7] = { 0x00u, 0xffu, 0x51u, 0x03u, 0x0fu, 0x42u, 0x40u };
            if (mbuf_push(tb, k_tempo, sizeof(k_tempo)) != 0)
                goto fail;
        }

        size_t p = tstart;
        uint32_t cur_tick = 0u;
        uint32_t last_emit_tick = 0u;
        uint8_t running = 0u;
        int16_t last_cc_val[16][128];
        uint32_t last_cc_tick[16][128];
        uint32_t last_bend_tick[16];
        for (int c = 0; c < 16; ++c) {
            last_bend_tick[c] = 0u;
            for (int k = 0; k < 128; ++k) {
                last_cc_val[c][k]  = -1;
                last_cc_tick[c][k] = 0u;
            }
        }
        int has_bend_seen[16];
        memset(has_bend_seen, 0, sizeof(has_bend_seen));
        int has_cc_seen[16][128];
        memset(has_cc_seen, 0, sizeof(has_cc_seen));

        while (p < tend) {
            uint32_t delta = read_hmp_vlq(data, &p, tend);
            cur_tick += delta;
            if (p >= tend)
                break;
            uint8_t status = data[p++];
            if (status == 0xffu) {
                if (p >= tend) break;
                uint8_t mtype = data[p++];
                uint32_t mlen = read_smf_vlq(data, &p, tend);
                if (mlen > tend - p) break;
                p += mlen;
                if (mtype == 0x2fu)
                    break;
                /* Drop stray tempo (HMP deltas are real-time) & text/lyric meta events. */
            } else if (status == 0xf0u || status == 0xf7u) {
                while (p < tend && data[p] != 0xf7u)
                    p++;
                if (p < tend) p++;
            } else if (status >= 0x80u && status < 0xf0u) {
                uint8_t kind = (uint8_t)(status >> 4);
                uint8_t ch   = (uint8_t)(status & 0x0fu);
                size_t nb    = (kind == 0xcu || kind == 0xdu) ? 1u : 2u;
                if (nb > tend - p) break;
                uint8_t d0 = data[p];
                uint8_t d1 = (nb > 1u) ? data[p + 1u] : 0u;
                p += nb;

                /* Drop aftertouch */
                if (kind == 0xau || kind == 0xdu)
                    continue;
                if (kind == 0xbu) {
                    /* Skip HMI loop/branch CCs 110..119 & non-GM CCs */
                    if (!is_kept_cc(d0))
                        continue;
                    if (drop_pan && (d0 == 10u || d0 == 11u))
                        continue;
                    if (last_cc_val[ch][d0] == (int16_t)d1)
                        continue;
                    if (thin_cc_ticks > 0u && (d0 == 7u || d0 == 10u || d0 == 11u) &&
                        has_cc_seen[ch][d0] && (cur_tick - last_cc_tick[ch][d0] < thin_cc_ticks)) {
                        continue;
                    }
                    last_cc_val[ch][d0]  = (int16_t)d1;
                    last_cc_tick[ch][d0] = cur_tick;
                    has_cc_seen[ch][d0]  = 1;
                } else if (kind == 0xeu && thin_cc_ticks > 0u) {
                    if (has_bend_seen[ch] && (cur_tick - last_bend_tick[ch] < thin_cc_ticks) &&
                        !(d0 == 0x00u && d1 == 0x40u)) {
                        continue;
                    }
                    last_bend_tick[ch] = cur_tick;
                    has_bend_seen[ch]  = 1;
                }

                uint32_t emit_dt = cur_tick - last_emit_tick;
                if (mbuf_push_vlq(tb, emit_dt) != 0) goto fail;
                if (status != running) {
                    if (mbuf_push_u8(tb, status) != 0) goto fail;
                    running = status;
                }
                if (mbuf_push_u8(tb, d0) != 0) goto fail;
                if (nb > 1u && mbuf_push_u8(tb, d1) != 0) goto fail;
                last_emit_tick = cur_tick;
            } else {
                break;
            }
        }

        uint32_t eot_dt = cur_tick - last_emit_tick;
        static const uint8_t k_eot[3] = { 0xffu, 0x2fu, 0x00u };
        if (mbuf_push_vlq(tb, eot_dt) != 0 || mbuf_push(tb, k_eot, 3u) != 0)
            goto fail;
        out_ntrks++;
    }

    if (out_ntrks == 0u)
        goto fail;

    mbuf_t smf;
    memset(&smf, 0, sizeof(smf));
    if (mbuf_push(&smf, "MThd", 4u) != 0 ||
        mbuf_push_be32(&smf, 6u) != 0 ||
        mbuf_push_be16(&smf, 1u) != 0 ||
        mbuf_push_be16(&smf, (uint16_t)out_ntrks) != 0 ||
        mbuf_push_be16(&smf, (uint16_t)tps) != 0) {
        mbuf_free(&smf);
        goto fail;
    }
    for (uint32_t t = 0; t < out_ntrks; ++t) {
        if (mbuf_push(&smf, "MTrk", 4u) != 0 ||
            mbuf_push_be32(&smf, (uint32_t)trk_bufs[t].len) != 0 ||
            mbuf_push(&smf, trk_bufs[t].data, trk_bufs[t].len) != 0) {
            mbuf_free(&smf);
            goto fail;
        }
        mbuf_free(&trk_bufs[t]);
    }
    *out_smf = smf.data;
    *out_len = smf.len;
    return 0;

fail:
    for (uint32_t t = 0; t < MIDI_MAX_TRKS; ++t)
        mbuf_free(&trk_bufs[t]);
    return -1;
}

/* Built-in 120 BPM sci-fi arpeggio SMF Format 0 for --synth / fallback mode. */
static int make_synth_arpeggio_smf(uint8_t **out_smf, size_t *out_len)
{
    static const uint8_t k_notes[16] = {
        45, 52, 57, 60, 57, 52, 48, 55, 60, 64, 60, 55, 43, 50, 55, 59
    };
    mbuf_t trk, smf;
    memset(&trk, 0, sizeof(trk));
    memset(&smf, 0, sizeof(smf));

    static const uint8_t k_head[10] = { 0x00, 0xff, 0x51, 0x03, 0x07, 0xa1, 0x20, 0x00, 0xc0, 0x50 };
    if (mbuf_push(&trk, k_head, sizeof(k_head)) != 0)
        goto fail;
    for (int i = 0; i < 16; ++i) {
        uint8_t ev[8] = { 0x00, 0x90, k_notes[i], 100, 0x3c, 0x80, k_notes[i], 0 };
        if (mbuf_push(&trk, ev, sizeof(ev)) != 0)
            goto fail;
    }
    static const uint8_t k_end[4] = { 0x00, 0xff, 0x2f, 0x00 };
    if (mbuf_push(&trk, k_end, sizeof(k_end)) != 0)
        goto fail;

    if (mbuf_push(&smf, "MThd", 4u) != 0 ||
        mbuf_push_be32(&smf, 6u) != 0 ||
        mbuf_push_be16(&smf, 0u) != 0 ||
        mbuf_push_be16(&smf, 1u) != 0 ||
        mbuf_push_be16(&smf, 120u) != 0 ||
        mbuf_push(&smf, "MTrk", 4u) != 0 ||
        mbuf_push_be32(&smf, (uint32_t)trk.len) != 0 ||
        mbuf_push(&smf, trk.data, trk.len) != 0)
        goto fail;

    mbuf_free(&trk);
    *out_smf = smf.data;
    *out_len = smf.len;
    return 0;

fail:
    mbuf_free(&trk);
    mbuf_free(&smf);
    return -1;
}

/* ============================================================================
 * 3. Stripped SMF Scanner (tracks, division, used programs & key masks)
 * ============================================================================ */

typedef struct {
    uint16_t ntracks;
    uint16_t division;
    uint32_t trk_off[MIDI_MAX_TRKS]; /* relative to start of smf */
    uint32_t trk_len[MIDI_MAX_TRKS];
    uint8_t  mel_used[128];
    uint8_t  mel_keys[128][16];      /* 128-bit key mask per melodic program */
    uint8_t  drum_used[128];
    uint8_t  drum_keys[128][16];     /* 128-bit key mask per drum program */
} smf_scan_t;

static int scan_smf(const uint8_t *smf, size_t len, smf_scan_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!smf || len < 14u || memcmp(smf, "MThd", 4) != 0)
        return -1;
    uint32_t hdr_len = rd_be32(smf + 4u);
    if (hdr_len < 6u || 8u + hdr_len > len)
        return -1;
    uint16_t ntrks = rd_be16(smf + 10u);
    uint16_t div   = rd_be16(smf + 12u);
    if (ntrks == 0u || ntrks > MIDI_MAX_TRKS || div == 0u)
        return -1;
    out->ntracks  = ntrks;
    out->division = div;

    size_t pos = 8u + (size_t)hdr_len;
    for (uint16_t t = 0; t < ntrks; ++t) {
        if (pos + 8u > len || memcmp(smf + pos, "MTrk", 4) != 0)
            return -1;
        uint32_t tlen = rd_be32(smf + pos + 4u);
        pos += 8u;
        if (tlen > len - pos)
            return -1;
        out->trk_off[t] = (uint32_t)pos;
        out->trk_len[t] = tlen;
        pos += tlen;
    }

    /* Walk tracks in tick order so shared channel program changes align across tracks. */
    typedef struct {
        size_t   p;
        size_t   end;
        uint32_t tick;
        uint8_t  status;
        uint8_t  done;
    } walk_trk_t;

    walk_trk_t wt[MIDI_MAX_TRKS];
    for (uint16_t t = 0; t < ntrks; ++t) {
        wt[t].p      = out->trk_off[t];
        wt[t].end    = out->trk_off[t] + out->trk_len[t];
        wt[t].status = 0u;
        wt[t].done   = (wt[t].p >= wt[t].end);
        wt[t].tick   = wt[t].done ? 0u : read_smf_vlq(smf, &wt[t].p, wt[t].end);
    }

    uint8_t chan_prog[16];
    memset(chan_prog, 0, sizeof(chan_prog));
    int any_notes = 0;

    for (;;) {
        int best = -1;
        for (uint16_t t = 0; t < ntrks; ++t) {
            if (!wt[t].done && (best < 0 || wt[t].tick < wt[best].tick))
                best = (int)t;
        }
        if (best < 0)
            break;
        walk_trk_t *tr = &wt[best];
        if (tr->p >= tr->end) {
            tr->done = 1u;
            continue;
        }
        uint8_t b = smf[tr->p];
        if (b == 0xffu) {
            if (tr->end - tr->p < 2u) { tr->done = 1u; continue; }
            uint8_t mtype = smf[tr->p + 1u];
            tr->p += 2u;
            uint32_t mlen = read_smf_vlq(smf, &tr->p, tr->end);
            if (mlen > tr->end - tr->p) { tr->done = 1u; continue; }
            tr->p += mlen;
            if (mtype == 0x2fu) { tr->done = 1u; continue; }
        } else if (b == 0xf0u || b == 0xf7u) {
            tr->p++;
            uint32_t slen = read_smf_vlq(smf, &tr->p, tr->end);
            if (slen > tr->end - tr->p) { tr->done = 1u; continue; }
            tr->p += slen;
            tr->status = 0u;
        } else {
            if (b & 0x80u) {
                tr->status = b;
                tr->p++;
            }
            uint8_t st = tr->status;
            uint8_t kind = (uint8_t)(st >> 4);
            size_t nb = (kind == 0xcu || kind == 0xdu) ? 1u : 2u;
            if (st < 0x80u || st >= 0xf0u || nb > tr->end - tr->p) {
                tr->done = 1u;
                continue;
            }
            uint8_t ch = (uint8_t)(st & 0x0fu);
            uint8_t d0 = (uint8_t)(smf[tr->p] & 0x7fu);
            uint8_t d1 = (nb > 1u) ? (uint8_t)(smf[tr->p + 1u] & 0x7fu) : 0u;
            tr->p += nb;

            if (kind == 0xcu) {
                chan_prog[ch] = d0;
            } else if (kind == 0x9u && d1 > 0u) {
                uint8_t pr = chan_prog[ch];
                if (ch == 9u) {
                    out->drum_used[pr] = 1u;
                    out->drum_keys[pr][d0 >> 3] |= (uint8_t)(1u << (d0 & 7u));
                } else {
                    out->mel_used[pr] = 1u;
                    out->mel_keys[pr][d0 >> 3] |= (uint8_t)(1u << (d0 & 7u));
                }
                any_notes = 1;
            }
        }
        if (tr->p >= tr->end)
            tr->done = 1u;
        else
            tr->tick += read_smf_vlq(smf, &tr->p, tr->end);
    }

    if (!any_notes) {
        out->mel_used[0] = 1u;
        out->mel_keys[0][60 >> 3] |= (uint8_t)(1u << (60 & 7u));
    }
    return 0;
}

/* ============================================================================
 * 4. GMBK v1 Reader & Built-In Procedural B64A Fallback Bank
 * ============================================================================ */

typedef struct {
    uint8_t  bank;         /* 0 = melodic, 128 = drum */
    uint8_t  prog;
    uint16_t first_region;
    uint16_t nregions;
} gmbk_prog_t;

typedef struct {
    uint32_t adpcm_off;
    uint32_t nsamples;
    uint32_t loop_start;
    int16_t  loop_h1;
    int16_t  loop_h2;
    uint32_t rate_q8;
    uint32_t span_bytes;
} gmbk_samp_t;

typedef struct {
    int            owns_data;
    const uint8_t *raw;
    size_t         raw_len;
    uint32_t       nprog;
    uint32_t       nreg;
    uint32_t       nsamp;
    size_t         adpcm_base;
    uint32_t       adpcm_bytes;
    gmbk_prog_t   *progs;
    const uint8_t *regions_raw; /* nreg * 24 B big-endian n64midi regions */
    gmbk_samp_t   *samps;
} gmbk_bank_t;

static void gmbk_close(gmbk_bank_t *b)
{
    if (!b) return;
    free(b->progs);
    free(b->samps);
    if (b->owns_data)
        free((void *)b->raw);
    memset(b, 0, sizeof(*b));
}

static int gmbk_open(const uint8_t *data, size_t len, gmbk_bank_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!data || len < 32u)
        return -1;
    if (rd_be32(data + 0u) != D64_GMBK_MAGIC || rd_be32(data + 4u) != D64_GMBK_VERSION)
        return -1;
    uint32_t nprog = rd_be32(data + 8u);
    uint32_t nreg  = rd_be32(data + 12u);
    uint32_t nsamp = rd_be32(data + 16u);
    uint32_t abytes = rd_be32(data + 20u);
    if (nprog == 0u || nreg == 0u || nsamp == 0u || nsamp > 1024u)
        return -1;

    size_t off_prog = 32u;
    size_t off_reg  = off_prog + (size_t)nprog * 8u;
    size_t off_samp = off_reg  + (size_t)nreg  * 24u;
    size_t off_adp  = (off_samp + (size_t)nsamp * 24u + 15u) & ~15u;
    if (off_adp > len || abytes > len - off_adp)
        return -1;

    gmbk_prog_t *progs = (gmbk_prog_t *)calloc(nprog, sizeof(*progs));
    gmbk_samp_t *samps = (gmbk_samp_t *)calloc(nsamp, sizeof(*samps));
    if (!progs || !samps) {
        free(progs);
        free(samps);
        return -1;
    }

    for (uint32_t i = 0; i < nprog; ++i) {
        const uint8_t *p = data + off_prog + (size_t)i * 8u;
        progs[i].bank         = p[0];
        progs[i].prog         = p[1];
        progs[i].first_region = rd_be16(p + 2u);
        progs[i].nregions     = rd_be16(p + 4u);
        if ((uint32_t)progs[i].first_region + (uint32_t)progs[i].nregions > nreg) {
            free(progs);
            free(samps);
            return -1;
        }
    }

    for (uint32_t i = 0; i < nsamp; ++i) {
        const uint8_t *s = data + off_samp + (size_t)i * 24u;
        samps[i].adpcm_off  = rd_be32(s + 0u);
        samps[i].nsamples   = rd_be32(s + 8u);
        samps[i].loop_start = rd_be32(s + 12u);
        samps[i].loop_h1    = (int16_t)rd_be16(s + 16u);
        samps[i].loop_h2    = (int16_t)rd_be16(s + 18u);
        samps[i].rate_q8    = rd_be32(s + 20u);
        samps[i].span_bytes = b64a_span_bytes(samps[i].nsamples);
        if (samps[i].adpcm_off > abytes || samps[i].span_bytes > abytes - samps[i].adpcm_off) {
            free(progs);
            free(samps);
            return -1;
        }
    }

    out->owns_data   = 0;
    out->raw         = data;
    out->raw_len     = len;
    out->nprog       = nprog;
    out->nreg        = nreg;
    out->nsamp       = nsamp;
    out->adpcm_base  = off_adp;
    out->adpcm_bytes = abytes;
    out->progs       = progs;
    out->regions_raw = data + off_reg;
    out->samps       = samps;
    return 0;
}

/* Build a compact procedural GM bank in memory (4 melodic waveforms + 4 percussion waveforms)
 * stored in exact GMBK v1 binary format so the exact same slicer handles both GMBK and fallback! */
static int gmbk_build_procedural(gmbk_bank_t *out)
{
    const double TWO_PI = 6.28318530717958647692;
    /* 8 samples:
     *   0..3: looped melodic waveforms (256 samples, 5 periods of A3=220Hz -> eff_rate=11264Hz)
     *   4..7: percussion waveforms (kick, snare, hi-hat/cymbal, tom @ 11025Hz) */
    uint32_t s_nsamp[8]  = { 256, 256, 256, 256, 1280, 1280, 1024, 1280 };
    uint32_t s_loop[8]   = { 0, 0, 0, 0, MIDI_NO_LOOP, MIDI_NO_LOOP, MIDI_NO_LOOP, MIDI_NO_LOOP };
    uint32_t s_rateq8[8] = {
        11264u * 256u, 11264u * 256u, 11264u * 256u, 11264u * 256u,
        D64_MIDI_RATE * 256u, D64_MIDI_RATE * 256u, D64_MIDI_RATE * 256u, D64_MIDI_RATE * 256u
    };

    mbuf_t adpcm;
    memset(&adpcm, 0, sizeof(adpcm));
    uint32_t s_off[8];

    int16_t pcm[1536];
    uint8_t enc[1024];

    for (int s = 0; s < 8; ++s) {
        uint32_t n = s_nsamp[s];
        if (s < 4) {
            for (uint32_t i = 0; i < n; ++i) {
                double ph = fmod((double)i * 5.0 / (double)n, 1.0);
                double w = 0.0;
                if (s == 0) {
                    w = 0.70 * sin(TWO_PI * ph) + 0.22 * sin(2.0 * TWO_PI * ph) + 0.08 * sin(3.0 * TWO_PI * ph);
                } else if (s == 1) {
                    w = (ph < 0.35 ? 0.72 : -0.72) + 0.22 * sin(TWO_PI * ph);
                } else if (s == 2) {
                    w = (2.0 * ph - 1.0) * 0.78;
                } else {
                    w = (2.0 * fabs(2.0 * ph - 1.0) - 1.0) * 0.85;
                }
                int32_t v = (int32_t)(w * 20000.0);
                pcm[i] = (int16_t)clamp16(v);
            }
        } else {
            uint32_t rng = 0x13579bdfu ^ ((uint32_t)s * 0x9e3779b9u);
            double prev_n = 0.0;
            for (uint32_t i = 0; i < n; ++i) {
                double t = (double)i / (double)D64_MIDI_RATE;
                rng = rng * 1664525u + 1013904223u;
                double nz = ((double)((int32_t)(rng >> 16) - 32768)) / 32768.0;
                double w = 0.0;
                if (s == 4) { /* kick */
                    double f = 52.0 + 130.0 * exp(-36.0 * t);
                    w = sin(TWO_PI * f * t) * exp(-16.0 * t);
                } else if (s == 5) { /* snare */
                    double body = sin(TWO_PI * 185.0 * t) * exp(-28.0 * t);
                    w = (0.45 * body + 0.55 * nz) * exp(-20.0 * t);
                } else if (s == 6) { /* hi-hat / cymbal */
                    double hp = nz - 0.85 * prev_n;
                    w = hp * exp(-34.0 * t);
                } else { /* tom / perc */
                    double f = 95.0 + 90.0 * exp(-22.0 * t);
                    w = (0.75 * sin(TWO_PI * f * t) + 0.25 * nz) * exp(-18.0 * t);
                }
                prev_n = nz;
                int32_t v = (int32_t)(w * 22000.0);
                pcm[i] = (int16_t)clamp16(v);
            }
        }
        size_t sz = b64a_encode_4bit(pcm, n, enc);
        s_off[s] = (uint32_t)adpcm.len;
        if (mbuf_push(&adpcm, enc, sz) != 0) {
            mbuf_free(&adpcm);
            return -1;
        }
    }

    /* 129 programs: 128 melodic (bank 0, prog 0..127) + 1 drum bank (bank 128, prog 0).
     * Regions: 128 melodic (1 each) + 4 drum key bands = 132 regions. */
    uint32_t nprog = 129u;
    uint32_t nreg  = 132u;
    uint32_t nsamp = 8u;

    mbuf_t gm;
    memset(&gm, 0, sizeof(gm));
    if (mbuf_push_be32(&gm, D64_GMBK_MAGIC) != 0 ||
        mbuf_push_be32(&gm, D64_GMBK_VERSION) != 0 ||
        mbuf_push_be32(&gm, nprog) != 0 ||
        mbuf_push_be32(&gm, nreg) != 0 ||
        mbuf_push_be32(&gm, nsamp) != 0 ||
        mbuf_push_be32(&gm, (uint32_t)adpcm.len) != 0 ||
        mbuf_push_be32(&gm, 0u) != 0 ||
        mbuf_push_be32(&gm, 0u) != 0) {
        mbuf_free(&adpcm);
        mbuf_free(&gm);
        return -1;
    }

    /* Programs */
    for (uint32_t p = 0; p < 128u; ++p) {
        uint8_t rec[8] = { 0u, (uint8_t)p, (uint8_t)(p >> 8), (uint8_t)(p & 0xffu), 0u, 1u, 0u, 0u };
        if (mbuf_push(&gm, rec, 8u) != 0) { mbuf_free(&adpcm); mbuf_free(&gm); return -1; }
    }
    {
        uint8_t drec[8] = { 128u, 0u, 0u, 128u, 0u, 4u, 0u, 0u };
        if (mbuf_push(&gm, drec, 8u) != 0) { mbuf_free(&adpcm); mbuf_free(&gm); return -1; }
    }

    /* Melodic regions 0..127 (24 B each) */
    for (uint32_t p = 0; p < 128u; ++p) {
        uint8_t fam = (uint8_t)((p / 8u) & 3u);
        uint16_t att = (fam == 3u) ? 24u : 8u;
        uint16_t dec = (fam == 0u) ? 320u : 240u;
        uint16_t sus = (fam == 2u || fam == 3u) ? 140u : 220u;
        uint16_t rel = (fam == 3u) ? 300u : 180u;
        uint8_t reg[24] = {
            0u, 127u, fam, 57u,
            0u, 0u, 100u, 0u,
            0u, 0u, 0u, 1u,
            0u, 0u,
            (uint8_t)(att >> 8), (uint8_t)att,
            0u, 20u,
            (uint8_t)(dec >> 8), (uint8_t)dec,
            (uint8_t)(sus >> 8), (uint8_t)sus,
            (uint8_t)(rel >> 8), (uint8_t)rel
        };
        if (mbuf_push(&gm, reg, 24u) != 0) { mbuf_free(&adpcm); mbuf_free(&gm); return -1; }
    }

    /* 4 Drum regions covering 0..127 cleanly */
    static const uint8_t k_drum_bands[4][4] = {
        {  0u, 36u, 4u, 60u }, /* kick */
        { 37u, 41u, 5u, 60u }, /* snare */
        { 42u, 59u, 6u, 60u }, /* hi-hat / cymbals */
        { 60u, 127u, 7u, 60u } /* toms / perc */
    };
    for (int d = 0; d < 4; ++d) {
        uint8_t reg[24] = {
            k_drum_bands[d][0], k_drum_bands[d][1], k_drum_bands[d][2], k_drum_bands[d][3],
            0u, 0u, 0u, 0u,
            0u, 0u, (uint8_t)(d == 2 ? 1u : 0u), 0u,
            0u, 0u, 0u, 5u, 0u, 10u, 0u, 120u, 0x03u, 0xc0u, 0u, 120u
        };
        if (mbuf_push(&gm, reg, 24u) != 0) { mbuf_free(&adpcm); mbuf_free(&gm); return -1; }
    }

    /* Samples (8 x 24 B) */
    for (int s = 0; s < 8; ++s) {
        if (mbuf_push_be32(&gm, s_off[s]) != 0 ||
            mbuf_push_be32(&gm, 0u) != 0 ||
            mbuf_push_be32(&gm, s_nsamp[s]) != 0 ||
            mbuf_push_be32(&gm, s_loop[s]) != 0 ||
            mbuf_push_be16(&gm, 0u) != 0 ||
            mbuf_push_be16(&gm, 0u) != 0 ||
            mbuf_push_be32(&gm, s_rateq8[s]) != 0) {
            mbuf_free(&adpcm);
            mbuf_free(&gm);
            return -1;
        }
    }

    size_t pad = ((gm.len + 15u) & ~15u) - gm.len;
    if (mbuf_push_zeros(&gm, pad) != 0 || mbuf_push(&gm, adpcm.data, adpcm.len) != 0) {
        mbuf_free(&adpcm);
        mbuf_free(&gm);
        return -1;
    }
    mbuf_free(&adpcm);

    if (gmbk_open(gm.data, gm.len, out) != 0) {
        mbuf_free(&gm);
        return -1;
    }
    out->owns_data = 1;
    return 0;
}

/* ============================================================================
 * 5. Per-Song MIDS Slicer & Shared MIDB Deduplicator
 * ============================================================================ */

static const gmbk_prog_t *gmbk_find_prog(const gmbk_bank_t *bank, int is_drum, uint8_t prog)
{
    uint8_t want_bank = is_drum ? 128u : 0u;
    uint8_t alt_bank  = is_drum ? 1u : 0u;
    const gmbk_prog_t *fb0 = NULL;
    for (uint32_t i = 0; i < bank->nprog; ++i) {
        uint8_t b = bank->progs[i].bank;
        if (b == want_bank || b == alt_bank) {
            if (bank->progs[i].prog == prog)
                return &bank->progs[i];
            if (bank->progs[i].prog == 0u && !fb0)
                fb0 = &bank->progs[i];
        }
    }
    return fb0 ? fb0 : &bank->progs[0];
}

static int key_mask_overlaps(const uint8_t mask[16], uint8_t lo, uint8_t hi)
{
    for (unsigned k = lo; k <= hi && k < 128u; ++k) {
        if (mask[k >> 3] & (1u << (k & 7u)))
            return 1;
    }
    return 0;
}

typedef struct {
    uint8_t  kind;
    uint8_t  prog;
    uint16_t first_reg;
    uint16_t nreg;
} mids_prog_t;

typedef struct {
    uint8_t  raw[24];
    uint16_t gmbk_samp; /* global sample index in GMBK */
    uint8_t  kind;
} mids_reg_t;

typedef struct {
    char     key[12];
    uint8_t *mids_data;
    uint32_t mids_len;
    uint32_t load_bytes;
    uint16_t nsamp;
} cooked_song_t;

static int cmp_cooked_song(const void *a, const void *b)
{
    const cooked_song_t *sa = (const cooked_song_t *)a;
    const cooked_song_t *sb = (const cooked_song_t *)b;
    return memcmp(sa->key, sb->key, 12u);
}

static int slice_song_to_mids(const char key[12],
                              const uint8_t *smf, size_t smf_len,
                              const gmbk_bank_t *bank,
                              mbuf_t *midb, int32_t *gmbk_to_midb,
                              cooked_song_t *out_song)
{
    smf_scan_t scan;
    if (scan_smf(smf, smf_len, &scan) != 0)
        return -1;

    mids_prog_t progs[256];
    uint32_t nprog = 0;
    mids_reg_t *regs = (mids_reg_t *)calloc(2048u, sizeof(*regs));
    if (!regs)
        return -1;
    uint32_t nreg = 0;

    /* Collect programs & matching regions for melodic (kind=0) and drum (kind=1). */
    for (int kind = 0; kind < 2; ++kind) {
        const uint8_t *used = (kind == 0) ? scan.mel_used : scan.drum_used;
        for (uint32_t pr = 0; pr < 128u; ++pr) {
            if (!used[pr] || nprog >= 256u)
                continue;
            const uint8_t *kmask = (kind == 0) ? scan.mel_keys[pr] : scan.drum_keys[pr];
            const gmbk_prog_t *gp = gmbk_find_prog(bank, kind, (uint8_t)pr);
            if (!gp || gp->nregions == 0u)
                continue;

            uint32_t rstart = nreg;
            for (uint32_t ri = 0; ri < gp->nregions && nreg < 2048u; ++ri) {
                const uint8_t *rr = bank->regions_raw + (size_t)(gp->first_region + ri) * 24u;
                uint8_t klo = rr[0], khi = rr[1];
                if (!key_mask_overlaps(kmask, klo, khi))
                    continue;
                uint8_t sidx = rr[2];
                if ((uint32_t)sidx >= bank->nsamp)
                    continue;
                memcpy(regs[nreg].raw, rr, 24u);
                regs[nreg].gmbk_samp = sidx;
                regs[nreg].kind      = (uint8_t)kind;
                nreg++;
            }
            /* Fallback: if no region overlapped used keys, take first region stretched 0..127. */
            if (nreg == rstart && nreg < 2048u) {
                const uint8_t *rr = bank->regions_raw + (size_t)gp->first_region * 24u;
                uint8_t sidx = rr[2];
                if ((uint32_t)sidx < bank->nsamp) {
                    memcpy(regs[nreg].raw, rr, 24u);
                    regs[nreg].raw[0] = 0u;
                    regs[nreg].raw[1] = 127u;
                    regs[nreg].gmbk_samp = sidx;
                    regs[nreg].kind      = (uint8_t)kind;
                    nreg++;
                }
            }
            /* For melodic programs, stretch edges to cover 0..127 with no gaps. */
            if (kind == 0 && nreg > rstart) {
                regs[rstart].raw[0] = 0u;
                for (uint32_t k = rstart; k + 1u < nreg; ++k) {
                    if (regs[k].raw[1] + 1u < regs[k + 1u].raw[0])
                        regs[k].raw[1] = (uint8_t)(regs[k + 1u].raw[0] - 1u);
                }
                regs[nreg - 1u].raw[1] = 127u;
            }
            if (nreg > rstart) {
                progs[nprog].kind      = (uint8_t)kind;
                progs[nprog].prog      = (uint8_t)pr;
                progs[nprog].first_reg = (uint16_t)rstart;
                progs[nprog].nreg      = (uint16_t)(nreg - rstart);
                nprog++;
            }
        }
    }

    /* Enforce <= D64_MIDI_ROW_MAX (98,304 B) row budget! */
    uint16_t local_samps[256];
    uint32_t nsamp = 0;
    uint32_t smf_off = 0, rec_len = 0, load_bytes = 0;

    for (int trim_pass = 0; trim_pass < 64; ++trim_pass) {
        nsamp = 0;
        uint32_t samp_total = 0;
        for (uint32_t r = 0; r < nreg; ++r) {
            uint16_t gs = regs[r].gmbk_samp;
            int found = -1;
            for (uint32_t s = 0; s < nsamp; ++s) {
                if (local_samps[s] == gs) { found = (int)s; break; }
            }
            if (found < 0 && nsamp < 255u) {
                found = (int)nsamp;
                local_samps[nsamp++] = gs;
                samp_total += bank->samps[gs].span_bytes;
            }
            regs[r].raw[2] = (uint8_t)(found >= 0 ? found : 0);
        }

        uint32_t head = 32u + 8u * nprog + 24u * nreg + 24u * nsamp + 8u * (uint32_t)scan.ntracks;
        smf_off    = pad16_u32(head);
        rec_len    = pad16_u32(smf_off + (uint32_t)smf_len);
        load_bytes = rec_len + samp_total;
        if (load_bytes <= D64_MIDI_ROW_MAX && nsamp <= 255u)
            break;

        /* Trim step 1: collapse any multi-region melodic program to its middle region. */
        int collapsed = 0;
        for (uint32_t pi = 0; pi < nprog; ++pi) {
            if (progs[pi].kind == 0u && progs[pi].nreg > 1u) {
                uint32_t mid = progs[pi].first_reg + progs[pi].nreg / 2u;
                uint16_t keep_gs = regs[mid].gmbk_samp;
                for (uint32_t k = 0; k < progs[pi].nreg; ++k)
                    regs[progs[pi].first_reg + k].gmbk_samp = keep_gs;
                collapsed = 1;
            }
        }
        if (collapsed)
            continue;

        /* Trim step 2: remap the largest unique sample in this song to the smallest sample of the same kind. */
        if (nsamp <= 1u)
            break;
        int largest_s = -1;
        uint32_t largest_sz = 0;
        uint8_t largest_kind = 0;
        for (uint32_t s = 0; s < nsamp; ++s) {
            uint32_t sz = bank->samps[local_samps[s]].span_bytes;
            if (sz > largest_sz) {
                largest_sz = sz;
                largest_s  = (int)s;
            }
        }
        if (largest_s < 0)
            break;
        for (uint32_t r = 0; r < nreg; ++r) {
            if (regs[r].gmbk_samp == local_samps[largest_s]) {
                largest_kind = regs[r].kind;
                break;
            }
        }
        int repl_s = -1;
        uint32_t repl_sz = UINT32_MAX;
        for (uint32_t s = 0; s < nsamp; ++s) {
            if ((int)s == largest_s) continue;
            uint32_t sz = bank->samps[local_samps[s]].span_bytes;
            int same_kind = 0;
            for (uint32_t r = 0; r < nreg; ++r) {
                if (regs[r].gmbk_samp == local_samps[s] && regs[r].kind == largest_kind) {
                    same_kind = 1;
                    break;
                }
            }
            if (same_kind && sz < repl_sz) {
                repl_sz = sz;
                repl_s  = (int)s;
            }
        }
        if (repl_s < 0)
            repl_s = (largest_s == 0) ? 1 : 0;
        uint16_t old_gs = local_samps[largest_s];
        uint16_t new_gs = local_samps[repl_s];
        for (uint32_t r = 0; r < nreg; ++r) {
            if (regs[r].gmbk_samp == old_gs)
                regs[r].gmbk_samp = new_gs;
        }
    }

    if (load_bytes > D64_MIDI_ROW_MAX) {
        free(regs);
        return -1;
    }

    /* Intern unique samples into shared MIDB blob & assign per-song row offsets. */
    uint32_t row_off = rec_len;
    uint32_t row_offs[256];
    uint32_t bank_offs[256];
    for (uint32_t s = 0; s < nsamp; ++s) {
        uint16_t gs = local_samps[s];
        const gmbk_samp_t *sp = &bank->samps[gs];
        if (gmbk_to_midb[gs] < 0) {
            gmbk_to_midb[gs] = (int32_t)midb->len;
            if (mbuf_push(midb, bank->raw + bank->adpcm_base + sp->adpcm_off, sp->span_bytes) != 0) {
                free(regs);
                return -1;
            }
        }
        bank_offs[s] = (uint32_t)gmbk_to_midb[gs];
        row_offs[s]  = row_off;
        row_off     += sp->span_bytes;
    }

    /* Assemble MIDS record (exact n64midi layout). */
    mbuf_t rec;
    memset(&rec, 0, sizeof(rec));
    if (mbuf_push(&rec, "MIDS", 4u) != 0 ||
        mbuf_push_be16(&rec, 1u) != 0 ||
        mbuf_push_be16(&rec, (uint16_t)nprog) != 0 ||
        mbuf_push_be16(&rec, (uint16_t)nreg) != 0 ||
        mbuf_push_be16(&rec, (uint16_t)nsamp) != 0 ||
        mbuf_push_be32(&rec, smf_off) != 0 ||
        mbuf_push_be32(&rec, (uint32_t)smf_len) != 0 ||
        mbuf_push_be16(&rec, scan.ntracks) != 0 ||
        mbuf_push_be16(&rec, scan.division) != 0 ||
        mbuf_push_zeros(&rec, 8u) != 0) {
        mbuf_free(&rec);
        free(regs);
        return -1;
    }

    for (uint32_t i = 0; i < nprog; ++i) {
        if (mbuf_push_u8(&rec, progs[i].kind) != 0 ||
            mbuf_push_u8(&rec, progs[i].prog) != 0 ||
            mbuf_push_be16(&rec, progs[i].first_reg) != 0 ||
            mbuf_push_be16(&rec, progs[i].nreg) != 0 ||
            mbuf_push_be16(&rec, 0u) != 0) {
            mbuf_free(&rec);
            free(regs);
            return -1;
        }
    }

    for (uint32_t i = 0; i < nreg; ++i) {
        if (mbuf_push(&rec, regs[i].raw, 24u) != 0) {
            mbuf_free(&rec);
            free(regs);
            return -1;
        }
    }
    free(regs);

    for (uint32_t s = 0; s < nsamp; ++s) {
        const gmbk_samp_t *sp = &bank->samps[local_samps[s]];
        if (mbuf_push_be32(&rec, bank_offs[s]) != 0 ||
            mbuf_push_be32(&rec, row_offs[s]) != 0 ||
            mbuf_push_be32(&rec, sp->nsamples) != 0 ||
            mbuf_push_be32(&rec, sp->loop_start) != 0 ||
            mbuf_push_be16(&rec, (uint16_t)sp->loop_h1) != 0 ||
            mbuf_push_be16(&rec, (uint16_t)sp->loop_h2) != 0 ||
            mbuf_push_be32(&rec, sp->rate_q8) != 0) {
            mbuf_free(&rec);
            return -1;
        }
    }

    for (uint16_t t = 0; t < scan.ntracks; ++t) {
        if (mbuf_push_be32(&rec, smf_off + scan.trk_off[t]) != 0 ||
            mbuf_push_be32(&rec, scan.trk_len[t]) != 0) {
            mbuf_free(&rec);
            return -1;
        }
    }

    if (mbuf_push_zeros(&rec, smf_off - (uint32_t)rec.len) != 0 ||
        mbuf_push(&rec, smf, smf_len) != 0 ||
        mbuf_push_zeros(&rec, rec_len - (uint32_t)rec.len) != 0) {
        mbuf_free(&rec);
        return -1;
    }

    memcpy(out_song->key, key, 12u);
    out_song->mids_data  = rec.data;
    out_song->mids_len   = (uint32_t)rec.len;
    out_song->load_bytes = row_off;
    out_song->nsamp      = (uint16_t)nsamp;
    return 0;
}

/* ============================================================================
 * 6. Public Entry Point: d64_midi_cook_hog
 * ============================================================================ */

static void make_song_key(const char *name, char out_key[12])
{
    memset(out_key, 0, 12u);
    size_t k = 0;
    while (name[k] && name[k] != '.' && k < 12u) {
        char c = name[k];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out_key[k++] = c;
    }
}

static int str_eq_ci_local(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ends_with_hmp(const char *s)
{
    size_t l = strlen(s);
    return l >= 4u && str_eq_ci_local(s + l - 4u, ".hmp");
}

int d64_midi_cook_hog(const d64_hog_t *hog,
                      const uint8_t *gmbk, size_t gmbk_len,
                      int synth_mode,
                      uint8_t **out_midd, size_t *out_midd_len,
                      uint8_t **out_midb, size_t *out_midb_len,
                      uint32_t *out_song_count)
{
    if (out_midd) *out_midd = NULL;
    if (out_midd_len) *out_midd_len = 0;
    if (out_midb) *out_midb = NULL;
    if (out_midb_len) *out_midb_len = 0;
    if (out_song_count) *out_song_count = 0;
    if (!out_midd || !out_midd_len || !out_midb || !out_midb_len)
        return -1;

    gmbk_bank_t bank;
    memset(&bank, 0, sizeof(bank));
    if (!gmbk || gmbk_len == 0u || gmbk_open(gmbk, gmbk_len, &bank) != 0) {
        if (gmbk_build_procedural(&bank) != 0)
            return -1;
    }

    int32_t *gmbk_to_midb = (int32_t *)malloc((size_t)bank.nsamp * sizeof(int32_t));
    if (!gmbk_to_midb) {
        gmbk_close(&bank);
        return -1;
    }
    for (uint32_t i = 0; i < bank.nsamp; ++i)
        gmbk_to_midb[i] = -1;

    typedef struct {
        char           key[12];
        const uint8_t *hmp_ptr;
        size_t         hmp_len;
    } hmp_pick_t;

    hmp_pick_t picks[MIDI_MAX_SONGS];
    uint32_t npicks = 0;

    if (!synth_mode && hog && hog->nentries > 0u) {
        /* Preferred song order + Shareware game0..game4 -> GAME01..GAME05 aliasing. */
        static const struct {
            const char *primary;
            const char *sw_alias;
            const char *key;
        } k_pref[12] = {
            { "descent.hmp",  NULL,        "DESCENT"  },
            { "briefing.hmp", NULL,        "BRIEFING" },
            { "credits.hmp",  NULL,        "CREDITS"  },
            { "endlevel.hmp", NULL,        "ENDLEVEL" },
            { "endgame.hmp",  NULL,        "ENDGAME"  },
            { "game01.hmp",   "game0.hmp", "GAME01"   },
            { "game02.hmp",   "game1.hmp", "GAME02"   },
            { "game03.hmp",   "game2.hmp", "GAME03"   },
            { "game04.hmp",   "game3.hmp", "GAME04"   },
            { "game05.hmp",   "game4.hmp", "GAME05"   },
            { "game06.hmp",   NULL,        "GAME06"   },
            { "game07.hmp",   NULL,        "GAME07"   }
        };

        uint8_t used_ent[512];
        memset(used_ent, 0, sizeof(used_ent));

        for (unsigned p = 0; p < 12u && npicks < MIDI_MAX_SONGS; ++p) {
            size_t hlen = 0;
            const uint8_t *hptr = d64_hog_find(hog, k_pref[p].primary, &hlen);
            const char *matched_name = k_pref[p].primary;
            if ((!hptr || hlen <= 64u) && k_pref[p].sw_alias) {
                hptr = d64_hog_find(hog, k_pref[p].sw_alias, &hlen);
                matched_name = k_pref[p].sw_alias;
            }
            if (hptr && hlen > 64u) {
                make_song_key(k_pref[p].key, picks[npicks].key);
                picks[npicks].hmp_ptr = hptr;
                picks[npicks].hmp_len = hlen;
                npicks++;
                for (uint32_t ei = 0; ei < hog->nentries && ei < 512u; ++ei) {
                    if (str_eq_ci_local(hog->entries[ei].name, matched_name))
                        used_ent[ei] = 1u;
                }
            }
        }

        /* Append any additional .hmp members up to MIDI_MAX_SONGS. */
        for (uint32_t ei = 0; ei < hog->nentries && npicks < MIDI_MAX_SONGS; ++ei) {
            if (ei < 512u && used_ent[ei])
                continue;
            if (hog->entries[ei].size > 64u && ends_with_hmp(hog->entries[ei].name)) {
                make_song_key(hog->entries[ei].name, picks[npicks].key);
                picks[npicks].hmp_ptr = hog->file_data + hog->entries[ei].offset;
                picks[npicks].hmp_len = hog->entries[ei].size;
                npicks++;
            }
        }
    }

    mbuf_t midb;
    memset(&midb, 0, sizeof(midb));
    cooked_song_t cooked[MIDI_MAX_SONGS];
    memset(cooked, 0, sizeof(cooked));
    uint32_t ncooked = 0;

    static const struct { uint32_t thin; int drop_pan; } k_strip_lvls[5] = {
        { 0u, 0 }, { 6u, 0 }, { 12u, 0 }, { 30u, 1 }, { 120u, 1 }
    };

    for (uint32_t pi = 0; pi < npicks; ++pi) {
        uint8_t *smf = NULL;
        size_t smf_len = 0;
        for (int sl = 0; sl < 5; ++sl) {
            free(smf);
            smf = NULL;
            smf_len = 0;
            if (hmp_to_stripped_smf(picks[pi].hmp_ptr, picks[pi].hmp_len,
                                    k_strip_lvls[sl].thin, k_strip_lvls[sl].drop_pan,
                                    &smf, &smf_len) != 0) {
                break;
            }
            if (smf_len <= D64_MIDI_ROW_MAX - 28672u)
                break;
        }
        if (smf && smf_len > 0u) {
            if (slice_song_to_mids(picks[pi].key, smf, smf_len, &bank, &midb,
                                   gmbk_to_midb, &cooked[ncooked]) == 0) {
                ncooked++;
            }
        }
        free(smf);
    }

    /* Fallback: built-in synth arpeggio if synth_mode or no HMPs decoded. */
    if (ncooked == 0u) {
        uint8_t *smf = NULL;
        size_t smf_len = 0;
        if (make_synth_arpeggio_smf(&smf, &smf_len) == 0) {
            char key[12];
            make_song_key("DESCENT", key);
            if (slice_song_to_mids(key, smf, smf_len, &bank, &midb,
                                   gmbk_to_midb, &cooked[0]) == 0) {
                ncooked = 1u;
            }
            free(smf);
        }
    }

    free(gmbk_to_midb);
    gmbk_close(&bank);

    if (ncooked == 0u) {
        mbuf_free(&midb);
        return -1;
    }

    qsort(cooked, ncooked, sizeof(cooked_song_t), cmp_cooked_song);

    uint32_t max_row = 0;
    for (uint32_t i = 0; i < ncooked; ++i) {
        if (cooked[i].load_bytes > max_row)
            max_row = cooked[i].load_bytes;
    }

    uint32_t dir_end = pad16_u32(32u + 32u * ncooked);
    mbuf_t midd;
    memset(&midd, 0, sizeof(midd));
    if (mbuf_push(&midd, "MIDD", 4u) != 0 ||
        mbuf_push_be32(&midd, 1u) != 0 ||
        mbuf_push_be32(&midd, 2u) != 0 ||
        mbuf_push_be32(&midd, 4u) != 0 ||
        mbuf_push_be32(&midd, ncooked) != 0 ||
        mbuf_push_be32(&midd, pad16_u32(max_row)) != 0 ||
        mbuf_push_be32(&midd, D64_MIDI_RATE) != 0 ||
        mbuf_push_be32(&midd, 0u) != 0) {
        goto fail_out;
    }

    uint32_t rec_off = dir_end;
    for (uint32_t i = 0; i < ncooked; ++i) {
        if (mbuf_push(&midd, cooked[i].key, 12u) != 0 ||
            mbuf_push_be32(&midd, rec_off) != 0 ||
            mbuf_push_be32(&midd, cooked[i].mids_len) != 0 ||
            mbuf_push_be32(&midd, cooked[i].load_bytes) != 0 ||
            mbuf_push_be16(&midd, cooked[i].nsamp) != 0 ||
            mbuf_push_be16(&midd, 0u) != 0 ||
            mbuf_push_be32(&midd, 0u) != 0) {
            goto fail_out;
        }
        rec_off += cooked[i].mids_len;
    }
    if (mbuf_push_zeros(&midd, dir_end - (uint32_t)midd.len) != 0)
        goto fail_out;

    for (uint32_t i = 0; i < ncooked; ++i) {
        if (mbuf_push(&midd, cooked[i].mids_data, cooked[i].mids_len) != 0)
            goto fail_out;
        free(cooked[i].mids_data);
        cooked[i].mids_data = NULL;
    }

    if (midb.len == 0u) {
        if (mbuf_push_zeros(&midb, 16u) != 0)
            goto fail_out;
    } else {
        size_t mpad = ((midb.len + 15u) & ~15u) - midb.len;
        if (mbuf_push_zeros(&midb, mpad) != 0)
            goto fail_out;
    }

    *out_midd     = midd.data;
    *out_midd_len = midd.len;
    *out_midb     = midb.data;
    *out_midb_len = midb.len;
    if (out_song_count) *out_song_count = ncooked;
    return 0;

fail_out:
    for (uint32_t i = 0; i < ncooked; ++i)
        free(cooked[i].mids_data);
    mbuf_free(&midd);
    mbuf_free(&midb);
    return -1;
}
