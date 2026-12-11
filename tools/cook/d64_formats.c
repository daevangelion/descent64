/* SPDX-License-Identifier: MIT */
/*
 * d64_formats.c — Clean-room offline parsers for Descent 1/2 asset archives.
 *
 * Implements strictly from:
 *   - docs/formats/hog-pig-txb.md
 *   - docs/formats/rdl-rl2.md
 *   - docs/formats/pof-sprites-tables.md
 *   - docs/formats/shareware-d1.md
 *   - docs/formats/d2-ham-pig-snd.md
 */
#include "d64_formats.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- Little-endian binary helpers --- */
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

static int32_t rd_s32_le(const uint8_t *p)
{
    return (int32_t)rd_u32_le(p);
}

static uint16_t rd_u16_be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void wr_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr_s16_le(uint8_t *p, int16_t v)
{
    wr_u16_le(p, (uint16_t)v);
}

static void wr_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void wr_s32_le(uint8_t *p, int32_t v)
{
    wr_u32_le(p, (uint32_t)v);
}

static int ascii_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
}

static int ascii_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (ascii_lower((unsigned char)*a) != ascii_lower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* ============================================================================
 * 1. HOG Archive ("DHF") & TXB Cipher
 * ============================================================================ */

void d64_txb_decode(const uint8_t *src, size_t len, char *dst)
{
    if (!dst)
        return;
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = src[i];
        if (c != 0x0au) {
            uint8_t t = (uint8_t)(((c << 1) | (c >> 7)) ^ 0xd3u);
            c = (uint8_t)((t << 1) | (t >> 7));
        }
        dst[i] = (char)c;
    }
    dst[len] = '\0';
}

int d64_hog_open_mem(const uint8_t *buf, size_t len, d64_hog_t *out)
{
    if (!buf || len < 3u || !out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (buf[0] != 'D' || buf[1] != 'H' || buf[2] != 'F')
        return -1;

    uint32_t count = 0;
    size_t pos = 3u;
    while (pos + 17u <= len) {
        uint32_t sz = rd_u32_le(buf + pos + 13u);
        pos += 17u;
        if (sz > len - pos)
            break;
        count++;
        pos += sz;
    }

    d64_hog_entry_t *entries = (d64_hog_entry_t *)calloc(count > 0u ? count : 1u, sizeof(*entries));
    if (!entries)
        return -1;

    uint32_t idx = 0;
    pos = 3u;
    while (pos + 17u <= len && idx < count) {
        d64_hog_entry_t *e = &entries[idx];
        memcpy(e->name, buf + pos, 13u);
        e->name[13] = '\0';
        e->size = rd_u32_le(buf + pos + 13u);
        pos += 17u;
        if (e->size > len - pos)
            break;
        e->offset = pos;
        pos += e->size;
        idx++;
    }

    out->file_data = buf;
    out->file_len  = len;
    out->owns_buf  = 0;
    out->nentries  = idx;
    out->entries   = entries;
    return 0;
}

void d64_hog_close(d64_hog_t *hog)
{
    if (!hog)
        return;
    free(hog->entries);
    if (hog->owns_buf)
        free((void *)hog->file_data);
    memset(hog, 0, sizeof(*hog));
}

const uint8_t *d64_hog_find(const d64_hog_t *hog, const char *member_name, size_t *out_size)
{
    if (out_size) *out_size = 0;
    if (!hog || !hog->file_data || !member_name)
        return NULL;
    for (uint32_t i = 0; i < hog->nentries; ++i) {
        if (ascii_eq_ci(hog->entries[i].name, member_name)) {
            if (out_size) *out_size = (size_t)hog->entries[i].size;
            return hog->file_data + hog->entries[i].offset;
        }
    }
    return NULL;
}

int d64_hog_extract_mem(const d64_hog_t *hog, const char *member_name,
                        uint8_t **out_data, size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;
    if (!hog || !member_name || !out_data || !out_size)
        return -1;
    size_t sz = 0;
    const uint8_t *ptr = d64_hog_find(hog, member_name, &sz);
    if (!ptr)
        return -1;
    uint8_t *buf = (uint8_t *)malloc(sz > 0u ? sz : 1u);
    if (!buf)
        return -1;
    if (sz > 0u)
        memcpy(buf, ptr, sz);
    *out_data = buf;
    *out_size = sz;
    return 0;
}

#ifndef D64_WASM
int d64_hog_open(const char *hog_path, d64_hog_t *out)
{
    if (!hog_path || !out)
        return -1;
    memset(out, 0, sizeof(*out));
    FILE *f = fopen(hog_path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long flen_l = ftell(f);
    if (flen_l < 3 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t flen = (size_t)flen_l;
    uint8_t *buf = (uint8_t *)malloc(flen);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, flen, f) != flen) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    if (d64_hog_open_mem(buf, flen, out) != 0) {
        free(buf);
        return -1;
    }
    out->owns_buf = 1;
    return 0;
}

int d64_hog_extract(const char *hog_path, const char *member_name,
                    uint8_t **out_data, size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;
    if (!hog_path || !member_name || !out_data || !out_size)
        return -1;

    FILE *f = fopen(hog_path, "rb");
    if (!f)
        return -1;

    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long flen_l = ftell(f);
    if (flen_l < 3 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t flen = (size_t)flen_l;

    uint8_t sig[3];
    if (fread(sig, 1, 3, f) != 3 || sig[0] != 'D' || sig[1] != 'H' || sig[2] != 'F') {
        fclose(f);
        return -1;
    }

    size_t pos = 3;
    while (pos + 17u <= flen) {
        uint8_t rec[17];
        if (fread(rec, 1, 17, f) != 17)
            break;
        pos += 17u;

        char name[14];
        memcpy(name, rec, 13);
        name[13] = '\0';
        uint32_t sz = rd_u32_le(rec + 13);
        if (sz > flen - pos)
            break;

        if (ascii_eq_ci(name, member_name)) {
            uint8_t *buf = (uint8_t *)malloc(sz > 0u ? (size_t)sz : 1u);
            if (!buf) {
                fclose(f);
                return -1;
            }
            if (sz > 0u && fread(buf, 1, sz, f) != sz) {
                free(buf);
                fclose(f);
                return -1;
            }
            fclose(f);
            *out_data = buf;
            *out_size = (size_t)sz;
            return 0;
        }

        pos += sz;
        if (fseek(f, (long)pos, SEEK_SET) != 0)
            break;
    }

    fclose(f);
    return -1;
}
#endif

/* ============================================================================
 * 2. VGA6 Palette & Big-Endian RGBA5551 TLUT Conversion
 * ============================================================================ */

int d64_pal_load_named_mem(const d64_hog_t *hog, const char *pal_name, uint8_t out_rgb[768])
{
    if (!hog || !pal_name || !pal_name[0] || !out_rgb)
        return -1;
    size_t rlen = 0;
    const uint8_t *raw = d64_hog_find(hog, pal_name, &rlen);
    if (!raw || rlen < 768u)
        return -1;
    for (unsigned i = 0; i < 768u; ++i) {
        unsigned v = raw[i];
        if (v > 63u) v = 63u;
        out_rgb[i] = (uint8_t)((v * 255u) / 63u);
    }
    return 0;
}

int d64_pal_load_vga6_mem(const d64_hog_t *hog, uint8_t out_rgb[768])
{
    return d64_pal_load_named_mem(hog, "palette.256", out_rgb);
}

#ifndef D64_WASM
int d64_pal_load_vga6_hog(const char *hog_path, uint8_t out_rgb[768])
{
    if (!hog_path || !out_rgb)
        return -1;

    uint8_t *raw = NULL;
    size_t rlen = 0;
    if (d64_hog_extract(hog_path, "palette.256", &raw, &rlen) != 0 || !raw || rlen < 768u) {
        free(raw);
        return -1;
    }

    for (unsigned i = 0; i < 768u; ++i) {
        unsigned v = raw[i];
        if (v > 63u) v = 63u;
        out_rgb[i] = (uint8_t)((v * 255u) / 63u);
    }

    free(raw);
    return 0;
}
#endif

void d64_pal_rgb888_to_tlut5551_be(const uint8_t rgb[768], uint8_t out_tlut[512], int opaque255)
{
    for (unsigned i = 0; i < 256u; ++i) {
        uint16_t r = (uint16_t)(rgb[i * 3u + 0u] >> 3);
        uint16_t g = (uint16_t)(rgb[i * 3u + 1u] >> 3);
        uint16_t b = (uint16_t)(rgb[i * 3u + 2u] >> 3);
        uint16_t a = (i == 255u && !opaque255) ? 0u : 1u;
        uint16_t c = (uint16_t)((r << 11) | (g << 6) | (b << 1) | a);
        out_tlut[i * 2u + 0u] = (uint8_t)(c >> 8);
        out_tlut[i * 2u + 1u] = (uint8_t)(c & 0xffu);
    }
}

/* ============================================================================
 * 3. 8-Bit ZSoft PCX Decoder
 * ============================================================================ */

int d64_pcx8_decode(const uint8_t *src, size_t src_len,
                    uint8_t *out_pixels, size_t out_cap,
                    uint16_t *out_w, uint16_t *out_h,
                    uint8_t out_pal[768])
{
    if (!src || src_len < 128u + 769u || !out_pixels)
        return -1;

    if (src[0] != 0x0au || src[2] != 1u || src[3] != 8u || src[65] != 1u)
        return -1;

    uint16_t xmin = rd_u16_le(src + 4);
    uint16_t ymin = rd_u16_le(src + 6);
    uint16_t xmax = rd_u16_le(src + 8);
    uint16_t ymax = rd_u16_le(src + 10);
    if (xmax < xmin || ymax < ymin)
        return -1;

    uint32_t w = (uint32_t)(xmax - xmin) + 1u;
    uint32_t h = (uint32_t)(ymax - ymin) + 1u;
    uint16_t bpl = rd_u16_le(src + 66);
    if (bpl < w || (size_t)w * (size_t)h > out_cap)
        return -1;

    if (src[src_len - 769u] != 0x0cu)
        return -1;

    size_t pos = 128u;
    size_t data_end = src_len - 769u;

    for (uint32_t y = 0; y < h; ++y) {
        uint8_t *row = out_pixels + (size_t)y * (size_t)w;
        uint32_t col = 0;
        while (col < bpl) {
            if (pos >= data_end)
                return -1;
            uint8_t b = src[pos++];
            uint32_t count = 1u;
            uint8_t val = b;
            if ((b & 0xc0u) == 0xc0u) {
                count = (uint32_t)(b & 0x3fu);
                if (pos >= data_end)
                    return -1;
                val = src[pos++];
            }
            for (uint32_t k = 0; k < count && col < bpl; ++k, ++col) {
                if (col < w)
                    row[col] = val;
            }
        }
    }

    if (out_pal)
        memcpy(out_pal, src + (src_len - 768u), 768u);
    if (out_w) *out_w = (uint16_t)w;
    if (out_h) *out_h = (uint16_t)h;
    return 0;
}

/* ============================================================================
 * 4. PIG Texture & Sound Archive (Registered D1 v1.4a & Shareware D1)
 * ============================================================================ */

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

int d64_pig_open_mem(const uint8_t *buf, size_t flen, d64_pig_t *out)
{
    if (!buf || flen < 8u || !out)
        return -1;
    memset(out, 0, sizeof(*out));

    /* Descent 2 planet PIG ("PPIG" v2, 18-byte bitmap headers, no embedded sounds) */
    if (flen >= 12u && memcmp(buf, "PPIG", 4) == 0) {
        uint32_t ver = rd_u32_le(buf + 4u);
        uint32_t nb  = rd_u32_le(buf + 8u);
        if (ver != 2u || nb == 0u || nb > 16384u)
            return -1;
        size_t bm_table_off   = 12u;
        size_t bm_table_bytes = (size_t)nb * 18u;
        if (bm_table_bytes > flen - bm_table_off)
            return -1;
        size_t payload_base = bm_table_off + bm_table_bytes;

        d64_pig_bm_hdr_t *bitmaps = (d64_pig_bm_hdr_t *)calloc(nb, sizeof(d64_pig_bm_hdr_t));
        if (!bitmaps)
            return -1;

        for (uint32_t i = 0; i < nb; ++i) {
            const uint8_t *e = buf + bm_table_off + (size_t)i * 18u;
            d64_pig_bm_hdr_t *bm = &bitmaps[i];
            memcpy(bm->name, e, 8);
            bm->name[8]   = '\0';
            bm->dflags    = e[8];
            bm->width     = (uint16_t)((uint16_t)e[9]  + (((uint16_t)(e[11] & 0x0fu)) << 8));
            bm->height    = (uint16_t)((uint16_t)e[10] + (((uint16_t)(e[11] & 0xf0u)) << 4));
            bm->flags     = e[12];
            bm->avg_color = e[13];
            bm->rel_off   = rd_s32_le(e + 14);
        }

        out->file_data    = buf;
        out->file_len     = flen;
        out->owns_buf     = 0;
        out->is_d2_ppig   = 1;
        out->data_off     = 0u;
        out->payload_base = payload_base;
        out->ntex         = 0u;
        out->textures     = NULL;
        out->nbitmaps     = nb;
        out->bitmaps      = bitmaps;
        out->nsounds      = 0u;
        out->sounds       = NULL;
        return 0;
    }

    uint32_t w0 = rd_u32_le(buf + 0);
    uint32_t w1 = rd_u32_le(buf + 4);

    size_t data_off = 0;
    uint32_t ntex = 0;
    uint32_t nb = 0;
    uint32_t ns = 0;

    if (w0 >= 1u && w0 <= 4000u && w1 <= 500u) {
        /* Shareware D1 PIG */
        data_off = 0;
        ntex = 0;
        nb = w0;
        ns = w1;
    } else if (w0 >= 0x10000u && (size_t)w0 + 8u <= flen) {
        /* Registered D1 v1.4a PIG */
        data_off = (size_t)w0;
        ntex = w1;
        if (8u + (size_t)ntex * 2u > data_off)
            return -1;
        nb = rd_u32_le(buf + data_off + 0);
        ns = rd_u32_le(buf + data_off + 4);
    } else {
        return -1;
    }

    size_t bm_table_off = data_off + 8u;
    size_t bm_table_bytes = (size_t)nb * 17u;
    size_t snd_table_bytes = (size_t)ns * 20u;
    if (bm_table_off > flen || bm_table_bytes > flen - bm_table_off ||
        snd_table_bytes > flen - bm_table_off - bm_table_bytes) {
        return -1;
    }
    size_t snd_table_off = bm_table_off + bm_table_bytes;
    size_t payload_base = snd_table_off + snd_table_bytes;

    uint16_t *textures = NULL;
    if (ntex > 0u) {
        textures = (uint16_t *)malloc((size_t)ntex * sizeof(uint16_t));
        if (!textures)
            return -1;
        for (uint32_t i = 0; i < ntex; ++i)
            textures[i] = rd_u16_le(buf + 8u + (size_t)i * 2u);
    }

    d64_pig_bm_hdr_t *bitmaps = (d64_pig_bm_hdr_t *)calloc(nb > 0u ? nb : 1u, sizeof(d64_pig_bm_hdr_t));
    d64_pig_snd_hdr_t *sounds = (d64_pig_snd_hdr_t *)calloc(ns > 0u ? ns : 1u, sizeof(d64_pig_snd_hdr_t));
    if (!bitmaps || !sounds) {
        free(textures);
        free(bitmaps);
        free(sounds);
        return -1;
    }

    for (uint32_t i = 0; i < nb; ++i) {
        const uint8_t *e = buf + bm_table_off + (size_t)i * 17u;
        d64_pig_bm_hdr_t *bm = &bitmaps[i];
        memcpy(bm->name, e, 8);
        bm->name[8] = '\0';
        bm->dflags    = e[8];
        bm->width     = (uint16_t)((uint16_t)e[9] + ((e[8] & 0x80u) ? 256u : 0u));
        bm->height    = (uint16_t)e[10];
        bm->flags     = e[11];
        bm->avg_color = e[12];
        bm->rel_off   = rd_s32_le(e + 13);
    }

    for (uint32_t i = 0; i < ns; ++i) {
        const uint8_t *e = buf + snd_table_off + (size_t)i * 20u;
        d64_pig_snd_hdr_t *sn = &sounds[i];
        memcpy(sn->name, e, 8);
        sn->name[8] = '\0';
        sn->length      = rd_u32_le(e + 8);
        sn->data_length = rd_u32_le(e + 12);
        sn->offset      = rd_u32_le(e + 16);
    }

    out->file_data    = buf;
    out->file_len     = flen;
    out->owns_buf     = 0;
    out->data_off     = data_off;
    out->payload_base = payload_base;
    out->ntex         = ntex;
    out->textures     = textures;
    out->nbitmaps     = nb;
    out->bitmaps      = bitmaps;
    out->nsounds      = ns;
    out->sounds       = sounds;
    return 0;
}

#ifndef D64_WASM
int d64_pig_open(const char *pig_path, d64_pig_t *out)
{
    if (!pig_path || !out)
        return -1;
    memset(out, 0, sizeof(*out));

    FILE *f = fopen(pig_path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long flen_l = ftell(f);
    if (flen_l < 8 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t flen = (size_t)flen_l;

    uint8_t *buf = (uint8_t *)malloc(flen);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, flen, f) != flen) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (d64_pig_open_mem(buf, flen, out) != 0) {
        free(buf);
        return -1;
    }
    out->owns_buf = 1;
    return 0;
}
#endif

void d64_pig_close(d64_pig_t *pig)
{
    if (!pig) return;
    if (pig->owns_buf)
        free((void *)pig->file_data);
    free(pig->textures);
    free(pig->bitmaps);
    free(pig->sounds);
    memset(pig, 0, sizeof(*pig));
}

uint16_t d64_pig_find_bitmap(const d64_pig_t *pig, const char *name)
{
    if (!pig || !name || !name[0])
        return 0u;
    char base[16];
    size_t k = 0;
    while (name[k] && name[k] != '.' && k < sizeof(base) - 1u) {
        base[k] = name[k];
        k++;
    }
    base[k] = '\0';
    uint16_t first_any = 0u;
    for (uint32_t i = 0; i < pig->nbitmaps; ++i) {
        if (ascii_eq_ci(pig->bitmaps[i].name, base)) {
            if ((pig->bitmaps[i].dflags & 0x3fu) == 0u)
                return (uint16_t)(i + 1u);
            if (first_any == 0u)
                first_any = (uint16_t)(i + 1u);
        }
    }
    return first_any;
}

void d64_pig_bitmap_free(d64_pig_bitmap_t *bm)
{
    if (!bm) return;
    free(bm->pixels);
    memset(bm, 0, sizeof(*bm));
}

int d64_pig_decode_bitmap(const d64_pig_t *pig, uint32_t bm_idx, d64_pig_bitmap_t *out)
{
    if (!pig || !pig->file_data || !out || bm_idx >= pig->nbitmaps)
        return -1;
    memset(out, 0, sizeof(*out));

    const d64_pig_bm_hdr_t *bm = &pig->bitmaps[bm_idx];
    if (bm->width == 0u || bm->height == 0u || bm->rel_off < 0)
        return -1;

    size_t abs_off = pig->payload_base + (size_t)bm->rel_off;
    if (abs_off >= pig->file_len)
        return -1;

    size_t npix = (size_t)bm->width * (size_t)bm->height;
    uint8_t *pixels = (uint8_t *)calloc(1, npix);
    if (!pixels)
        return -1;

    if (bm->flags & D64_PIG_BM_RLE) {
        if (abs_off + 4u > pig->file_len) {
            free(pixels);
            return -1;
        }
        uint32_t total_bytes = rd_u32_le(pig->file_data + abs_off);
        int rle_big = (bm->flags & D64_PIG_BM_RLE_BIG) != 0;
        size_t row_tbl_bytes = (size_t)bm->height * (rle_big ? 2u : 1u);
        if (total_bytes < 4u + row_tbl_bytes || abs_off + total_bytes > pig->file_len) {
            free(pixels);
            return -1;
        }

        const uint8_t *row_tbl = pig->file_data + abs_off + 4u;
        const uint8_t *row_ptr = row_tbl + row_tbl_bytes;
        const uint8_t *end_ptr = pig->file_data + abs_off + total_bytes;

        for (uint16_t y = 0; y < bm->height; ++y) {
            uint16_t rlen = rle_big ? rd_u16_le(row_tbl + (size_t)y * 2u) : (uint16_t)row_tbl[y];
            if ((size_t)(end_ptr - row_ptr) < (size_t)rlen) {
                free(pixels);
                return -1;
            }
            uint8_t *dst = pixels + (size_t)y * (size_t)bm->width;
            size_t pos = 0;
            uint16_t x = 0;
            while (pos < (size_t)rlen) {
                uint8_t b = row_ptr[pos++];
                if ((b & 0xe0u) == 0xe0u) {
                    uint8_t count = (uint8_t)(b & 0x1fu);
                    if (count == 0u)
                        break;
                    if (pos >= (size_t)rlen)
                        break;
                    uint8_t val = row_ptr[pos++];
                    for (uint8_t k = 0; k < count && x < bm->width; ++k)
                        dst[x++] = val;
                } else {
                    if (x < bm->width)
                        dst[x++] = b;
                }
            }
            row_ptr += rlen;
        }
    } else {
        if (npix > pig->file_len - abs_off) {
            free(pixels);
            return -1;
        }
        memcpy(pixels, pig->file_data + abs_off, npix);
    }

    out->width     = bm->width;
    out->height    = bm->height;
    out->flags     = bm->flags;
    out->avg_color = bm->avg_color;
    out->pixels    = pixels;
    return 0;
}

int d64_pig_decode_tmap(const d64_pig_t *pig, uint16_t tmap_idx, d64_pig_bitmap_t *out)
{
    if (!pig || !out)
        return -1;
    if (pig->ntex > 0u) {
        if (tmap_idx >= pig->ntex)
            return -1;
        uint16_t bm_id = pig->textures[tmap_idx];
        if (bm_id < 1u || bm_id > pig->nbitmaps)
            return -1;
        return d64_pig_decode_bitmap(pig, (uint32_t)(bm_id - 1u), out);
    }
    /* Shareware PIG fallback: direct bitmap index */
    if (tmap_idx >= pig->nbitmaps)
        return -1;
    return d64_pig_decode_bitmap(pig, (uint32_t)tmap_idx, out);
}

int d64_pig_decode_named(const d64_pig_t *pig, const char *name, d64_pig_bitmap_t *out)
{
    if (!pig || !name || !out)
        return -1;
    for (uint32_t i = 0; i < pig->nbitmaps; ++i) {
        if (ascii_eq_ci(pig->bitmaps[i].name, name))
            return d64_pig_decode_bitmap(pig, i, out);
    }
    return -1;
}

int d64_pig_extract_sfx(const d64_pig_t *pig, const char *name,
                        uint8_t *out_u8, size_t out_cap, size_t *out_len)
{
    if (out_len) *out_len = 0;
    if (!pig || !pig->file_data || !name || !out_u8 || out_cap == 0u)
        return -1;

    const d64_pig_snd_hdr_t *sn = NULL;
    for (uint32_t i = 0; i < pig->nsounds; ++i) {
        if (ascii_eq_ci(pig->sounds[i].name, name)) {
            sn = &pig->sounds[i];
            break;
        }
    }
    if (!sn)
        return -1;

    size_t abs_off = pig->payload_base + (size_t)sn->offset;
    if (abs_off > pig->file_len || sn->data_length > pig->file_len - abs_off)
        return -1;

    const uint8_t *src = pig->file_data + abs_off;
    size_t want = (size_t)sn->length;
    if (want > out_cap)
        want = out_cap;

    if (sn->data_length >= sn->length) {
        /* Raw unsigned 8-bit PCM */
        memcpy(out_u8, src, want);
        if (out_len) *out_len = want;
        return 0;
    }

    /* Standard 1992 IMA 4-bit ADPCM (low nibble first, high nibble second) */
    int32_t predictor = 0;
    int32_t index = 0;
    int32_t step = 7;
    size_t produced = 0;

    for (uint32_t bi = 0; bi < sn->data_length && produced < want; ++bi) {
        uint8_t byte = src[bi];
        for (int half = 0; half < 2 && produced < want; ++half) {
            uint8_t nib = (half == 0) ? (uint8_t)(byte & 0x0fu) : (uint8_t)((byte >> 4) & 0x0fu);
            int32_t diff = step >> 3;
            if (nib & 1u) diff += step >> 2;
            if (nib & 2u) diff += step >> 1;
            if (nib & 4u) diff += step;
            if (nib & 8u) predictor -= diff;
            else          predictor += diff;
            if (predictor > 32767)  predictor = 32767;
            if (predictor < -32768) predictor = -32768;

            index += k_ima_index_table[nib & 0x0fu];
            if (index < 0)  index = 0;
            if (index > 88) index = 88;
            step = k_ima_step_table[index];

            out_u8[produced++] = (uint8_t)(((predictor >> 8) & 0xff) ^ 0x80);
        }
    }

    if (out_len) *out_len = produced;
    return 0;
}

/* ============================================================================
 * 4a. Descent 2 DSND v1 Sound Archive (DESCENT2.S11 / DESCENT2.S22)
 * ============================================================================ */

int d64_snd_open_mem(const uint8_t *buf, size_t flen, d64_snd_t *out)
{
    if (!buf || flen < 12u || !out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (memcmp(buf, "DSND", 4) != 0)
        return -1;

    uint32_t ver = rd_u32_le(buf + 4u);
    uint32_t ns  = rd_u32_le(buf + 8u);
    if (ver != 1u || ns > 4096u)
        return -1;

    size_t tbl_off   = 12u;
    size_t tbl_bytes = (size_t)ns * 20u;
    if (tbl_bytes > flen - tbl_off)
        return -1;

    d64_pig_snd_hdr_t *sounds = (d64_pig_snd_hdr_t *)calloc(ns > 0u ? ns : 1u, sizeof(d64_pig_snd_hdr_t));
    if (!sounds)
        return -1;

    for (uint32_t i = 0; i < ns; ++i) {
        const uint8_t *e = buf + tbl_off + (size_t)i * 20u;
        d64_pig_snd_hdr_t *sn = &sounds[i];
        memcpy(sn->name, e, 8);
        sn->name[8]     = '\0';
        sn->length      = rd_u32_le(e + 8u);
        sn->data_length = rd_u32_le(e + 12u);
        sn->offset      = rd_u32_le(e + 16u);
    }

    out->file_data    = buf;
    out->file_len     = flen;
    out->owns_buf     = 0;
    out->payload_base = tbl_off + tbl_bytes;
    out->nsounds      = ns;
    out->sounds       = sounds;
    return 0;
}

#ifndef D64_WASM
int d64_snd_open(const char *snd_path, d64_snd_t *out)
{
    if (!snd_path || !out)
        return -1;
    memset(out, 0, sizeof(*out));

    FILE *f = fopen(snd_path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long flen_l = ftell(f);
    if (flen_l < 12 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t flen = (size_t)flen_l;
    uint8_t *buf = (uint8_t *)malloc(flen);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, flen, f) != flen) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (d64_snd_open_mem(buf, flen, out) != 0) {
        free(buf);
        return -1;
    }
    out->owns_buf = 1;
    return 0;
}
#endif

void d64_snd_close(d64_snd_t *snd)
{
    if (!snd) return;
    if (snd->owns_buf)
        free((void *)snd->file_data);
    free(snd->sounds);
    memset(snd, 0, sizeof(*snd));
}

int d64_snd_read_pcm(const d64_snd_t *snd, uint32_t snd_idx,
                     uint8_t *out_u8, size_t out_cap, size_t *out_len)
{
    if (out_len) *out_len = 0;
    if (!snd || !snd->file_data || snd_idx >= snd->nsounds || !out_u8 || out_cap == 0u)
        return -1;

    const d64_pig_snd_hdr_t *sn = &snd->sounds[snd_idx];
    size_t abs_off = snd->payload_base + (size_t)sn->offset;
    if (abs_off > snd->file_len || sn->data_length > snd->file_len - abs_off)
        return -1;

    const uint8_t *src = snd->file_data + abs_off;
    size_t want = (size_t)sn->length;
    if (want > out_cap)
        want = out_cap;
    if (want > (size_t)sn->data_length && sn->data_length >= sn->length)
        want = (size_t)sn->data_length;

    if (sn->data_length >= sn->length) {
        memcpy(out_u8, src, want);
        if (out_len) *out_len = want;
        return 0;
    }

    int32_t predictor = 0;
    int32_t index = 0;
    int32_t step = 7;
    size_t produced = 0;
    for (uint32_t bi = 0; bi < sn->data_length && produced < want; ++bi) {
        uint8_t byte = src[bi];
        for (int half = 0; half < 2 && produced < want; ++half) {
            uint8_t nib = (half == 0) ? (uint8_t)(byte & 0x0fu) : (uint8_t)((byte >> 4) & 0x0fu);
            int32_t diff = step >> 3;
            if (nib & 1u) diff += step >> 2;
            if (nib & 2u) diff += step >> 1;
            if (nib & 4u) diff += step;
            if (nib & 8u) predictor -= diff;
            else          predictor += diff;
            if (predictor > 32767)  predictor = 32767;
            if (predictor < -32768) predictor = -32768;
            index += k_ima_index_table[nib & 0x0fu];
            if (index < 0)  index = 0;
            if (index > 88) index = 88;
            step = k_ima_step_table[index];
            out_u8[produced++] = (uint8_t)(((predictor >> 8) & 0xff) ^ 0x80);
        }
    }
    if (out_len) *out_len = produced;
    return 0;
}

int d64_pig_parse_tables(const d64_pig_t *pig, d64_pig_tables_t *out)
{
    /* Fixed D1 Registered v1.4a table capacities inside DESCENT.PIG header. */
    enum {
        D1_VCLIPS     = 70,
        D1_EFFECTS    = 60,
        D1_WALL_ANIMS = 30,
        D1_ROBOTS     = 30,
        D1_WEAPONS    = 30,
        D1_POWERUPS   = 29,
        D1_POFS       = 85,
        D1_OBJBMS     = 210
    };
    if (!pig || !pig->file_data || !out || pig->data_off < 0x10000u)
        return -1;
    memset(out, 0, sizeof(*out));

    const uint8_t *buf = pig->file_data;
    size_t limit = pig->data_off;

    /* Validate minimum table footprint up through N_polygon_models (0x0f136 + 4). */
    if (limit < 0x0f13au)
        return -1;

    /* 0. TmapInfo[800] lighting at 0x00648 (stride 26 B: filename[13], flags(1), lighting(4), ...) */
    for (uint32_t i = 0; i < 800u; ++i) {
        size_t o = 0x00648u + (size_t)i * 26u;
        out->tmap_lit[i] = (rd_s32_le(buf + o + 14u) > 0) ? 1u : 0u;
        out->tmap_destroyed[i] = -1;
    }

    /* 1. Vclip[70] at 0x05980 (stride 82 B) */
    out->nvclips = (uint32_t)D1_VCLIPS;
    for (uint32_t i = 0; i < (uint32_t)D1_VCLIPS; ++i) {
        size_t o = 0x05980u + (size_t)i * 82u;
        out->vclips[i].play_time  = rd_s32_le(buf + o + 0u);
        out->vclips[i].num_frames = rd_s32_le(buf + o + 4u);
        for (uint32_t k = 0; k < 30u; ++k)
            out->vclips[i].frames[k] = rd_u16_le(buf + o + 18u + (size_t)k * 2u);
    }

    /* 1b. Num_effects + Effects[60] at 0x06fec (stride 130 B) */
    int32_t neff = rd_s32_le(buf + 0x06fecu);
    if (neff < 0 || (uint32_t)neff > (uint32_t)D1_EFFECTS)
        return -1;
    out->neffects = (uint32_t)neff;
    for (uint32_t i = 0; i < out->neffects; ++i) {
        size_t o = 0x06ff0u + (size_t)i * 130u;
        d64_pig_effect_t *e = &out->effects[i];
        e->play_time               = rd_s32_le(buf + o + 0u);
        e->num_frames              = rd_s32_le(buf + o + 4u);
        for (uint32_t k = 0; k < 30u; ++k)
            e->frames[k] = rd_u16_le(buf + o + 18u + (size_t)k * 2u);
        e->changing_wall_texture   = rd_s16_le(buf + o + 90u);
        e->changing_object_texture = rd_s16_le(buf + o + 92u);
        e->flags                   = rd_u32_le(buf + o + 94u);
        e->crit_clip               = rd_s32_le(buf + o + 98u);
        e->dest_bm_num             = rd_s32_le(buf + o + 102u);
        e->dest_vclip              = rd_s32_le(buf + o + 106u);
        e->dest_eclip              = rd_s32_le(buf + o + 110u);
        e->dest_size               = rd_s32_le(buf + o + 114u);
    }

    /* 1c. Num_wall_anims + WallAnims[30] at 0x08e68 (stride 66 B) */
    int32_t nwa = rd_s32_le(buf + 0x08e68u);
    if (nwa < 0 || (uint32_t)nwa > (uint32_t)D1_WALL_ANIMS)
        return -1;
    out->nwall_anims = (uint32_t)nwa;
    for (uint32_t i = 0; i < out->nwall_anims; ++i) {
        size_t o = 0x08e6cu + (size_t)i * 66u;
        d64_pig_wall_anim_t *w = &out->wall_anims[i];
        w->play_time  = rd_s32_le(buf + o + 0u);
        w->num_frames = rd_s16_le(buf + o + 4u);
        for (uint32_t k = 0; k < 20u; ++k)
            w->frames[k] = rd_s16_le(buf + o + 6u + (size_t)k * 2u);
        w->flags      = rd_s16_le(buf + o + 50u);
    }

    /* 2. Num_robots + Robot_info[30] at 0x09628 (stride 486 B) */
    int32_t nrob = rd_s32_le(buf + 0x09628u);
    if (nrob < 0 || (uint32_t)nrob > (uint32_t)D1_ROBOTS)
        return -1;
    out->nrobots = (uint32_t)nrob;
    for (uint32_t i = 0; i < out->nrobots; ++i) {
        size_t o = 0x0962cu + (size_t)i * 486u;
        d64_pig_robot_t *r = &out->robots[i];
        r->model_num      = rd_s32_le(buf + o + 0u);
        r->n_guns         = rd_s32_le(buf + o + 4u);
        for (int g = 0; g < 2; ++g) {
            for (int k = 0; k < 3; ++k)
                r->gun_points[g][k] = rd_s32_le(buf + o + 8u + (size_t)g * 12u + (size_t)k * 4u);
        }
        r->weapon_type    = (int8_t)buf[o + 120u];
        r->weapon_type2   = -1;
        r->contains_id    = (int8_t)buf[o + 122u];
        r->contains_count = (int8_t)buf[o + 123u];
        r->contains_prob  = (int8_t)buf[o + 124u];
        r->contains_type  = (int8_t)buf[o + 125u];
        r->score_value    = rd_s32_le(buf + o + 126u);
        r->lighting       = rd_s32_le(buf + o + 130u);
        r->strength       = rd_s32_le(buf + o + 134u);
        r->mass           = rd_s32_le(buf + o + 138u);
        r->drag           = rd_s32_le(buf + o + 142u);
        for (int d = 0; d < 5; ++d) {
            r->fov[d]         = rd_s32_le(buf + o + 146u + (size_t)d * 4u);
            r->firing_wait[d] = rd_s32_le(buf + o + 166u + (size_t)d * 4u);
            r->max_speed[d]   = rd_s32_le(buf + o + 246u + (size_t)d * 4u);
            r->circle_dist[d] = rd_s32_le(buf + o + 266u + (size_t)d * 4u);
            r->rapidfire[d]   = (int8_t)buf[o + 286u + (size_t)d];
            r->evade[d]       = (int8_t)buf[o + 291u + (size_t)d];
        }
        r->cloak_type     = buf[o + 296u];
        r->attack_type    = buf[o + 297u];
        r->boss_flag      = buf[o + 298u];
        for (int g = 0; g < 9; ++g) {
            for (int s = 0; s < 5; ++s) {
                size_t ao = o + 302u + (size_t)(g * 5 + s) * 4u;
                r->anim_states[g][s].n_joints = rd_s16_le(buf + ao + 0u);
                r->anim_states[g][s].offset   = rd_s16_le(buf + ao + 2u);
            }
        }
    }

    /* 2a. N_robot_joints + Robot_joints[600] immediately after Robot_info[30] (0x0cf20) */
    {
        uint32_t nj = rd_u32_le(buf + 0x0cf20u);
        if (nj > 600u) nj = 600u;
        if (nj > D64_MAX_ROBOT_JOINTS) nj = D64_MAX_ROBOT_JOINTS;
        out->njoints = nj;
        for (uint32_t j = 0u; j < nj; ++j) {
            size_t jo = 0x0cf24u + (size_t)j * 8u;
            out->joints[j].jointnum = rd_s16_le(buf + jo + 0u);
            out->joints[j].p        = rd_s16_le(buf + jo + 2u);
            out->joints[j].b        = rd_s16_le(buf + jo + 4u);
            out->joints[j].h        = rd_s16_le(buf + jo + 6u);
        }
    }

    /* 2b. Num_weapons + Weapon_info[30] at 0x0e1e4 (stride 115 B) */
    int32_t nwpn = rd_s32_le(buf + 0x0e1e4u);
    if (nwpn < 0 || (uint32_t)nwpn > (uint32_t)D1_WEAPONS)
        return -1;
    out->nweapons = (uint32_t)nwpn;
    for (uint32_t i = 0; i < D64_MAX_WEAPON_TYPES; ++i) {
        out->weapons[i].model_num  = -1;
        out->weapon_model_inner[i] = -1;
    }
    for (uint32_t i = 0; i < out->nweapons; ++i) {
        size_t o = 0x0e1e8u + (size_t)i * 115u;
        d64_pig_weapon_t *w = &out->weapons[i];
        w->render_type             = buf[o + 0u];
        w->model_num               = (int16_t)(int8_t)buf[o + 1u];
        out->weapon_model_inner[i] = (int32_t)(int8_t)buf[o + 2u];
        w->fire_count              = buf[o + 13u];
        w->ammo_usage              = buf[o + 14u];
        w->homing_flag             = buf[o + 19u];
        w->energy_usage            = rd_s32_le(buf + o + 23u);
        w->fire_wait               = rd_s32_le(buf + o + 27u);
        w->bitmap                  = rd_u16_le(buf + o + 31u);
        for (int d = 0; d < 5; ++d) {
            w->strength[d] = rd_s32_le(buf + o + 45u + (size_t)d * 4u);
            w->speed[d]    = rd_s32_le(buf + o + 65u + (size_t)d * 4u);
        }
        w->lifetime      = rd_s32_le(buf + o + 105u);
        w->damage_radius = rd_s32_le(buf + o + 109u);
    }

    /* 3. Num_powerups + Powerup_info[29] at 0x0ef62 (stride 16 B) */
    int32_t npow = rd_s32_le(buf + 0x0ef62u);
    if (npow < 0 || (uint32_t)npow > (uint32_t)D1_POWERUPS)
        return -1;
    out->npowerups = (uint32_t)npow;
    for (uint32_t i = 0; i < out->npowerups; ++i) {
        size_t o = 0x0ef66u + (size_t)i * 16u;
        out->powerups[i].vclip_num = rd_s32_le(buf + o + 0u);
        out->powerups[i].hit_sound = rd_s32_le(buf + o + 4u);
        out->powerups[i].size      = rd_s32_le(buf + o + 8u);
        out->powerups[i].light     = rd_s32_le(buf + o + 12u);
    }

    /* 4. N_polygon_models + Polygon_models[N] at 0x0f136 (stride 734 B) + raw POF blobs */
    int32_t npof = rd_s32_le(buf + 0x0f136u);
    if (npof <= 0 || (uint32_t)npof > (uint32_t)D1_POFS)
        return -1;
    size_t hdr_end = 0x0f13au + (size_t)npof * 734u;
    if (hdr_end > limit)
        return -1;
    out->npofs = (uint32_t)npof;

    size_t blob_pos = hdr_end;
    for (uint32_t i = 0; i < out->npofs; ++i) {
        size_t o = 0x0f13au + (size_t)i * 734u;
        d64_pig_pof_t *p = &out->pofs[i];
        p->n_submodels     = rd_s32_le(buf + o + 0u);
        p->model_data_size = rd_s32_le(buf + o + 4u);
        if (p->model_data_size < 0 || (size_t)p->model_data_size > limit - blob_pos)
            return -1;
        p->data_off = blob_pos;
        p->blob_ptr = buf + blob_pos;
        blob_pos += (size_t)p->model_data_size;
        for (int s = 0; s < 10; ++s) {
            p->submodel_ptrs[s] = rd_s32_le(buf + o + 12u + (size_t)s * 4u);
            for (int k = 0; k < 3; ++k)
                p->submodel_offsets[s][k] = rd_s32_le(buf + o + 52u + (size_t)s * 12u + (size_t)k * 4u);
            p->submodel_parents[s] = buf[o + 452u + (size_t)s];
        }
        p->rad           = rd_s32_le(buf + o + 726u);
        p->n_textures    = buf[o + 730u];
        p->first_texture = rd_u16_le(buf + o + 731u);
        p->simpler_model = buf[o + 733u];
    }

    /* 5. Skip Dying[85] + Dead[85] (680 B) + Gauges[80] (160 B), then read ObjBitmaps + ObjBitmapPtrs + Player_ship */
    size_t obj_bm_off  = blob_pos + 170u * 4u + 80u * 2u;
    size_t obj_ptr_off = obj_bm_off + (size_t)D1_OBJBMS * 2u;
    size_t pship_off   = obj_ptr_off + (size_t)D1_OBJBMS * 2u;
    if (pship_off + 4u > limit)
        return -1;

    out->nobj_bitmaps = (uint32_t)D1_OBJBMS;
    for (uint32_t i = 0; i < (uint32_t)D1_OBJBMS; ++i) {
        out->obj_bitmaps[i]     = rd_u16_le(buf + obj_bm_off + (size_t)i * 2u);
        out->obj_bitmap_ptrs[i] = rd_u16_le(buf + obj_ptr_off + (size_t)i * 2u);
    }
    out->player_ship_model = rd_s32_le(buf + pship_off);
    out->reactor_modelnum  = 39;
    out->nreactors         = 1u;
    out->reactor_models[0] = 39;
    out->marker_modelnum   = -1;
    out->exit_modelnum = -1;
    out->destroyed_exit_modelnum = -1;
    if (pship_off + 1352u + 8u <= limit) {
        out->exit_modelnum           = rd_s32_le(buf + pship_off + 1352u);
        out->destroyed_exit_modelnum = rd_s32_le(buf + pship_off + 1356u);
    }
    return 0;
}

/* ============================================================================
 * 4c. Descent 2 HAM! v3 Table & POF Parser (docs/formats/d2-ham-pig-snd.md)
 * ============================================================================ */

int d64_ham_parse(const uint8_t *buf, size_t len, d64_pig_tables_t *out)
{
    if (!buf || len < 16u || !out)
        return -1;
    if (memcmp(buf, "HAM!", 4) != 0)
        return -1;

    memset(out, 0, sizeof(*out));
    out->player_ship_model       = -1;
    out->reactor_modelnum        = -1;
    out->marker_modelnum         = -1;
    out->exit_modelnum           = -1;
    out->destroyed_exit_modelnum = -1;
    for (uint32_t i = 0; i < D64_MAX_WEAPON_TYPES; ++i) {
        out->weapons[i].model_num  = -1;
        out->weapon_model_inner[i] = -1;
    }
    for (uint32_t i = 0; i < D64_MAX_REACTORS; ++i)
        out->reactor_models[i] = -1;
    for (uint32_t i = 0; i < D64_MAX_SOUNDS; ++i) {
        out->sounds[i]     = 0xffu;
        out->alt_sounds[i] = 0xffu;
    }

    size_t pos = 4u;
    uint32_t ver = rd_u32_le(buf + pos);
    pos += 4u;
    if (ver < 2u || ver > 4u)
        return -1;
    if (ver < 3u) {
        if (pos + 4u > len) return -1;
        pos += 4u; /* sound_offset on v2 */
    }

    /* 2. Wall Textures: n_textures, uint16 textures[], tmap_info[] (20 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_textures = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_textures > D64_MAX_TMAPS || (size_t)n_textures * 22u > len - pos)
        return -1;
    out->ntmaps = n_textures;
    for (uint32_t i = 0; i < n_textures; ++i) {
        out->tmap_bm[i] = rd_u16_le(buf + pos);
        pos += 2u;
    }
    for (uint32_t i = 0; i < n_textures; ++i) {
        const uint8_t *t = buf + pos;
        out->tmap_flags[i]     = t[0];
        out->tmap_lit[i]       = (rd_s32_le(t + 4u) > 0) ? 1u : 0u;
        out->tmap_eclip[i]     = rd_s16_le(t + 12u);
        out->tmap_destroyed[i] = rd_s16_le(t + 14u);
        out->tmap_slide_u[i]   = rd_s16_le(t + 16u);
        out->tmap_slide_v[i]   = rd_s16_le(t + 18u);
        pos += 20u;
    }

    /* 3. Sound Map: n_sounds, sounds[n_sounds], alt_sounds[n_sounds] */
    if (pos + 4u > len) return -1;
    uint32_t n_sounds = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_sounds * 2u > len - pos)
        return -1;
    out->nsounds = (n_sounds <= D64_MAX_SOUNDS) ? n_sounds : D64_MAX_SOUNDS;
    for (uint32_t i = 0; i < out->nsounds; ++i)
        out->sounds[i] = buf[pos + i];
    pos += n_sounds;
    for (uint32_t i = 0; i < out->nsounds; ++i)
        out->alt_sounds[i] = buf[pos + i];
    pos += n_sounds;

    /* 4. VClips: n_vclips, vclip[] (82 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_vclips = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_vclips > D64_MAX_VCLIPS || (size_t)n_vclips * 82u > len - pos)
        return -1;
    out->nvclips = n_vclips;
    for (uint32_t i = 0; i < n_vclips; ++i) {
        const uint8_t *v = buf + pos;
        out->vclips[i].play_time  = rd_s32_le(v + 0u);
        out->vclips[i].num_frames = rd_s32_le(v + 4u);
        for (uint32_t k = 0; k < 30u; ++k)
            out->vclips[i].frames[k] = rd_u16_le(v + 18u + (size_t)k * 2u);
        pos += 82u;
    }

    /* 5. EClips: n_eclips, eclip[] (130 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_eclips = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_eclips > D64_MAX_ECLIPS || (size_t)n_eclips * 130u > len - pos)
        return -1;
    out->neffects = n_eclips;
    for (uint32_t i = 0; i < n_eclips; ++i) {
        const uint8_t *e = buf + pos;
        d64_pig_effect_t *dst = &out->effects[i];
        dst->play_time               = rd_s32_le(e + 0u);
        dst->num_frames              = rd_s32_le(e + 4u);
        for (uint32_t k = 0; k < 30u; ++k)
            dst->frames[k] = rd_u16_le(e + 18u + (size_t)k * 2u);
        dst->changing_wall_texture   = rd_s16_le(e + 90u);
        dst->changing_object_texture = rd_s16_le(e + 92u);
        dst->flags                   = rd_u32_le(e + 94u);
        dst->crit_clip               = rd_s32_le(e + 98u);
        dst->dest_bm_num             = rd_s32_le(e + 102u);
        dst->dest_vclip              = rd_s32_le(e + 106u);
        dst->dest_eclip              = rd_s32_le(e + 110u);
        dst->dest_size               = rd_s32_le(e + 114u);
        pos += 130u;
    }

    /* 6. WClips: n_wclips, wclip[] (126 B each, frames[50]) */
    if (pos + 4u > len) return -1;
    uint32_t n_wclips = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_wclips > D64_MAX_WCLIPS || (size_t)n_wclips * 126u > len - pos)
        return -1;
    out->nwall_anims = n_wclips;
    for (uint32_t i = 0; i < n_wclips; ++i) {
        const uint8_t *w = buf + pos;
        d64_pig_wall_anim_t *dst = &out->wall_anims[i];
        dst->play_time  = rd_s32_le(w + 0u);
        dst->num_frames = rd_s16_le(w + 4u);
        for (uint32_t k = 0; k < D64_MAX_WCLIP_FRAMES; ++k)
            dst->frames[k] = (int16_t)rd_u16_le(w + 6u + (size_t)k * 2u);
        dst->flags = rd_s16_le(w + 110u);
        pos += 126u;
    }

    /* 7. Robots: n_robots, d2_robot_info[] (480 B each, trailing 0x0000ABCD sentinel) */
    if (pos + 4u > len) return -1;
    uint32_t n_robots = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_robots > D64_MAX_ROBOT_TYPES || (size_t)n_robots * 480u > len - pos)
        return -1;
    out->nrobots = n_robots;
    for (uint32_t i = 0; i < n_robots; ++i) {
        const uint8_t *p = buf + pos;
        if (rd_u32_le(p + 476u) != 0x0000ABCDu)
            return -1;
        d64_pig_robot_t *r = &out->robots[i];
        r->model_num = rd_s32_le(p + 0u);
        for (int g = 0; g < 2; ++g) {
            for (int k = 0; k < 3; ++k)
                r->gun_points[g][k] = rd_s32_le(p + 4u + (size_t)g * 12u + (size_t)k * 4u);
        }
        r->weapon_type    = (int8_t)p[116u];
        r->weapon_type2   = (int8_t)p[117u];
        r->n_guns         = (int32_t)p[118u];
        r->contains_id    = (int8_t)p[119u];
        r->contains_count = (int8_t)p[120u];
        r->contains_prob  = (int8_t)p[121u];
        r->contains_type  = (int8_t)p[122u];
        r->kamikaze       = p[123u];
        r->score_value    = (int32_t)rd_s16_le(p + 124u);
        r->badass         = p[126u];
        r->energy_drain   = p[127u];
        r->lighting       = rd_s32_le(p + 128u);
        r->strength       = rd_s32_le(p + 132u);
        r->mass           = rd_s32_le(p + 136u);
        r->drag           = rd_s32_le(p + 140u);
        for (int d = 0; d < 5; ++d) {
            r->fov[d]         = rd_s32_le(p + 144u + (size_t)d * 4u);
            r->firing_wait[d] = rd_s32_le(p + 164u + (size_t)d * 4u);
            r->max_speed[d]   = rd_s32_le(p + 224u + (size_t)d * 4u);
            r->circle_dist[d] = rd_s32_le(p + 244u + (size_t)d * 4u);
            r->rapidfire[d]   = (int8_t)p[264u + (size_t)d];
            r->evade[d]       = (int8_t)p[269u + (size_t)d];
        }
        r->cloak_type   = p[274u];
        r->attack_type  = p[275u];
        r->boss_flag    = p[280u];
        r->companion    = p[281u];
        r->smart_blobs  = p[282u];
        r->energy_blobs = p[283u];
        r->thief        = p[284u];
        for (int g = 0; g < 9; ++g) {
            for (int s = 0; s < 5; ++s) {
                size_t ao = 296u + (size_t)(g * 5 + s) * 4u;
                r->anim_states[g][s].n_joints = rd_s16_le(p + ao + 0u);
                r->anim_states[g][s].offset   = rd_s16_le(p + ao + 2u);
            }
        }
        pos += 480u;
    }

    /* 8. Robot Joints: n_joints, jointpos[] (8 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_joints = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_joints * 8u > len - pos)
        return -1;
    {
        uint32_t keep = (n_joints <= D64_MAX_ROBOT_JOINTS) ? n_joints : D64_MAX_ROBOT_JOINTS;
        out->njoints = keep;
        for (uint32_t j = 0u; j < keep; ++j) {
            size_t jo = pos + (size_t)j * 8u;
            out->joints[j].jointnum = rd_s16_le(buf + jo + 0u);
            out->joints[j].p        = rd_s16_le(buf + jo + 2u);
            out->joints[j].b        = rd_s16_le(buf + jo + 4u);
            out->joints[j].h        = rd_s16_le(buf + jo + 6u);
        }
    }
    pos += (size_t)n_joints * 8u;

    /* 9. Weapons: n_weapons, d2_weapon_info[] (125 B each on v3) */
    if (pos + 4u > len) return -1;
    uint32_t n_weapons = rd_u32_le(buf + pos);
    pos += 4u;
    size_t wpn_stride = (ver >= 3u) ? 125u : 115u;
    if (n_weapons > D64_MAX_WEAPON_TYPES || (size_t)n_weapons * wpn_stride > len - pos)
        return -1;
    out->nweapons = n_weapons;
    for (uint32_t i = 0; i < n_weapons; ++i) {
        const uint8_t *p = buf + pos;
        d64_pig_weapon_t *w = &out->weapons[i];
        if (ver >= 3u) {
            w->render_type             = p[0u];
            w->model_num               = rd_s16_le(p + 2u);
            out->weapon_model_inner[i] = (int32_t)rd_s16_le(p + 4u);
            w->fire_count              = p[11u];
            w->ammo_usage              = p[14u];
            w->homing_flag             = p[21u];
            w->energy_usage            = rd_s32_le(p + 27u);
            w->fire_wait               = rd_s32_le(p + 31u);
            w->bitmap                  = rd_u16_le(p + 39u);
            for (int d = 0; d < 5; ++d) {
                w->strength[d] = rd_s32_le(p + 53u + (size_t)d * 4u);
                w->speed[d]    = rd_s32_le(p + 73u + (size_t)d * 4u);
            }
            w->lifetime      = rd_s32_le(p + 113u);
            w->damage_radius = rd_s32_le(p + 117u);
        } else {
            w->render_type             = p[0u];
            w->model_num               = (int16_t)(int8_t)p[1u];
            out->weapon_model_inner[i] = (int32_t)(int8_t)p[2u];
            w->fire_count              = p[13u];
            w->ammo_usage              = p[14u];
            w->homing_flag             = p[19u];
            w->energy_usage            = rd_s32_le(p + 23u);
            w->fire_wait               = rd_s32_le(p + 27u);
            w->bitmap                  = rd_u16_le(p + 31u);
            for (int d = 0; d < 5; ++d) {
                w->strength[d] = rd_s32_le(p + 45u + (size_t)d * 4u);
                w->speed[d]    = rd_s32_le(p + 65u + (size_t)d * 4u);
            }
            w->lifetime      = rd_s32_le(p + 105u);
            w->damage_radius = rd_s32_le(p + 109u);
        }
        pos += wpn_stride;
    }

    /* 10. Powerups: n_powerups, powerup_info[] (16 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_powerups = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_powerups > D64_MAX_POWERUP_TYPES || (size_t)n_powerups * 16u > len - pos)
        return -1;
    out->npowerups = n_powerups;
    for (uint32_t i = 0; i < n_powerups; ++i) {
        const uint8_t *p = buf + pos;
        out->powerups[i].vclip_num = rd_s32_le(p + 0u);
        out->powerups[i].hit_sound = rd_s32_le(p + 4u);
        out->powerups[i].size      = rd_s32_le(p + 8u);
        out->powerups[i].light     = rd_s32_le(p + 12u);
        pos += 16u;
    }

    /* 11. Polygon Models: n_models, polymodel_hdr[n_models] (734 B each),
     *     sequential model_data[0..n_models-1], dying_models[n_models], dead_models[n_models] */
    if (pos + 4u > len) return -1;
    uint32_t n_models = rd_u32_le(buf + pos);
    pos += 4u;
    if (n_models == 0u || n_models > D64_MAX_POF_MODELS || (size_t)n_models * 734u > len - pos)
        return -1;
    out->npofs = n_models;
    size_t hdr_base = pos;
    pos += (size_t)n_models * 734u;

    for (uint32_t i = 0; i < n_models; ++i) {
        const uint8_t *h = buf + hdr_base + (size_t)i * 734u;
        d64_pig_pof_t *p = &out->pofs[i];
        p->n_submodels     = rd_s32_le(h + 0u);
        p->model_data_size = rd_s32_le(h + 4u);
        if (p->model_data_size < 0 || (size_t)p->model_data_size > len - pos)
            return -1;
        p->data_off = pos;
        p->blob_ptr = buf + pos;
        pos += (size_t)p->model_data_size;
        for (int s = 0; s < 10; ++s) {
            p->submodel_ptrs[s] = rd_s32_le(h + 12u + (size_t)s * 4u);
            for (int k = 0; k < 3; ++k)
                p->submodel_offsets[s][k] = rd_s32_le(h + 52u + (size_t)s * 12u + (size_t)k * 4u);
            p->submodel_parents[s] = h[452u + (size_t)s];
        }
        p->rad           = rd_s32_le(h + 726u);
        p->n_textures    = h[730u];
        p->first_texture = rd_u16_le(h + 731u);
        p->simpler_model = h[733u];
    }

    if ((size_t)n_models * 8u > len - pos)
        return -1;
    pos += (size_t)n_models * 8u; /* dying_models[] + dead_models[] */

    /* 12. Gauges: n_gauges, gauges[], gauges_hires[] */
    if (pos + 4u > len) return -1;
    uint32_t n_gauges = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_gauges * 4u > len - pos)
        return -1;
    pos += (size_t)n_gauges * 4u;

    /* 13. ObjBitmaps: n_obj_bitmaps, uint16 obj_bitmaps[], int16 obj_bitmap_ptrs[] */
    if (pos + 4u > len) return -1;
    uint32_t n_obj_bm = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_obj_bm * 4u > len - pos)
        return -1;
    out->nobj_bitmaps = (n_obj_bm <= D64_MAX_OBJ_BITMAPS) ? n_obj_bm : D64_MAX_OBJ_BITMAPS;
    for (uint32_t i = 0; i < out->nobj_bitmaps; ++i)
        out->obj_bitmaps[i] = rd_u16_le(buf + pos + (size_t)i * 2u);
    pos += (size_t)n_obj_bm * 2u;
    for (uint32_t i = 0; i < out->nobj_bitmaps; ++i)
        out->obj_bitmap_ptrs[i] = rd_u16_le(buf + pos + (size_t)i * 2u);
    pos += (size_t)n_obj_bm * 2u;

    /* 14. Player Ship (132 B) */
    if (pos + 132u > len) return -1;
    out->player_ship_model = rd_s32_le(buf + pos);
    pos += 132u;

    /* 15. Cockpits: n_cockpits, uint16 cockpit_bitmaps[] */
    if (pos + 4u > len) return -1;
    uint32_t n_cockpits = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_cockpits * 2u > len - pos)
        return -1;
    pos += (size_t)n_cockpits * 2u;

    /* 16. First multi bitmap num (4 B) */
    if (pos + 4u > len) return -1;
    pos += 4u;

    /* 17. Reactors: n_reactors, d2_reactor[] (200 B each) */
    if (pos + 4u > len) return -1;
    uint32_t n_reactors = rd_u32_le(buf + pos);
    pos += 4u;
    if ((size_t)n_reactors * 200u > len - pos)
        return -1;
    out->nreactors = (n_reactors <= D64_MAX_REACTORS) ? n_reactors : D64_MAX_REACTORS;
    for (uint32_t i = 0; i < out->nreactors; ++i)
        out->reactor_models[i] = rd_s32_le(buf + pos + (size_t)i * 200u);
    pos += (size_t)n_reactors * 200u;
    if (out->nreactors > 0u)
        out->reactor_modelnum = out->reactor_models[0];

    /* 18. Marker model num (4 B) */
    if (pos + 4u <= len) {
        out->marker_modelnum = rd_s32_le(buf + pos);
        pos += 4u;
    }

    return 0;
}

int d64_pig_attach_ham_textures(d64_pig_t *pig, const d64_pig_tables_t *tbl)
{
    if (!pig || !tbl || tbl->ntmaps == 0u)
        return -1;
    uint16_t *t = (uint16_t *)malloc((size_t)tbl->ntmaps * sizeof(uint16_t));
    if (!t)
        return -1;
    memcpy(t, tbl->tmap_bm, (size_t)tbl->ntmaps * sizeof(uint16_t));
    free(pig->textures);
    pig->textures = t;
    pig->ntex     = tbl->ntmaps;
    return 0;
}

/* ============================================================================
 * 4b. Shareware D1 (desc14sw) bitmaps.bin & PSPO POF Parser
 * ============================================================================ */

static int sw_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int sw_ends_with_ci(const char *s, const char *suf)
{
    size_t sl = strlen(s), sufl = strlen(suf);
    if (sl < sufl)
        return 0;
    return ascii_eq_ci(s + sl - sufl, suf);
}

static int sw_find_abm_frames(const d64_pig_t *pig, const char *fname,
                              uint16_t *frames_out, int max_frames)
{
    if (!pig || !fname || !fname[0] || !frames_out || max_frames <= 0)
        return 0;
    char base[16];
    size_t k = 0;
    while (fname[k] && fname[k] != '.' && k < sizeof(base) - 1u) {
        base[k] = fname[k];
        k++;
    }
    base[k] = '\0';

    /* First pass: collect frames matching base name by frame index (dflags & 0x3f). */
    int nf = 0;
    for (int fidx = 0; fidx < max_frames; ++fidx) {
        int found = 0;
        for (uint32_t i = 0; i < pig->nbitmaps; ++i) {
            if (ascii_eq_ci(pig->bitmaps[i].name, base) &&
                (int)(pig->bitmaps[i].dflags & 0x3fu) == fidx) {
                frames_out[nf++] = (uint16_t)(i + 1u);
                found = 1;
                break;
            }
        }
        if (!found)
            break;
    }
    if (nf == 0) {
        uint16_t single = d64_pig_find_bitmap(pig, fname);
        if (single > 0u)
            frames_out[nf++] = single;
    }
    return nf;
}

static uint16_t sw_resolve_tex_tok(const d64_pig_t *pig, const d64_pig_tables_t *tbl, const char *tok)
{
    if (!tok || !tok[0])
        return 0u;
    if (tok[0] == '%') {
        long ec = strtol(tok + 1, NULL, 10);
        if (ec >= 0 && (uint32_t)ec < D64_PIG_MAX_EFFECTS && tbl->effects[ec].num_frames > 0)
            return tbl->effects[ec].frames[0];
        return 0u;
    }
    return d64_pig_find_bitmap(pig, tok);
}

typedef struct {
    uint32_t n_obj_bms;
    uint32_t n_obj_ptrs;
} sw_objbm_alloc_t;

static uint16_t sw_intern_obj_bm(d64_pig_tables_t *out, sw_objbm_alloc_t *alloc, uint16_t bm_id)
{
    for (uint32_t i = 0; i < alloc->n_obj_bms; ++i) {
        if (out->obj_bitmaps[i] == bm_id)
            return (uint16_t)i;
    }
    if (alloc->n_obj_bms >= D64_PIG_MAX_OBJBMS)
        return 0u;
    uint16_t idx = (uint16_t)alloc->n_obj_bms++;
    out->obj_bitmaps[idx] = bm_id;
    return idx;
}

static int32_t sw_load_pspo_pof(const d64_hog_t *hog, const d64_pig_t *pig,
                                d64_pig_tables_t *out, sw_objbm_alloc_t *alloc,
                                const char *pof_name,
                                const uint16_t *overrides, int n_overrides,
                                int32_t *out_n_guns, int32_t out_gun_pts[2][3])
{
    if (!hog || !pig || !out || !pof_name || !pof_name[0] || out->npofs >= D64_PIG_MAX_POFS)
        return -1;
    size_t plen = 0;
    const uint8_t *data = d64_hog_find(hog, pof_name, &plen);
    if (!data || plen < 6u || memcmp(data, "PSPO", 4) != 0)
        return -1;

    d64_pig_pof_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.n_submodels = 1;
    for (int s = 0; s < 10; ++s)
        tmp.submodel_parents[s] = 0xffu;

    uint16_t txtr_bms[32];
    int n_txtr = 0;
    int32_t gun_sub[2] = { 0, 0 };
    int32_t gun_local[2][3];
    memset(gun_local, 0, sizeof(gun_local));
    int32_t nguns = 0;

    size_t pos = 6u;
    while (pos + 8u <= plen) {
        const uint8_t *cid = data + pos;
        uint32_t clen = rd_u32_le(data + pos + 4u);
        pos += 8u;
        if (clen > plen - pos)
            break;
        const uint8_t *chunk = data + pos;

        if (memcmp(cid, "TXTR", 4) == 0 && clen >= 2u) {
            uint16_t nt = rd_u16_le(chunk);
            size_t tp = 2u;
            for (uint16_t ti = 0; ti < nt && tp < clen; ++ti) {
                const char *nm = (const char *)(chunk + tp);
                size_t rem = clen - tp;
                const uint8_t *nul = (const uint8_t *)memchr(chunk + tp, 0, rem);
                if (!nul)
                    break;
                if (n_txtr < 32)
                    txtr_bms[n_txtr++] = d64_pig_find_bitmap(pig, nm);
                tp = (size_t)(nul - chunk) + 1u;
            }
        } else if (memcmp(cid, "OHDR", 4) == 0 && clen >= 8u) {
            int32_t nsub = rd_s32_le(chunk + 0u);
            if (nsub < 1) nsub = 1;
            if (nsub > 10) nsub = 10;
            tmp.n_submodels = nsub;
            tmp.rad = rd_s32_le(chunk + 4u);
        } else if (memcmp(cid, "SOBJ", 4) == 0 && clen >= 48u) {
            int16_t subnum = rd_s16_le(chunk + 0u);
            int16_t parent = rd_s16_le(chunk + 2u);
            if (subnum >= 0 && subnum < 10) {
                tmp.submodel_parents[subnum]    = (parent < 0) ? 0xffu : (uint8_t)parent;
                tmp.submodel_offsets[subnum][0] = rd_s32_le(chunk + 28u);
                tmp.submodel_offsets[subnum][1] = rd_s32_le(chunk + 32u);
                tmp.submodel_offsets[subnum][2] = rd_s32_le(chunk + 36u);
                tmp.submodel_ptrs[subnum]       = rd_s32_le(chunk + 44u);
            }
        } else if (memcmp(cid, "GUNS", 4) == 0 && clen >= 4u) {
            int32_t ng = rd_s32_le(chunk + 0u);
            if (ng < 0) ng = 0;
            nguns = ng;
            for (int32_t g = 0; g < ng && 4u + (size_t)(g + 1) * 28u <= clen; ++g) {
                const uint8_t *gp = chunk + 4u + (size_t)g * 28u;
                int16_t gid  = rd_s16_le(gp + 0u);
                int16_t gsub = rd_s16_le(gp + 2u);
                if (gid >= 0 && gid < 2) {
                    gun_sub[gid]      = (gsub >= 0 && gsub < 10) ? gsub : 0;
                    gun_local[gid][0] = rd_s32_le(gp + 4u);
                    gun_local[gid][1] = rd_s32_le(gp + 8u);
                    gun_local[gid][2] = rd_s32_le(gp + 12u);
                }
            }
        } else if (memcmp(cid, "IDTA", 4) == 0 && clen > 0u) {
            tmp.blob_ptr        = chunk;
            tmp.model_data_size = (int32_t)clen;
            tmp.data_off        = 0u;
        }
        pos += clen;
    }

    if (!tmp.blob_ptr || tmp.model_data_size <= 0)
        return -1;

    /* Populate obj_bitmaps / obj_bitmap_ptrs for this POF (inline overrides win over TXTR). */
    int ntex = (n_overrides > n_txtr) ? n_overrides : n_txtr;
    if (ntex > 32) ntex = 32;
    if (ntex > 0 && alloc->n_obj_ptrs + (uint32_t)ntex <= D64_PIG_MAX_OBJBMS) {
        tmp.first_texture = (uint16_t)alloc->n_obj_ptrs;
        tmp.n_textures    = (uint8_t)ntex;
        for (int ti = 0; ti < ntex; ++ti) {
            uint16_t bm = 0u;
            if (ti < n_overrides && overrides[ti] > 0u)
                bm = overrides[ti];
            else if (ti < n_txtr && txtr_bms[ti] > 0u)
                bm = txtr_bms[ti];
            uint16_t slot = sw_intern_obj_bm(out, alloc, bm);
            out->obj_bitmap_ptrs[alloc->n_obj_ptrs++] = slot;
        }
    }

    if (out_n_guns)
        *out_n_guns = nguns;
    if (out_gun_pts) {
        for (int g = 0; g < 2; ++g) {
            int32_t gx = gun_local[g][0], gy = gun_local[g][1], gz = gun_local[g][2];
            uint8_t cur = (uint8_t)gun_sub[g];
            int guard = 0;
            while (cur < 10u && cur != 0xffu && guard++ < 10) {
                gx += tmp.submodel_offsets[cur][0];
                gy += tmp.submodel_offsets[cur][1];
                gz += tmp.submodel_offsets[cur][2];
                cur = tmp.submodel_parents[cur];
            }
            out_gun_pts[g][0] = gx;
            out_gun_pts[g][1] = gy;
            out_gun_pts[g][2] = gz;
        }
    }

    int32_t model_idx = (int32_t)out->npofs++;
    out->pofs[model_idx] = tmp;
    return model_idx;
}

static int sw_split_tokens(char *line, char **toks, int max_toks)
{
    int nt = 0;
    char *p = line;
    while (*p && nt < max_toks) {
        while (*p && sw_is_space(*p)) p++;
        if (!*p) break;
        toks[nt++] = p;
        int in_q = 0;
        while (*p && (in_q || !sw_is_space(*p))) {
            if (*p == '"') in_q = !in_q;
            p++;
        }
        if (*p) *p++ = '\0';
    }
    return nt;
}

static char *sw_clean_line(char *line, int *out_skip)
{
    char *semi = strchr(line, ';');
    if (semi) *semi = '\0';
    char *p = line;
    while (*p && sw_is_space(*p)) p++;
    *out_skip = 0;
    if (*p == '@') {
        *out_skip = 1;
        p++;
        while (*p && sw_is_space(*p)) p++;
    }
    size_t len = strlen(p);
    while (len > 0u && sw_is_space(p[len - 1u]))
        p[--len] = '\0';
    return p;
}

int d64_pig_parse_shareware_tables(const d64_hog_t *hog, d64_pig_t *pig, d64_pig_tables_t *out)
{
    if (!hog || !pig || !out)
        return -1;
    memset(out, 0, sizeof(*out));
    out->player_ship_model       = -1;
    out->reactor_modelnum        = -1;
    out->exit_modelnum           = -1;
    out->destroyed_exit_modelnum = -1;
    for (uint32_t i = 0; i < D64_PIG_MAX_EFFECTS; ++i) {
        out->effects[i].changing_wall_texture   = -1;
        out->effects[i].changing_object_texture = -1;
        out->effects[i].crit_clip               = -1;
        out->effects[i].dest_bm_num             = -1;
        out->effects[i].dest_vclip              = -1;
        out->effects[i].dest_eclip              = -1;
    }
    for (uint32_t i = 0; i < D64_PIG_MAX_WALL_ANIMS; ++i)
        out->wall_anims[i].num_frames = -1;
    for (uint32_t i = 0; i < D64_PIG_MAX_ROBOTS; ++i)
        out->robots[i].model_num = -1;
    for (uint32_t i = 0; i < D64_PIG_MAX_WEAPONS; ++i) {
        out->weapons[i].model_num  = -1;
        out->weapon_model_inner[i] = -1;
    }

    size_t raw_len = 0;
    const uint8_t *raw = d64_hog_find(hog, "bitmaps.bin", &raw_len);
    if (!raw || raw_len == 0u)
        return -1;

    char *txt = (char *)malloc(raw_len + 1u);
    if (!txt)
        return -1;
    d64_txb_decode(raw, raw_len, txt);

    /* Split lines into a pointer array so we can run two clean passes. */
    size_t max_lines = 2048u;
    char **lines = (char **)malloc(max_lines * sizeof(char *));
    if (!lines) {
        free(txt);
        return -1;
    }
    size_t nlines = 0;
    char *cur = txt;
    while (*cur && nlines < max_lines) {
        lines[nlines++] = cur;
        char *nl = strchr(cur, '\n');
        if (!nl) break;
        *nl = '\0';
        cur = nl + 1;
    }

    /* Allocate logical wall textures table (up to 800 entries). */
    free(pig->textures);
    pig->textures = (uint16_t *)calloc(800u, sizeof(uint16_t));
    if (!pig->textures) {
        free(lines);
        free(txt);
        return -1;
    }
    char (*tex_names)[24] = (char (*)[24])calloc(800u, 24u);
    if (!tex_names) {
        free(lines);
        free(txt);
        return -1;
    }

    uint32_t texture_count = 0u;

    /* --- PASS 1: $VCLIP, $TEXTURES, $EFFECTS/$ECLIP, $WALL_ANIMS/$WCLIP --- */
    {
        enum { SEC_NONE = 0, SEC_TEXTURES, SEC_VCLIP, SEC_ECLIP, SEC_WCLIP } sec = SEC_NONE;
        int    pending_clip = -1;
        int    pending_skip = 0;
        double pending_time = 1.0;
        int    pending_obj_eclip = 0;
        int    pending_tmap1 = 0;
        char   pending_dest_bm[24] = { 0 };
        int32_t pending_dest_vclip = -1;
        int32_t pending_dest_eclip = -1;
        int32_t pending_crit_clip = -1;
        uint32_t pending_ef_flags = 0u;
        double pending_dest_size = 0.0;
        int pending_hidden = 0;

        char buf[1024];
        char *toks[96];

        for (size_t li = 0; li < nlines; ++li) {
            size_t ll = strlen(lines[li]);
            if (ll >= sizeof(buf)) ll = sizeof(buf) - 1u;
            memcpy(buf, lines[li], ll);
            buf[ll] = '\0';

            int skip = 0;
            char *p = sw_clean_line(buf, &skip);
            if (!p[0] || p[0] == '!')
                continue;

            int nt = sw_split_tokens(p, toks, 96);
            if (nt <= 0)
                continue;

            if (toks[0][0] == '$') {
                if (ascii_eq_ci(toks[0], "$TEXTURES")) {
                    sec = SEC_TEXTURES;
                } else if (ascii_eq_ci(toks[0], "$VCLIP")) {
                    sec = SEC_VCLIP;
                    pending_clip = -1;
                    pending_skip = skip;
                    pending_time = 1.0;
                    for (int ti = 1; ti < nt; ++ti) {
                        char *eq = strchr(toks[ti], '=');
                        if (!eq) continue;
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "clip_num")) pending_clip = (int)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "time")) pending_time = strtod(eq, NULL);
                    }
                } else if (ascii_eq_ci(toks[0], "$ECLIP")) {
                    sec = SEC_ECLIP;
                    pending_clip = -1;
                    pending_skip = skip;
                    pending_time = 1.0;
                    pending_obj_eclip = 0;
                    pending_dest_bm[0] = '\0';
                    pending_dest_vclip = -1;
                    pending_dest_eclip = -1;
                    pending_crit_clip = -1;
                    pending_ef_flags = 0u;
                    pending_dest_size = 0.0;
                    for (int ti = 1; ti < nt; ++ti) {
                        char *eq = strchr(toks[ti], '=');
                        if (!eq) continue;
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "clip_num")) pending_clip = (int)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "time")) pending_time = strtod(eq, NULL);
                        else if (ascii_eq_ci(toks[ti], "obj_eclip")) pending_obj_eclip = (int)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "dest_bm")) {
                            size_t dl = strlen(eq);
                            if (dl >= sizeof(pending_dest_bm)) dl = sizeof(pending_dest_bm) - 1u;
                            memcpy(pending_dest_bm, eq, dl);
                            pending_dest_bm[dl] = '\0';
                        } else if (ascii_eq_ci(toks[ti], "dest_vclip")) pending_dest_vclip = (int32_t)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "dest_eclip")) pending_dest_eclip = (int32_t)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "crit_clip")) pending_crit_clip = (int32_t)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "crit_flag") && strtol(eq, NULL, 10) != 0) pending_ef_flags |= 1u;
                        else if (ascii_eq_ci(toks[ti], "dest_size")) pending_dest_size = strtod(eq, NULL);
                    }
                } else if (ascii_eq_ci(toks[0], "$WCLIP")) {
                    sec = SEC_WCLIP;
                    pending_clip = -1;
                    pending_skip = skip;
                    pending_time = 1.0;
                    pending_tmap1 = 0;
                    pending_hidden = 0;
                    for (int ti = 1; ti < nt; ++ti) {
                        char *eq = strchr(toks[ti], '=');
                        if (!eq) continue;
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "clip_num")) pending_clip = (int)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "time")) pending_time = strtod(eq, NULL);
                        else if (ascii_eq_ci(toks[ti], "tmap1_flag")) pending_tmap1 = (int)strtol(eq, NULL, 10);
                        else if (ascii_eq_ci(toks[ti], "hidden_flag") || ascii_eq_ci(toks[ti], "hidden"))
                            pending_hidden = (int)strtol(eq, NULL, 10);
                    }
                } else if (ascii_eq_ci(toks[0], "$EFFECTS") || ascii_eq_ci(toks[0], "$WALL_ANIMS")) {
                    sec = SEC_NONE;
                } else {
                    sec = SEC_NONE;
                }
                continue;
            }

            if (sec == SEC_TEXTURES) {
                if (texture_count < 800u) {
                    uint32_t tidx = texture_count++;
                    size_t nl = strlen(toks[0]);
                    if (nl >= 24u) nl = 23u;
                    memcpy(tex_names[tidx], toks[0], nl);
                    tex_names[tidx][nl] = '\0';
                    pig->textures[tidx] = skip ? 0u : d64_pig_find_bitmap(pig, toks[0]);
                }
            } else if (sec == SEC_VCLIP) {
                int eff_skip = skip || pending_skip;
                if (!eff_skip && pending_clip >= 0 && (uint32_t)pending_clip < D64_PIG_MAX_VCLIPS) {
                    d64_pig_vclip_t *vc = &out->vclips[pending_clip];
                    vc->play_time  = (int32_t)(pending_time * 65536.0 + 0.5);
                    vc->num_frames = sw_find_abm_frames(pig, toks[0], vc->frames, 30);
                }
                sec = SEC_NONE;
            } else if (sec == SEC_ECLIP) {
                int eff_skip = skip || pending_skip;
                if (pending_clip >= 0 && (uint32_t)pending_clip < D64_PIG_MAX_EFFECTS) {
                    if ((uint32_t)(pending_clip + 1) > out->neffects)
                        out->neffects = (uint32_t)(pending_clip + 1);
                    d64_pig_effect_t *ef = &out->effects[pending_clip];
                    if (!eff_skip) {
                        ef->play_time  = (int32_t)(pending_time * 65536.0 + 0.5);
                        ef->num_frames = sw_find_abm_frames(pig, toks[0], ef->frames, 30);
                        ef->crit_clip  = pending_crit_clip;
                        ef->flags     |= pending_ef_flags;
                    }
                    if (!pending_obj_eclip && texture_count < 800u) {
                        uint32_t cwt = texture_count++;
                        size_t nl = strlen(toks[0]);
                        if (nl >= 24u) nl = 23u;
                        memcpy(tex_names[cwt], toks[0], nl);
                        tex_names[cwt][nl] = '\0';
                        if (!eff_skip) {
                            pig->textures[cwt] = (ef->num_frames > 0) ? ef->frames[0] : 0u;
                            ef->changing_wall_texture = (int16_t)cwt;
                        }
                        if (pending_dest_bm[0]) {
                            int32_t dbm = -1;
                            for (uint32_t k = 0; k < texture_count; ++k) {
                                if (tex_names[k][0] && ascii_eq_ci(tex_names[k], pending_dest_bm)) {
                                    dbm = (int32_t)k;
                                    break;
                                }
                            }
                            if (dbm < 0 && texture_count < 800u) {
                                dbm = (int32_t)texture_count++;
                                size_t dl = strlen(pending_dest_bm);
                                if (dl >= 24u) dl = 23u;
                                memcpy(tex_names[dbm], pending_dest_bm, dl);
                                tex_names[dbm][dl] = '\0';
                                pig->textures[dbm] = eff_skip ? 0u : d64_pig_find_bitmap(pig, pending_dest_bm);
                            }
                            if (!eff_skip) {
                                ef->dest_bm_num = dbm;
                                ef->dest_vclip  = pending_dest_vclip;
                                ef->dest_eclip  = pending_dest_eclip;
                                ef->dest_size   = (int32_t)(pending_dest_size * 65536.0 + 0.5);
                            }
                        }
                    }
                }
                sec = SEC_NONE;
            } else if (sec == SEC_WCLIP) {
                int eff_skip = skip || pending_skip;
                if (pending_clip >= 0 && (uint32_t)pending_clip < D64_PIG_MAX_WALL_ANIMS) {
                    if ((uint32_t)(pending_clip + 1) > out->nwall_anims)
                        out->nwall_anims = (uint32_t)(pending_clip + 1);
                    d64_pig_wall_anim_t *wa = &out->wall_anims[pending_clip];
                    if (!eff_skip) {
                        uint16_t frms[20];
                        int nf = sw_find_abm_frames(pig, toks[0], frms, 20);
                        wa->play_time  = (int32_t)(pending_time * 65536.0 + 0.5);
                        wa->num_frames = (int16_t)nf;
                        wa->flags      = (int16_t)((pending_tmap1 ? D64_PIG_WCF_TMAP1 : 0) |
                                                   (pending_hidden ? D64_PIG_WCF_HIDDEN : 0));
                        for (int k = 0; k < nf; ++k) {
                            if (texture_count < 800u) {
                                uint32_t ti = texture_count++;
                                pig->textures[ti] = frms[k];
                                wa->frames[k] = (int16_t)ti;
                            } else {
                                wa->frames[k] = -1;
                            }
                        }
                    } else {
                        wa->num_frames = -1;
                    }
                }
                sec = SEC_NONE;
            }
        }
    }
    pig->ntex = texture_count;
    free(tex_names);

    /* --- PASS 2: $ROBOT, $ROBOT_AI, $OBJECT, $PLAYER_SHIP, $WEAPON, $POWERUP --- */
    {
        sw_objbm_alloc_t obj_alloc;
        memset(&obj_alloc, 0, sizeof(obj_alloc));
        char buf[1024];
        char *toks[96];

        for (size_t li = 0; li < nlines; ++li) {
            size_t ll = strlen(lines[li]);
            if (ll >= sizeof(buf)) ll = sizeof(buf) - 1u;
            memcpy(buf, lines[li], ll);
            buf[ll] = '\0';

            int skip = 0;
            char *p = sw_clean_line(buf, &skip);
            if (!p[0] || p[0] != '$')
                continue;

            int nt = sw_split_tokens(p, toks, 96);
            if (nt <= 0)
                continue;

            if (ascii_eq_ci(toks[0], "$ROBOT")) {
                if (out->nrobots >= D64_PIG_MAX_ROBOTS)
                    continue;
                d64_pig_robot_t *rb = &out->robots[out->nrobots++];
                rb->model_num     = -1;
                rb->n_guns        = 1;
                rb->contains_type = 7; /* default OBJ_POWERUP */
                rb->mass          = 4 << 16;
                rb->strength      = 50 << 16;

                const char *pof_file = (nt >= 2) ? toks[1] : NULL;
                uint16_t overrides[32];
                int n_over = 0;
                int past_simple = 0;

                for (int ti = 2; ti < nt; ++ti) {
                    char *eq = strchr(toks[ti], '=');
                    if (eq) {
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "simple_model")) {
                            past_simple = 1;
                        } else if (ascii_eq_ci(toks[ti], "score_value")) {
                            rb->score_value = (int32_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "mass")) {
                            rb->mass = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "drag")) {
                            rb->drag = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "strength")) {
                            rb->strength = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "lighting")) {
                            rb->lighting = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "weapon_type")) {
                            rb->weapon_type = (int8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "contains_id")) {
                            rb->contains_id = (int8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "contains_count")) {
                            rb->contains_count = (int8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "contains_prob")) {
                            rb->contains_prob = (int8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "contains_type")) {
                            long ct = strtol(eq, NULL, 10);
                            rb->contains_type = (ct == 1) ? 2 : (ct == 0 ? 7 : (int8_t)ct);
                        } else if (ascii_eq_ci(toks[ti], "cloak_type")) {
                            rb->cloak_type = (uint8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "attack_type")) {
                            rb->attack_type = (uint8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "boss") || ascii_eq_ci(toks[ti], "boss_flag")) {
                            rb->boss_flag = (uint8_t)strtol(eq, NULL, 10);
                        }
                    } else if (!past_simple &&
                               (toks[ti][0] == '%' || sw_ends_with_ci(toks[ti], ".bbm") ||
                                sw_ends_with_ci(toks[ti], ".abm"))) {
                        if (n_over < 32)
                            overrides[n_over++] = sw_resolve_tex_tok(pig, out, toks[ti]);
                    }
                }

                if (!skip && pof_file) {
                    int32_t ng = 0;
                    int32_t gpts[2][3];
                    int32_t m = sw_load_pspo_pof(hog, pig, out, &obj_alloc, pof_file,
                                                 overrides, n_over, &ng, gpts);
                    if (m >= 0) {
                        rb->model_num = m;
                        rb->n_guns    = (ng > 0) ? ng : 1;
                        memcpy(rb->gun_points, gpts, sizeof(gpts));
                    }
                }
            } else if (ascii_eq_ci(toks[0], "$ROBOT_AI")) {
                if (nt >= 47) {
                    long idx = strtol(toks[1], NULL, 10);
                    if (idx >= 0 && (uint32_t)idx < D64_PIG_MAX_ROBOTS) {
                        d64_pig_robot_t *rb = &out->robots[idx];
                        const double PI = 3.14159265358979323846;
                        for (int d = 0; d < 5; ++d) {
                            double deg = strtod(toks[2 + d], NULL);
                            rb->fov[d]         = (int32_t)(cos(deg * PI / 180.0) * 65536.0);
                            rb->firing_wait[d] = (int32_t)(strtod(toks[7 + d], NULL) * 65536.0);
                            rb->rapidfire[d]   = (int8_t)strtol(toks[12 + d], NULL, 10);
                            rb->max_speed[d]   = (int32_t)(strtod(toks[32 + d], NULL) * 65536.0);
                            rb->circle_dist[d] = (int32_t)(strtod(toks[37 + d], NULL) * 65536.0);
                            rb->evade[d]       = (int8_t)strtol(toks[42 + d], NULL, 10);
                        }
                    }
                }
            } else if (ascii_eq_ci(toks[0], "$OBJECT") && !skip) {
                const char *pof_file = (nt >= 2) ? toks[1] : NULL;
                const char *obj_type = NULL;
                const char *dead_pof = NULL;
                uint16_t main_ov[32], dead_ov[32];
                int n_main = 0, n_dead = 0;
                int past_dead = 0;
                for (int ti = 2; ti < nt; ++ti) {
                    char *eq = strchr(toks[ti], '=');
                    if (eq) {
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "type")) obj_type = eq;
                        else if (ascii_eq_ci(toks[ti], "dead_pof")) {
                            dead_pof = eq;
                            past_dead = 1;
                        }
                    } else if (toks[ti][0] == '%' || sw_ends_with_ci(toks[ti], ".bbm") ||
                               sw_ends_with_ci(toks[ti], ".abm")) {
                        uint16_t bm = sw_resolve_tex_tok(pig, out, toks[ti]);
                        if (!past_dead) {
                            if (n_main < 32) main_ov[n_main++] = bm;
                        } else {
                            if (n_dead < 32) dead_ov[n_dead++] = bm;
                        }
                    }
                }
                if (obj_type && pof_file) {
                    if (ascii_eq_ci(obj_type, "controlcen")) {
                        out->reactor_modelnum = sw_load_pspo_pof(hog, pig, out, &obj_alloc,
                                                                 pof_file, main_ov, n_main, NULL, NULL);
                    } else if (ascii_eq_ci(obj_type, "exit")) {
                        out->exit_modelnum = sw_load_pspo_pof(hog, pig, out, &obj_alloc,
                                                              pof_file, main_ov, n_main, NULL, NULL);
                        if (dead_pof) {
                            out->destroyed_exit_modelnum = sw_load_pspo_pof(hog, pig, out, &obj_alloc,
                                                                            dead_pof, dead_ov, n_dead, NULL, NULL);
                        }
                    }
                }
            } else if (ascii_eq_ci(toks[0], "$PLAYER_SHIP") && !skip) {
                const char *model_file = NULL;
                uint16_t ov[32];
                int n_ov = 0;
                int past_simple = 0;
                for (int ti = 1; ti < nt; ++ti) {
                    char *eq = strchr(toks[ti], '=');
                    if (eq) {
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "model")) model_file = eq;
                        else if (ascii_eq_ci(toks[ti], "simple_model") || ascii_eq_ci(toks[ti], "dying_pof"))
                            past_simple = 1;
                    } else if (!past_simple &&
                               (toks[ti][0] == '%' || sw_ends_with_ci(toks[ti], ".bbm") ||
                                sw_ends_with_ci(toks[ti], ".abm"))) {
                        if (n_ov < 32)
                            ov[n_ov++] = sw_resolve_tex_tok(pig, out, toks[ti]);
                    }
                }
                if (model_file) {
                    int32_t m = sw_load_pspo_pof(hog, pig, out, &obj_alloc, model_file, ov, n_ov, NULL, NULL);
                    if (m < 0)
                        m = sw_load_pspo_pof(hog, pig, out, &obj_alloc, "pship1s.pof", ov, n_ov, NULL, NULL);
                    out->player_ship_model = m;
                }
            } else if (ascii_eq_ci(toks[0], "$WEAPON") || ascii_eq_ci(toks[0], "$WEAPON_UNUSED")) {
                if (out->nweapons >= D64_PIG_MAX_WEAPONS)
                    continue;
                uint32_t wi = out->nweapons++;
                d64_pig_weapon_t *w = &out->weapons[wi];
                w->model_num  = -1;
                w->fire_count = 1u;
                if (skip)
                    continue;

                const char *wpof = NULL;
                const char *wpof_in = NULL;
                const char *blob_bmp = NULL;
                int has_vclip = 0;
                uint16_t ov[32];
                int n_ov = 0;
                int past_simple = 0;

                for (int ti = 1; ti < nt; ++ti) {
                    char *eq = strchr(toks[ti], '=');
                    if (eq) {
                        *eq++ = '\0';
                        if (ascii_eq_ci(toks[ti], "simple_model")) {
                            past_simple = 1;
                        } else if (ascii_eq_ci(toks[ti], "weapon_pof")) {
                            wpof = eq;
                        } else if (ascii_eq_ci(toks[ti], "weapon_pof_inner")) {
                            wpof_in = eq;
                        } else if (ascii_eq_ci(toks[ti], "blob_bmp")) {
                            blob_bmp = eq;
                        } else if (ascii_eq_ci(toks[ti], "weapon_vclip")) {
                            has_vclip = 1;
                        } else if (ascii_eq_ci(toks[ti], "strength")) {
                            w->strength[0] = (int32_t)(strtod(eq, NULL) * 65536.0);
                            for (int d = 1; d < 5 && ti + 1 < nt && !strchr(toks[ti + 1], '='); ++d) {
                                ti++;
                                w->strength[d] = (int32_t)(strtod(toks[ti], NULL) * 65536.0);
                            }
                        } else if (ascii_eq_ci(toks[ti], "speed")) {
                            w->speed[0] = (int32_t)(strtod(eq, NULL) * 65536.0);
                            for (int d = 1; d < 5 && ti + 1 < nt && !strchr(toks[ti + 1], '='); ++d) {
                                ti++;
                                w->speed[d] = (int32_t)(strtod(toks[ti], NULL) * 65536.0);
                            }
                        } else if (ascii_eq_ci(toks[ti], "energy_usage")) {
                            w->energy_usage = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "fire_wait")) {
                            w->fire_wait = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "lifetime")) {
                            w->lifetime = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "damage_radius")) {
                            w->damage_radius = (int32_t)(strtod(eq, NULL) * 65536.0);
                        } else if (ascii_eq_ci(toks[ti], "homing") || ascii_eq_ci(toks[ti], "homing_flag")) {
                            w->homing_flag = (uint8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "fire_count")) {
                            w->fire_count = (uint8_t)strtol(eq, NULL, 10);
                        } else if (ascii_eq_ci(toks[ti], "ammo_usage")) {
                            w->ammo_usage = (uint8_t)(strtod(eq, NULL) + 0.5);
                        }
                    } else if (!past_simple &&
                               (toks[ti][0] == '%' || sw_ends_with_ci(toks[ti], ".bbm") ||
                                sw_ends_with_ci(toks[ti], ".abm"))) {
                        if (n_ov < 32)
                            ov[n_ov++] = sw_resolve_tex_tok(pig, out, toks[ti]);
                    }
                }

                if (wpof) w->render_type = 2u;
                else if (has_vclip) w->render_type = 3u;
                else if (blob_bmp) w->render_type = 1u;

                if (!skip) {
                    if (blob_bmp)
                        w->bitmap = d64_pig_find_bitmap(pig, blob_bmp);
                    if (wpof) {
                        int32_t m = sw_load_pspo_pof(hog, pig, out, &obj_alloc, wpof, ov, n_ov, NULL, NULL);
                        if (m >= 0) w->model_num = (int16_t)m;
                    }
                    if (wpof_in) {
                        int32_t mi = sw_load_pspo_pof(hog, pig, out, &obj_alloc, wpof_in, NULL, 0, NULL, NULL);
                        if (mi >= 0) out->weapon_model_inner[wi] = mi;
                    }
                }
            } else if (ascii_eq_ci(toks[0], "$POWERUP") || ascii_eq_ci(toks[0], "$POWERUP_UNUSED")) {
                if (out->npowerups >= D64_PIG_MAX_POWERUPS)
                    continue;
                d64_pig_powerup_t *pw = &out->powerups[out->npowerups++];
                pw->vclip_num = -1;
                pw->hit_sound = -1;
                for (int ti = 1; ti < nt; ++ti) {
                    char *eq = strchr(toks[ti], '=');
                    if (!eq) continue;
                    *eq++ = '\0';
                    if (ascii_eq_ci(toks[ti], "vclip_num")) pw->vclip_num = (int32_t)strtol(eq, NULL, 10);
                    else if (ascii_eq_ci(toks[ti], "hit_sound")) pw->hit_sound = (int32_t)strtol(eq, NULL, 10);
                    else if (ascii_eq_ci(toks[ti], "size")) pw->size = (int32_t)(strtod(eq, NULL) * 65536.0);
                    else if (ascii_eq_ci(toks[ti], "light")) pw->light = (int32_t)(strtod(eq, NULL) * 65536.0);
                }
            }
        }
    }

    free(lines);
    free(txt);
    return 0;
}

/* ============================================================================
 * 5. RDL v1 & RL2 v2..8 Compiled Mine Parser & Synthetic Corridor Generator
 * ============================================================================ */

static int parse_mine_stream(const uint8_t *buf, size_t pos, size_t limit,
                             int32_t version, int bitmasked, d64_rdl_mine_t *out)
{
    if (pos + 1u > limit)
        return -1;
    pos += 1u; /* compiled_version (ignored) */

    uint32_t nverts = 0;
    uint32_t nsegs = 0;
    if (bitmasked) {
        if (pos + 4u > limit)
            return -1;
        nverts = rd_u16_le(buf + pos);
        nsegs  = rd_u16_le(buf + pos + 2u);
        pos += 4u;
    } else {
        if (pos + 8u > limit)
            return -1;
        nverts = rd_u32_le(buf + pos);
        nsegs  = rd_u32_le(buf + pos + 4u);
        pos += 8u;
    }

    if (nverts == 0u || nverts > D64_RDL_MAX_VERTS || nsegs == 0u || nsegs > D64_RDL_MAX_SEGS)
        return -1;
    if ((size_t)nverts * 12u > limit - pos)
        return -1;

    out->nverts = (uint16_t)nverts;
    out->nsegs  = (uint16_t)nsegs;

    for (uint32_t vi = 0; vi < nverts; ++vi) {
        out->verts[vi].x = rd_s32_le(buf + pos + 0u);
        out->verts[vi].y = rd_s32_le(buf + pos + 4u);
        out->verts[vi].z = rd_s32_le(buf + pos + 8u);
        pos += 12u;
    }

    for (uint32_t si = 0; si < nsegs; ++si) {
        d64_rdl_seg_t *seg = &out->segs[si];
        uint8_t cmask = 0x7fu;
        if (bitmasked) {
            if (pos + 1u > limit)
                return -1;
            cmask = buf[pos++];
        }

        seg->special      = 0u;
        seg->matcen       = 0xffu;
        seg->value        = 0;
        seg->static_light = 0;

        if (version == 5) {
            /* D2 shareware v5 order: optional special, verts[8], children, static_light */
            if (cmask & 0x40u) {
                if (pos + 4u > limit)
                    return -1;
                seg->special = buf[pos + 0u];
                seg->matcen  = buf[pos + 1u];
                seg->value   = rd_s16_le(buf + pos + 2u);
                pos += 4u;
            }
            if (pos + 16u > limit)
                return -1;
            for (int k = 0; k < 8; ++k) {
                uint16_t vidx = rd_u16_le(buf + pos);
                pos += 2u;
                if (vidx >= nverts)
                    return -1;
                seg->verts[k] = vidx;
            }
            for (int side = 0; side < 6; ++side) {
                if (cmask & (1u << side)) {
                    if (pos + 2u > limit)
                        return -1;
                    uint16_t ch = rd_u16_le(buf + pos);
                    pos += 2u;
                    if (ch >= nsegs && ch != D64_RDL_CHILD_NONE && ch != D64_RDL_CHILD_EXIT)
                        return -1;
                    seg->children[side] = ch;
                } else {
                    seg->children[side] = D64_RDL_CHILD_NONE;
                }
            }
            if (pos + 2u > limit)
                return -1;
            seg->static_light = rd_s16_le(buf + pos);
            pos += 2u;
        } else {
            for (int side = 0; side < 6; ++side) {
                if (cmask & (1u << side)) {
                    if (pos + 2u > limit)
                        return -1;
                    uint16_t ch = rd_u16_le(buf + pos);
                    pos += 2u;
                    if (ch >= nsegs && ch != D64_RDL_CHILD_NONE && ch != D64_RDL_CHILD_EXIT)
                        return -1;
                    seg->children[side] = ch;
                } else {
                    seg->children[side] = D64_RDL_CHILD_NONE;
                }
            }

            if (pos + 16u > limit)
                return -1;
            for (int k = 0; k < 8; ++k) {
                uint16_t vidx = rd_u16_le(buf + pos);
                pos += 2u;
                if (vidx >= nverts)
                    return -1;
                seg->verts[k] = vidx;
            }

            if (version <= 1) {
                if (cmask & 0x40u) {
                    if (pos + 4u > limit)
                        return -1;
                    seg->special = buf[pos + 0u];
                    seg->matcen  = buf[pos + 1u];
                    seg->value   = rd_s16_le(buf + pos + 2u);
                    pos += 4u;
                }
            }

            if (version <= 5) {
                if (pos + 2u > limit)
                    return -1;
                seg->static_light = rd_s16_le(buf + pos);
                pos += 2u;
            }
        }

        uint8_t wmask = 0x3fu;
        if (bitmasked) {
            if (pos + 1u > limit)
                return -1;
            wmask = buf[pos++];
        }

        for (int side = 0; side < 6; ++side) {
            if (wmask & (1u << side)) {
                if (pos + 1u > limit)
                    return -1;
                seg->sides[side].wall_num = buf[pos++];
            } else {
                seg->sides[side].wall_num = D64_RDL_WALL_NONE;
            }
        }

        for (int side = 0; side < 6; ++side) {
            d64_rdl_side_t *sd = &seg->sides[side];
            sd->has_tex = 0u;
            sd->tmap1   = 0u;
            sd->tmap2   = 0u;
            if (seg->children[side] == D64_RDL_CHILD_NONE || sd->wall_num != D64_RDL_WALL_NONE) {
                sd->has_tex = 1u;
                if (pos + 2u > limit)
                    return -1;
                uint16_t t1 = rd_u16_le(buf + pos);
                pos += 2u;
                if (bitmasked) {
                    sd->tmap1 = (uint16_t)(t1 & 0x7fffu);
                    if (t1 & 0x8000u) {
                        if (pos + 2u > limit)
                            return -1;
                        sd->tmap2 = rd_u16_le(buf + pos);
                        pos += 2u;
                    }
                } else {
                    sd->tmap1 = t1;
                    if (pos + 2u > limit)
                        return -1;
                    sd->tmap2 = rd_u16_le(buf + pos);
                    pos += 2u;
                }
                if (pos + 24u > limit)
                    return -1;
                for (int c = 0; c < 4; ++c) {
                    sd->uvls[c].u     = rd_s16_le(buf + pos + 0u);
                    sd->uvls[c].v     = rd_s16_le(buf + pos + 2u);
                    sd->uvls[c].light = rd_u16_le(buf + pos + 4u);
                    pos += 6u;
                }
            }
        }
    }

    /* RL2 segment2 tail (nsegs * 8 bytes) on v6+ (or v2..4 when present before limit). */
    if (version >= 2 && version != 5) {
        if (pos + (size_t)nsegs * 8u <= limit) {
            for (uint32_t si = 0; si < nsegs; ++si) {
                d64_rdl_seg_t *seg = &out->segs[si];
                seg->special      = buf[pos + 0u];
                seg->matcen       = buf[pos + 1u];
                if (version >= 6)
                    seg->static_light = (int16_t)(rd_s32_le(buf + pos + 4u) >> 4);
                pos += 8u;
            }
        } else if (version >= 6) {
            return -1;
        }
    }

    return 0;
}

int d64_rdl_parse_mine(const uint8_t *buf, size_t len, d64_rdl_mine_t *out)
{
    if (!buf || len < 16u || !out)
        return -1;
    if (memcmp(buf, "PLVL", 4) != 0 && memcmp(buf, "LVLP", 4) != 0)
        return -1;

    int32_t  version  = rd_s32_le(buf + 4u);
    uint32_t mine_off = rd_u32_le(buf + 8u);
    uint32_t game_off = rd_u32_le(buf + 12u);
    if (mine_off >= len)
        return -1;

    char    pal_name[32];
    int32_t r_countdown = 30;
    int32_t r_strength  = -1;
    pal_name[0] = '\0';

    /* Parse RL2 extended container header between +16 and minedata_offset. */
    if (version >= 2) {
        size_t hpos = 16u;
        size_t hend = (size_t)mine_off;
        if (version < 5 && hpos + 4u <= hend)
            hpos += 4u; /* hostagetext_offset */
        if (version >= 8 && hpos + 7u <= hend)
            hpos += 7u; /* 7 dummy bytes */
        if (hpos < hend) {
            size_t pi = 0u;
            while (hpos < hend) {
                uint8_t c = buf[hpos++];
                if (c == '\n' || c == '\0')
                    break;
                if (c != '\r' && pi + 1u < sizeof(pal_name))
                    pal_name[pi++] = (char)c;
            }
            while (pi > 0u && (pal_name[pi - 1u] == ' ' || pal_name[pi - 1u] == '\t'))
                pi--;
            pal_name[pi] = '\0';
        }
        if (version >= 3 && hpos + 4u <= hend) {
            r_countdown = rd_s32_le(buf + hpos);
            hpos += 4u;
        }
        if (version >= 4 && hpos + 4u <= hend) {
            r_strength = rd_s32_le(buf + hpos);
            hpos += 4u;
        }
    }

    size_t limit = (game_off > mine_off && game_off <= len) ? (size_t)game_off : len;

    memset(out, 0, sizeof(*out));
    out->version           = version;
    memcpy(out->palette_name, pal_name, sizeof(pal_name));
    out->reactor_countdown = r_countdown;
    out->reactor_strength  = r_strength;

    /* Try compact bitmasked first; fall back to legacy unmasked on D1 v1.0. */
    if (parse_mine_stream(buf, (size_t)mine_off, limit, version, 1, out) == 0)
        return 0;
    if (version <= 1) {
        memset(out, 0, sizeof(*out));
        out->version           = version;
        out->reactor_countdown = r_countdown;
        out->reactor_strength  = r_strength;
        return parse_mine_stream(buf, (size_t)mine_off, limit, version, 0, out);
    }
    return -1;
}

int d64_rdl_make_synth_corridor_plvl(uint8_t *out_buf, size_t out_cap, size_t *out_len,
                                     int16_t half_width, int16_t spacing, uint16_t nsegs)
{
    if (!out_buf || !out_len || nsegs == 0u || nsegs > D64_RDL_MAX_SEGS)
        return -1;
    uint16_t nverts = (uint16_t)((nsegs + 1u) * 4u);
    if (nverts > D64_RDL_MAX_VERTS)
        return -1;

    size_t pos = 0;
    if (out_cap < 16u + 5u + (size_t)nverts * 12u)
        return -1;

    /* 16-byte PLVL container header */
    memcpy(out_buf + 0, "PLVL", 4);
    wr_s32_le(out_buf + 4, 1);    /* version 1 */
    wr_u32_le(out_buf + 8, 16u);  /* minedata_offset */
    wr_u32_le(out_buf + 12, 0u);  /* gamedata_offset (none) */
    pos = 16u;

    /* Compiled mine stream (compact bitmasked v1) */
    out_buf[pos++] = 0u; /* compiled_version */
    wr_u16_le(out_buf + pos, nverts); pos += 2u;
    wr_u16_le(out_buf + pos, nsegs);  pos += 2u;

    /* Vertex rings along +Z:
     *   ring r corners: 0=(+hw,+hw,z), 1=(+hw,-hw,z), 2=(-hw,-hw,z), 3=(-hw,+hw,z)
     * Matches canonical 6-side table:
     *   side 4 Back  = {4,5,6,7} (+Z neighbor)
     *   side 5 Front = {3,2,1,0} (-Z neighbor) */
    int32_t hw_f = (int32_t)half_width << 16;
    for (uint16_t r = 0; r <= nsegs; ++r) {
        int32_t z_f = (int32_t)((int32_t)r * (int32_t)spacing) << 16;
        int32_t ring[4][3] = {
            {  hw_f,  hw_f, z_f },
            {  hw_f, -hw_f, z_f },
            { -hw_f, -hw_f, z_f },
            { -hw_f,  hw_f, z_f }
        };
        for (int c = 0; c < 4; ++c) {
            wr_s32_le(out_buf + pos + 0u, ring[c][0]);
            wr_s32_le(out_buf + pos + 4u, ring[c][1]);
            wr_s32_le(out_buf + pos + 8u, ring[c][2]);
            pos += 12u;
        }
    }

    static const int16_t k_uv[4][2] = {
        { 0, 0 }, { 2048, 0 }, { 2048, 2048 }, { 0, 2048 }
    };

    for (uint16_t s = 0; s < nsegs; ++s) {
        if (pos + 256u > out_cap)
            return -1;

        uint8_t cmask = 0u;
        if (s + 1u < nsegs) cmask |= (1u << 4); /* Back (+Z) */
        if (s > 0u)         cmask |= (1u << 5); /* Front (-Z) */
        out_buf[pos++] = cmask;

        if (cmask & (1u << 4)) { wr_u16_le(out_buf + pos, (uint16_t)(s + 1u)); pos += 2u; }
        if (cmask & (1u << 5)) { wr_u16_le(out_buf + pos, (uint16_t)(s - 1u)); pos += 2u; }

        /* 8 cube corner vertices */
        for (uint16_t k = 0; k < 4u; ++k) {
            wr_u16_le(out_buf + pos, (uint16_t)(s * 4u + k));
            pos += 2u;
        }
        for (uint16_t k = 0; k < 4u; ++k) {
            wr_u16_le(out_buf + pos, (uint16_t)((s + 1u) * 4u + k));
            pos += 2u;
        }

        /* static_light */
        wr_s16_le(out_buf + pos, 24576);
        pos += 2u;

        /* wall_mask = 0 (no doors/walls in synth corridor) */
        out_buf[pos++] = 0u;

        /* Textures + UVLs for solid sides */
        for (int side = 0; side < 6; ++side) {
            if (cmask & (1u << side))
                continue;
            uint16_t tmap1 = (uint16_t)((s + (uint16_t)side) & 3u);
            wr_u16_le(out_buf + pos, tmap1);
            pos += 2u;
            for (int c = 0; c < 4; ++c) {
                wr_s16_le(out_buf + pos + 0u, k_uv[c][0]);
                wr_s16_le(out_buf + pos + 2u, k_uv[c][1]);
                wr_u16_le(out_buf + pos + 4u, 28672u);
                pos += 6u;
            }
        }
    }

    *out_len = pos;
    return 0;
}

/* ============================================================================
 * 6. RDL Game-Data Section Parser
 * ============================================================================ */

static int movement_payload_size(uint8_t mt)
{
    switch (mt) {
    case 0: return 0;
    case 1: return 64; /* physics */
    case 3: return 12; /* spinning */
    default: return -1;
    }
}

static int control_payload_size(uint8_t ct, uint16_t version)
{
    switch (ct) {
    case 0: case 4: case 5: case 6:
    case 10: case 11: case 12: case 15: case 16:
        return 0;
    case 1:  return (version <= 25u) ? 24 : 20; /* AI */
    case 2:  return 10; /* explosion */
    case 9:  return 8;  /* weapon */
    case 13: return (version >= 25u) ? 4 : 0;   /* powerup */
    case 14: return 4;  /* light */
    default: return -1;
    }
}

static int render_payload_size(uint8_t rt)
{
    switch (rt) {
    case 0: case 3:
        return 0;
    case 1: case 6:
        return 72; /* polyobj / morph */
    case 2: case 4: case 5: case 7:
        return 9;  /* vclip / hostage / powerup */
    default:
        return -1;
    }
}

int d64_rdl_parse_game(const uint8_t *buf, size_t len, d64_rdl_game_t *out)
{
    if (!buf || len < 16u || !out)
        return -1;
    memset(out, 0, sizeof(*out));

    if (memcmp(buf, "PLVL", 4) != 0 && memcmp(buf, "LVLP", 4) != 0)
        return -1;

    uint32_t goff = rd_u32_le(buf + 12u);
    if (goff == 0u || goff + 119u > len)
        return -1;

    uint16_t sig = rd_u16_le(buf + goff + 0u);
    uint16_t ver = rd_u16_le(buf + goff + 2u);
    if (sig != 0x6705u || ver < 22u)
        return -1;
    out->version = ver;

    /* Directory triplets (int32 offset, uint32 count, uint32 entry_size) */
    int32_t  obj_off   = rd_s32_le(buf + goff + 35u);
    uint32_t obj_cnt   = rd_u32_le(buf + goff + 39u);

    int32_t  wall_off  = rd_s32_le(buf + goff + 47u);
    uint32_t wall_cnt  = rd_u32_le(buf + goff + 51u);
    uint32_t wall_sz   = rd_u32_le(buf + goff + 55u);

    int32_t  trig_off  = rd_s32_le(buf + goff + 71u);
    uint32_t trig_cnt  = rd_u32_le(buf + goff + 75u);
    uint32_t trig_sz   = rd_u32_le(buf + goff + 79u);

    int32_t  rctrl_off = rd_s32_le(buf + goff + 95u);
    uint32_t rctrl_cnt = rd_u32_le(buf + goff + 99u);

    int32_t  mc_off    = rd_s32_le(buf + goff + 107u);
    uint32_t mc_cnt    = rd_u32_le(buf + goff + 111u);
    uint32_t mc_sz     = rd_u32_le(buf + goff + 115u);

    /* 1. Objects (variable-length stream) */
    if (obj_off > 0 && (size_t)obj_off < len && obj_cnt > 0u) {
        size_t pos = (size_t)obj_off;
        uint32_t max_obj = (obj_cnt > D64_RDL_MAX_OBJECTS) ? D64_RDL_MAX_OBJECTS : obj_cnt;
        for (uint32_t i = 0; i < max_obj; ++i) {
            if (pos + 79u > len)
                break;
            const uint8_t *p = buf + pos;
            d64_rdl_object_t *o = &out->objects[out->nobjects];
            o->type          = p[0];
            o->id            = p[1];
            o->control_type  = p[2];
            o->movement_type = p[3];
            o->render_type   = p[4];
            o->flags         = p[5];
            o->segnum        = rd_u16_le(p + 6u);
            for (int k = 0; k < 3; ++k)
                o->pos[k] = rd_s32_le(p + 8u + (size_t)k * 4u);
            for (int k = 0; k < 9; ++k)
                o->orient[k] = rd_s32_le(p + 20u + (size_t)k * 4u);
            o->contains_type  = p[76];
            o->contains_id    = p[77];
            o->contains_count = p[78];
            o->ai_behavior    = 0u;
            pos += 79u;

            int msz = movement_payload_size(o->movement_type);
            int csz = control_payload_size(o->control_type, ver);
            int rsz = render_payload_size(o->render_type);
            if (msz < 0 || csz < 0 || rsz < 0)
                break;
            size_t extra = (size_t)msz + (size_t)csz + (size_t)rsz;
            if (extra > len - pos)
                break;
            if (o->control_type == 1u && csz > 0)
                o->ai_behavior = buf[pos + (size_t)msz];
            pos += extra;
            out->nobjects++;
        }
    }

    /* 2. Walls (24 bytes each) */
    if (wall_off > 0 && (size_t)wall_off < len && wall_cnt > 0u) {
        uint32_t stride = (wall_sz >= 24u) ? wall_sz : 24u;
        uint32_t max_w = (wall_cnt > D64_RDL_MAX_WALLS) ? D64_RDL_MAX_WALLS : wall_cnt;
        for (uint32_t i = 0; i < max_w; ++i) {
            size_t off = (size_t)wall_off + (size_t)i * (size_t)stride;
            if (off + 24u > len)
                break;
            const uint8_t *p = buf + off;
            d64_rdl_wall_t *w = &out->walls[out->nwalls++];
            w->segnum      = rd_s32_le(p + 0u);
            w->sidenum     = rd_s32_le(p + 4u);
            w->hps         = rd_s32_le(p + 8u);
            w->linked_wall = rd_s32_le(p + 12u);
            w->type        = p[16];
            w->flags       = p[17];
            w->state       = p[18];
            w->trigger     = p[19];
            w->clip_num    = p[20];
            w->keys        = p[21];
        }
    }

    /* 3. Triggers (52 bytes on gver >= 31, 54 bytes on gver <= 30) */
    if (trig_off > 0 && (size_t)trig_off < len && trig_cnt > 0u) {
        uint32_t max_t = (trig_cnt > D64_RDL_MAX_TRIGGERS) ? D64_RDL_MAX_TRIGGERS : trig_cnt;
        if (ver >= 31u || trig_sz == 52u) {
            uint32_t stride = (trig_sz >= 52u) ? trig_sz : 52u;
            for (uint32_t i = 0; i < max_t; ++i) {
                size_t off = (size_t)trig_off + (size_t)i * (size_t)stride;
                if (off + 52u > len)
                    break;
                const uint8_t *p = buf + off;
                d64_rdl_trigger_t *t = &out->triggers[out->ntriggers++];
                t->type        = p[0];
                t->behav_flags = p[1];
                t->is_d2       = 1u;
                uint16_t nf = 0u;
                if (t->type == 0u)
                    nf |= D64_RDL_TFLAG_CONTROL_DOORS;
                else if (t->type == 1u || t->type == 8u || t->type == 10u)
                    nf |= D64_RDL_TFLAG_CLOSE_DOOR;
                else if (t->type == 2u)
                    nf |= D64_RDL_TFLAG_MATCEN;
                else if (t->type == 3u)
                    nf |= D64_RDL_TFLAG_EXIT;
                else if (t->type == 4u)
                    nf |= D64_RDL_TFLAG_SECRET_EXIT;
                else if (t->type == 5u)
                    nf |= D64_RDL_TFLAG_ILLUSION_OFF;
                else if (t->type == 6u)
                    nf |= D64_RDL_TFLAG_ILLUSION_ON;
                else if (t->type == 7u || t->type == 9u || t->type == 11u)
                    nf |= D64_RDL_TFLAG_UNLOCK_OPEN;
                else if (t->type == 12u || t->type == 13u)
                    nf |= D64_RDL_TFLAG_LIGHT_TOGGLE;
                if (t->behav_flags & 0x02u)
                    nf |= D64_RDL_TFLAG_ONE_SHOT;
                t->flags = nf;
                int8_t nl_s = (int8_t)p[2];
                uint16_t nl = (nl_s > 0) ? (uint16_t)nl_s : 0u;
                if (nl > D64_RDL_MAX_LINKS)
                    nl = D64_RDL_MAX_LINKS;
                t->num_links = nl;
                for (uint16_t k = 0; k < t->num_links; ++k) {
                    t->seg[k]  = rd_s16_le(p + 12u + (size_t)k * 2u);
                    t->side[k] = rd_s16_le(p + 32u + (size_t)k * 2u);
                }
            }
        } else {
            uint32_t stride = (trig_sz >= 54u) ? trig_sz : 54u;
            for (uint32_t i = 0; i < max_t; ++i) {
                size_t off = (size_t)trig_off + (size_t)i * (size_t)stride;
                if (off + 54u > len)
                    break;
                const uint8_t *p = buf + off;
                d64_rdl_trigger_t *t = &out->triggers[out->ntriggers++];
                t->type        = p[0];
                t->flags       = rd_u16_le(p + 1u);
                t->behav_flags = (t->flags & D64_RDL_TFLAG_ONE_SHOT) ? 0x02u : 0u;
                t->is_d2       = 0u;
                t->num_links   = rd_u16_le(p + 12u);
                if (t->num_links > D64_RDL_MAX_LINKS)
                    t->num_links = D64_RDL_MAX_LINKS;
                for (uint16_t k = 0; k < t->num_links; ++k) {
                    t->seg[k]  = rd_s16_le(p + 14u + (size_t)k * 2u);
                    t->side[k] = rd_s16_le(p + 34u + (size_t)k * 2u);
                }
            }
        }
    }

    /* 4. Reactor Control Door Links (42 bytes) */
    if (rctrl_off > 0 && rctrl_cnt > 0u && (size_t)rctrl_off + 42u <= len) {
        const uint8_t *p = buf + (size_t)rctrl_off;
        uint16_t nl = rd_u16_le(p + 0u);
        if (nl > D64_RDL_MAX_LINKS)
            nl = D64_RDL_MAX_LINKS;
        out->rctrl_nlinks = nl;
        for (uint16_t k = 0; k < nl; ++k) {
            out->rctrl_seg[k]  = rd_s16_le(p + 2u + (size_t)k * 2u);
            out->rctrl_side[k] = rd_s16_le(p + 22u + (size_t)k * 2u);
        }
    }

    /* 5. Robot Materialization Centers (20 bytes on gver >= 27, 16 bytes on D1) */
    if (mc_off > 0 && (size_t)mc_off < len && mc_cnt > 0u) {
        uint32_t max_m = (mc_cnt > D64_RDL_MAX_MATCENS) ? D64_RDL_MAX_MATCENS : mc_cnt;
        if (ver >= 27u || mc_sz >= 20u) {
            uint32_t stride = (mc_sz >= 20u) ? mc_sz : 20u;
            for (uint32_t i = 0; i < max_m; ++i) {
                size_t off = (size_t)mc_off + (size_t)i * (size_t)stride;
                if (off + 20u > len)
                    break;
                const uint8_t *p = buf + off;
                d64_rdl_matcen_t *m = &out->matcens[out->nmatcens++];
                m->robot_flags    = rd_u32_le(p + 0u);
                m->robot_flags_hi = rd_u32_le(p + 4u);
                m->segnum         = rd_s16_le(p + 16u);
                m->fuelcen_num    = rd_s16_le(p + 18u);
            }
        } else {
            uint32_t stride = (mc_sz >= 16u) ? mc_sz : 16u;
            for (uint32_t i = 0; i < max_m; ++i) {
                size_t off = (size_t)mc_off + (size_t)i * (size_t)stride;
                if (off + 16u > len)
                    break;
                const uint8_t *p = buf + off;
                d64_rdl_matcen_t *m = &out->matcens[out->nmatcens++];
                m->robot_flags    = rd_u32_le(p + 0u);
                m->robot_flags_hi = 0u;
                m->segnum         = rd_s16_le(p + 12u);
                m->fuelcen_num    = rd_s16_le(p + 14u);
            }
        }
    }

    return 0;
}

const d64_rdl_object_t *d64_rdl_game_find_player(const d64_rdl_game_t *game)
{
    if (!game)
        return NULL;
    const d64_rdl_object_t *fallback = NULL;
    for (uint16_t i = 0; i < game->nobjects; ++i) {
        if (game->objects[i].type == D64_RDL_OBJ_PLAYER) {
            if (game->objects[i].id == 0u)
                return &game->objects[i];
            if (!fallback)
                fallback = &game->objects[i];
        }
    }
    return fallback;
}

/* ============================================================================
 * 6. IFF PBM (.bbm) Bitmap Decoder (BMHD, CMAP, BODY raw & ByteRun1 RLE)
 * ============================================================================ */

void d64_bbm_free(d64_bbm_image_t *img)
{
    if (!img) return;
    free(img->pixels);
    memset(img, 0, sizeof(*img));
}

int d64_bbm_decode(const uint8_t *src, size_t src_len, d64_bbm_image_t *out)
{
    if (!src || !out || src_len < 12u)
        return -1;
    memset(out, 0, sizeof(*out));

    if (memcmp(src, "FORM", 4) != 0 || memcmp(src + 8, "PBM ", 4) != 0)
        return -1;

    uint32_t form_len = rd_u32_be(src + 4);
    size_t end = 8u + (size_t)form_len;
    if (end > src_len)
        end = src_len;

    int got_bmhd = 0, got_body = 0;
    uint8_t compression = 0;
    size_t pos = 12u;

    while (pos + 8u <= end) {
        const uint8_t *tag = src + pos;
        uint32_t csz = rd_u32_be(src + pos + 4u);
        const uint8_t *chunk = src + pos + 8u;
        if (csz > end - (pos + 8u))
            break;

        if (memcmp(tag, "BMHD", 4) == 0 && csz >= 14u) {
            out->width             = rd_u16_be(chunk + 0u);
            out->height            = rd_u16_be(chunk + 2u);
            out->masking           = chunk[9];
            compression            = chunk[10];
            out->transparent_color = rd_u16_be(chunk + 12u);
            got_bmhd = 1;
        } else if (memcmp(tag, "CMAP", 4) == 0) {
            size_t take = csz < 768u ? (size_t)csz : 768u;
            memcpy(out->pal_rgb, chunk, take);
        } else if (memcmp(tag, "BODY", 4) == 0 && got_bmhd && out->width > 0u && out->height > 0u) {
            size_t npix = (size_t)out->width * (size_t)out->height;
            uint8_t *pix = (uint8_t *)calloc(1, npix);
            if (!pix) {
                d64_bbm_free(out);
                return -1;
            }
            if (compression == 0u) {
                size_t take = csz < npix ? (size_t)csz : npix;
                memcpy(pix, chunk, take);
            } else if (compression == 1u) {
                size_t sp = 0u, dp = 0u;
                while (sp < csz && dp < npix) {
                    int8_t n = (int8_t)chunk[sp++];
                    if (n >= 0) {
                        size_t cnt = (size_t)n + 1u;
                        for (size_t k = 0u; k < cnt && sp < csz && dp < npix; ++k)
                            pix[dp++] = chunk[sp++];
                    } else if (n != -128) {
                        size_t cnt = (size_t)(1 - (int)n);
                        if (sp >= csz)
                            break;
                        uint8_t v = chunk[sp++];
                        for (size_t k = 0u; k < cnt && dp < npix; ++k)
                            pix[dp++] = v;
                    }
                }
            } else {
                free(pix);
                d64_bbm_free(out);
                return -1;
            }
            free(out->pixels);
            out->pixels = pix;
            got_body = 1;
        }

        pos += 8u + (size_t)csz + (csz & 1u);
    }

    if (!got_bmhd || !got_body || !out->pixels) {
        d64_bbm_free(out);
        return -1;
    }
    return 0;
}
