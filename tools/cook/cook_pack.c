/* SPDX-License-Identifier: MIT */
/*
 * cook_pack.c — Host offline cooker for Descent N64.
 *
 * Precomputes EVERYTHING offline into one 16-byte-aligned big-endian D64F pack:
 *   - Full Descent 1 levels (level01..07.sdl/.rdl, or synthetic corridor fallback)
 *   - Pre-composited tmap1 + tmap2 overlays -> 64x64 CI4 textures + 16-color TLUTs
 *   - Material-grouped RSP-ready 32-vert / 84-tri batches (d64_gpu_vtx_t/part_t)
 *   - Precomputed segment bounding spheres, AABBs, inward-wound solid wall tris
 *   - Precomputed portal quads & planes, solid-wall collision tris & unit normals
 *   - Level-driven player spawn, robots, powerups, hostages, doors
 *   - Pre-baked 3D entity meshes (DMSH)
 *   - 320x200 CI8 UI backdrops (DUI8) & pre-parsed wrapped briefing pages (DBRF)
 *   - 11025 Hz mono signed 8-bit PCM SFX bank (DSFX)
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d64/limits.h"
#include "d64/pack.h"
#include "d64_cook.h"
#include "d64_formats.h"
#include "d64_midi_cook.h"

/* Canonical cube side-to-vertex corner indices (docs/formats/rdl-rl2.md). */
static const uint8_t k_side_verts[6][4] = {
    { 7, 6, 2, 3 }, /* left   */
    { 0, 4, 7, 3 }, /* top    */
    { 0, 1, 5, 4 }, /* right  */
    { 2, 6, 5, 1 }, /* bottom */
    { 4, 5, 6, 7 }, /* back   */
    { 3, 2, 1, 0 }  /* front  */
};

/* --- Big-endian writers & CRC32 --- */
static uint16_t be16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static int16_t bes16(int16_t v) { return (int16_t)be16((uint16_t)v); }
static uint32_t be32(uint32_t v)
{
    return ((v & 0xff000000u) >> 24) | ((v & 0x00ff0000u) >> 8) |
           ((v & 0x0000ff00u) << 8)  | ((v & 0x000000ffu) << 24);
}
static int32_t bes32(int32_t v) { return (int32_t)be32((uint32_t)v); }

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xffu);
}

static uint32_t align16(uint32_t v) { return (v + 15u) & ~15u; }

static uint32_t crc32_buf(const uint8_t *p, uint32_t n)
{
    uint32_t crc = 0xffffffffu;
    while (n--) {
        uint32_t c = (crc ^ *p++) & 0xffu;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
        crc = (crc >> 8) ^ c;
    }
    return ~crc;
}

static uint16_t rgb888_to_5551(uint8_t r, uint8_t g, uint8_t b, int a)
{
    return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                      ((uint16_t)(g >> 3) << 6) |
                      ((uint16_t)(b >> 3) << 1) |
                      (a ? 1u : 0u));
}

static uint32_t rd_be32_buf(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint16_t rd_be16_buf(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

/* --- Pack builder (D64F) --- */
typedef struct {
    uint32_t id;
    uint8_t *data;
    uint32_t size;
    uint32_t crc;
    uint32_t offset;
} pack_entry_t;

static pack_entry_t g_entries[D64_FILE_MAX];
static uint32_t g_nentries;
static int g_pack_err;

static void pack_reset(void)
{
    for (uint32_t i = 0; i < g_nentries; ++i) {
        free(g_entries[i].data);
        g_entries[i].data = NULL;
    }
    g_nentries = 0u;
    g_pack_err = 0;
}

static void pack_add(uint32_t id, uint8_t *data, uint32_t size)
{
    uint32_t aligned = align16(size);
    if (!data || g_nentries >= D64_FILE_MAX) {
        free(data);
        g_pack_err = 1;
        return;
    }
    uint8_t *buf = (uint8_t *)calloc(1, aligned);
    if (!buf) {
        free(data);
        g_pack_err = 1;
        return;
    }
    memcpy(buf, data, size);
    free(data);
    g_entries[g_nentries].id = id;
    g_entries[g_nentries].data = buf;
    g_entries[g_nentries].size = aligned;
    g_entries[g_nentries].crc = crc32_buf(buf, aligned);
    g_nentries++;
}

static int cmp_entry(const void *a, const void *b)
{
    uint32_t ia = ((const pack_entry_t *)a)->id;
    uint32_t ib = ((const pack_entry_t *)b)->id;
    return ia < ib ? -1 : (ia > ib ? 1 : 0);
}

static int pack_serialize_mem(uint8_t **out_buf, size_t *out_len)
{
    *out_buf = NULL;
    *out_len = 0;
    if (g_pack_err || g_nentries == 0u) {
        pack_reset();
        return -1;
    }
    qsort(g_entries, g_nentries, sizeof(pack_entry_t), cmp_entry);
    uint32_t table_bytes = D64_FILE_HEADER + D64_FILE_ENTRY * g_nentries;
    uint32_t cursor = align16(table_bytes);
    for (uint32_t i = 0; i < g_nentries; ++i) {
        g_entries[i].offset = cursor;
        cursor = align16(cursor + g_entries[i].size);
    }

    uint8_t *buf = (uint8_t *)calloc(1, cursor);
    if (!buf) {
        pack_reset();
        return -1;
    }
    for (uint32_t i = 0; i < g_nentries; ++i) {
        uint8_t *e = buf + D64_FILE_HEADER + D64_FILE_ENTRY * i;
        wr_be32(e + 0, g_entries[i].id);
        wr_be32(e + 4, g_entries[i].offset);
        wr_be32(e + 8, g_entries[i].size);
        wr_be32(e + 12, g_entries[i].crc);
    }
    uint32_t tcrc = crc32_buf(buf + D64_FILE_HEADER, table_bytes - D64_FILE_HEADER);
    wr_be32(buf + 0, D64_FTAB_MAGIC);
    wr_be32(buf + 4, D64_PACK_VERSION);
    wr_be32(buf + 8, g_nentries);
    wr_be32(buf + 12, table_bytes);
    wr_be32(buf + 16, cursor);
    wr_be32(buf + 20, tcrc);
    wr_be32(buf + 24, 0);
    wr_be32(buf + 28, 0);

    for (uint32_t i = 0; i < g_nentries; ++i)
        memcpy(buf + g_entries[i].offset, g_entries[i].data, g_entries[i].size);

    pack_reset();
    *out_buf = buf;
    *out_len = (size_t)cursor;
    return 0;
}

/* --- 64x64 CI4 Median-Cut Quantizer --- */
typedef struct { uint8_t r, g, b; uint32_t count; } hist_col_t;
typedef struct { int start, count; } box_t;
static int g_sort_ch;

static int cmp_hist(const void *a, const void *b)
{
    const hist_col_t *ca = (const hist_col_t *)a;
    const hist_col_t *cb = (const hist_col_t *)b;
    uint8_t va = g_sort_ch == 0 ? ca->r : (g_sort_ch == 1 ? ca->g : ca->b);
    uint8_t vb = g_sort_ch == 0 ? cb->r : (g_sort_ch == 1 ? cb->g : cb->b);
    return (int)va - (int)vb;
}

static void quantize_ci4_ex(const uint8_t *pixels, uint32_t npix, const uint8_t pal_rgb[768],
                            int trans_idx, int force_trans, uint8_t *out_ci4, uint16_t out_tlut_be[16],
                            uint8_t *out_flags, uint16_t *out_avg5551)
{
    uint32_t idx_cnt[256] = { 0 };
    int has_trans = force_trans ? 1 : 0;
    uint64_t sr = 0, sg = 0, sb = 0, sn = 0;
    for (uint32_t i = 0; i < npix; ++i) {
        uint8_t px = pixels[i];
        if (trans_idx >= 0 && (int)px == trans_idx) {
            has_trans = 1;
        } else {
            idx_cnt[px]++;
            sr += pal_rgb[px * 3 + 0];
            sg += pal_rgb[px * 3 + 1];
            sb += pal_rgb[px * 3 + 2];
            sn++;
        }
    }
    if (sn == 0) {
        *out_avg5551 = rgb888_to_5551(80, 80, 80, 1);
    } else {
        *out_avg5551 = rgb888_to_5551((uint8_t)(sr / sn), (uint8_t)(sg / sn), (uint8_t)(sb / sn), 1);
    }
    *out_flags = has_trans ? D64_GPU_CUTOUT : 0u;

    hist_col_t hist[256];
    int nhist = 0;
    for (int i = 0; i < 256; ++i) {
        if (i == trans_idx)
            continue;
        if (idx_cnt[i]) {
            hist[nhist].r = pal_rgb[i * 3 + 0];
            hist[nhist].g = pal_rgb[i * 3 + 1];
            hist[nhist].b = pal_rgb[i * 3 + 2];
            hist[nhist].count = idx_cnt[i];
            nhist++;
        }
    }

    int first_slot = has_trans ? 1 : 0;
    int max_boxes = 16 - first_slot;
    uint8_t pal16[16][3];
    memset(pal16, 0, sizeof(pal16));

    if (nhist == 0) {
        for (int i = 0; i < 16; ++i) out_tlut_be[i] = 0;
        if (has_trans)
            out_tlut_be[0] = be16((uint16_t)(*out_avg5551 & ~1u));
        memset(out_ci4, 0, npix / 2u);
        return;
    }

    box_t boxes[16];
    int nboxes = 1;
    boxes[0].start = 0;
    boxes[0].count = nhist;

    while (nboxes < max_boxes) {
        int best_b = -1, best_span = -1, best_ch = 0;
        for (int b = 0; b < nboxes; ++b) {
            if (boxes[b].count <= 1) continue;
            int r0 = 255, r1 = 0, g0 = 255, g1 = 0, b0 = 255, b1 = 0;
            for (int i = 0; i < boxes[b].count; ++i) {
                const hist_col_t *c = &hist[boxes[b].start + i];
                if (c->r < r0) r0 = c->r;
                if (c->r > r1) r1 = c->r;
                if (c->g < g0) g0 = c->g;
                if (c->g > g1) g1 = c->g;
                if (c->b < b0) b0 = c->b;
                if (c->b > b1) b1 = c->b;
            }
            int dr = r1 - r0, dg = g1 - g0, db = b1 - b0;
            int span = dr >= dg && dr >= db ? dr : (dg >= db ? dg : db);
            int ch   = dr >= dg && dr >= db ? 0  : (dg >= db ? 1  : 2);
            if (span > best_span) {
                best_span = span;
                best_b = b;
                best_ch = ch;
            }
        }
        if (best_b < 0 || best_span <= 0)
            break;
        g_sort_ch = best_ch;
        qsort(&hist[boxes[best_b].start], (size_t)boxes[best_b].count, sizeof(hist_col_t), cmp_hist);
        uint32_t total = 0;
        for (int i = 0; i < boxes[best_b].count; ++i) total += hist[boxes[best_b].start + i].count;
        uint32_t acc = 0;
        int split = boxes[best_b].count / 2;
        for (int i = 0; i < boxes[best_b].count - 1; ++i) {
            acc += hist[boxes[best_b].start + i].count;
            if (acc * 2 >= total) { split = i + 1; break; }
        }
        if (split < 1) split = 1;
        if (split >= boxes[best_b].count) split = boxes[best_b].count - 1;
        boxes[nboxes].start = boxes[best_b].start + split;
        boxes[nboxes].count = boxes[best_b].count - split;
        boxes[best_b].count = split;
        nboxes++;
    }

    for (int i = 0; i < 16; ++i) out_tlut_be[i] = 0;
    if (has_trans)
        out_tlut_be[0] = be16((uint16_t)(*out_avg5551 & ~1u));
    for (int b = 0; b < nboxes; ++b) {
        uint64_t ar = 0, ag = 0, ab = 0, w = 0;
        for (int i = 0; i < boxes[b].count; ++i) {
            const hist_col_t *c = &hist[boxes[b].start + i];
            ar += (uint64_t)c->r * c->count;
            ag += (uint64_t)c->g * c->count;
            ab += (uint64_t)c->b * c->count;
            w += c->count;
        }
        int slot = first_slot + b;
        pal16[slot][0] = (uint8_t)(ar / w);
        pal16[slot][1] = (uint8_t)(ag / w);
        pal16[slot][2] = (uint8_t)(ab / w);
        out_tlut_be[slot] = be16(rgb888_to_5551(pal16[slot][0], pal16[slot][1], pal16[slot][2], 1));
    }

    /* Map 256-entry palette -> nearest 4-bit slot once per tile. */
    uint8_t lut[256];
    for (int i = 0; i < 256; ++i) {
        if (i == trans_idx) {
            lut[i] = 0;
            continue;
        }
        int best = first_slot;
        int best_d = 0x7fffffff;
        int r = pal_rgb[i * 3 + 0], g = pal_rgb[i * 3 + 1], b = pal_rgb[i * 3 + 2];
        for (int s = first_slot; s < first_slot + nboxes; ++s) {
            int dr = r - pal16[s][0], dg = g - pal16[s][1], db = b - pal16[s][2];
            int d = dr * dr + dg * dg + db * db;
            if (d < best_d) { best_d = d; best = s; }
        }
        lut[i] = (uint8_t)best;
    }

    for (uint32_t i = 0; i < npix / 2u; ++i) {
        uint8_t p0 = lut[pixels[i * 2u + 0u]];
        uint8_t p1 = lut[pixels[i * 2u + 1u]];
        out_ci4[i] = (uint8_t)((p0 << 4) | (p1 & 0x0fu));
    }
}

static void quantize_ci4(const uint8_t *pixels, uint32_t npix, const uint8_t pal_rgb[768],
                         int force_trans, uint8_t *out_ci4, uint16_t out_tlut_be[16],
                         uint8_t *out_flags, uint16_t *out_avg5551)
{
    quantize_ci4_ex(pixels, npix, pal_rgb, 255, force_trans, out_ci4, out_tlut_be, out_flags, out_avg5551);
}

static void quantize_64x64_ci4(const uint8_t pixels[4096], const uint8_t pal_rgb[768],
                               uint8_t out_ci4[2048], uint16_t out_tlut_be[16],
                               uint8_t *out_flags, uint16_t *out_avg5551)
{
    quantize_ci4(pixels, 4096u, pal_rgb, 0, out_ci4, out_tlut_be, out_flags, out_avg5551);
}

/* --- Texture extraction & overlay compositing --- */
typedef struct {
    uint16_t tmap1;
    uint16_t tmap2;
    uint16_t bm1_override; /* 0 = use tmap1, else 1-based PIG bitmap ID from ECLIP */
    uint16_t bm2_override; /* 0 = use tmap2, else 1-based PIG bitmap ID from ECLIP */
    uint8_t  anim_count;   /* 1 = static, 4 = ECLIP animated frames [mid..mid+3] */
    uint8_t  anim_ticks;   /* ticks per frame @ 30 Hz */
    uint8_t  is_base;      /* 1 = primary material key, 0 = animation follow-on frame */
    uint8_t  pad;
} mat_key_t;

static unsigned overlay_idx(unsigned w, unsigned x, unsigned y, unsigned rot)
{
    switch (rot & 3u) {
    case 1: return w * x + ((w - 1u) - y);
    case 2: return w * ((w - 1u) - y) + ((w - 1u) - x);
    case 3: return w * ((w - 1u) - x) + y;
    default: return w * y + x;
    }
}

static void make_synth_64(unsigned slot, uint8_t out[4096])
{
    for (unsigned y = 0; y < 64; ++y) {
        for (unsigned x = 0; x < 64; ++x) {
            int border = (x < 3 || y < 3 || x >= 61 || y >= 61);
            int panel = ((x & 31) < 2 || (y & 31) < 2);
            uint8_t c;
            if (border) c = (uint8_t)(2 + (slot & 3));
            else if (panel) c = 1;
            else if ((slot & 3) == 0) c = (((x >> 4) ^ (y >> 4)) & 1) ? 4 : 5;
            else if ((slot & 3) == 1) c = (((x + y) >> 3) & 1) ? 6 : 1;
            else if ((slot & 3) == 2) c = (uint8_t)(4 + ((x >> 3) & 3));
            else c = ((x > 20 && x < 44 && y > 20 && y < 44) ? 2 : 5);
            out[y * 64 + x] = c;
        }
    }
}

static void make_synth_pal(uint8_t rgb[768])
{
    memset(rgb, 0, 768);
    static const uint8_t base[8][3] = {
        { 36, 38, 44 }, { 64, 68, 76 }, { 196, 140, 36 }, { 52, 108, 168 },
        { 92, 86, 80 }, { 120, 106, 92 }, { 160, 132, 64 }, { 188, 72, 56 }
    };
    for (int i = 0; i < 8; ++i) {
        rgb[i * 3 + 0] = base[i][0];
        rgb[i * 3 + 1] = base[i][1];
        rgb[i * 3 + 2] = base[i][2];
    }
    for (int i = 8; i < 255; ++i) {
        uint8_t g = (uint8_t)(24 + (i * 210) / 255);
        rgb[i * 3 + 0] = g;
        rgb[i * 3 + 1] = (uint8_t)((g * 15) / 16);
        rgb[i * 3 + 2] = (uint8_t)((g * 13) / 16);
    }
}

static void extract_material_64(const d64_pig_t *pig,
                                mat_key_t key, unsigned slot, uint8_t out64[4096])
{
    d64_pig_bitmap_t base, ov;
    memset(&base, 0, sizeof(base));
    memset(&ov, 0, sizeof(ov));
    int got_base = 0;
    if (pig) {
        if (key.bm1_override >= 1u && key.bm1_override <= pig->nbitmaps)
            got_base = (d64_pig_decode_bitmap(pig, (uint32_t)(key.bm1_override - 1u), &base) == 0);
        else
            got_base = (d64_pig_decode_tmap(pig, key.tmap1, &base) == 0);
    }
    if (!got_base || base.width == 0 || base.height == 0 || !base.pixels) {
        d64_pig_bitmap_free(&base);
        make_synth_64(slot, out64);
        return;
    }

    /* Upsample/copy base to 64x64. */
    for (unsigned y = 0; y < 64; ++y) {
        unsigned sy = (y * base.height) / 64u;
        for (unsigned x = 0; x < 64; ++x) {
            unsigned sx = (x * base.width) / 64u;
            out64[y * 64 + x] = base.pixels[sy * base.width + sx];
        }
    }
    d64_pig_bitmap_free(&base);

    if (key.tmap2 || key.bm2_override) {
        int got_ov = 0;
        if (key.bm2_override >= 1u && key.bm2_override <= pig->nbitmaps)
            got_ov = (d64_pig_decode_bitmap(pig, (uint32_t)(key.bm2_override - 1u), &ov) == 0);
        else
            got_ov = (d64_pig_decode_tmap(pig, (uint16_t)(key.tmap2 & 0x3fffu), &ov) == 0);
        if (got_ov && ov.width > 0 && ov.height > 0 && ov.pixels) {
            unsigned rot = key.tmap2 >> 14;
            int super = (ov.flags & D64_PIG_BM_SUPER_TRANSPARENT) != 0;
            for (unsigned y = 0; y < 64; ++y) {
                unsigned sy = (y * ov.height) / 64u;
                for (unsigned x = 0; x < 64; ++x) {
                    unsigned sx = (x * ov.width) / 64u;
                    uint8_t top = ov.pixels[overlay_idx(ov.width, sx, sy, rot)];
                    if (top == 255) continue;
                    else if (super && top == 254) out64[y * 64 + x] = 255;
                    else out64[y * 64 + x] = top;
                }
            }
        }
        d64_pig_bitmap_free(&ov);
    }
}

/* --- Cook one full Descent level (DLVL + DTEX) --- */
static uint8_t light_byte(uint16_t raw)
{
    uint32_t v = ((uint32_t)raw * 255u + 16384u) / 32768u;
    if (v < 36u) v = 36u;
    if (v > 255u) v = 255u;
    return (uint8_t)v;
}

static int32_t floor_div_i32(int32_t a, int32_t b)
{
    int32_t q = a / b;
    int32_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        q -= 1;
    return q;
}

static int16_t clamp_i16(long long v)
{
    if (v < -32768) return -32768;
    if (v > 32767)  return 32767;
    return (int16_t)v;
}

static void recenter_quad_uv(int16_t uv[4][2])
{
    int32_t min_s = uv[0][0];
    int32_t min_t = uv[0][1];
    for (int c = 1; c < 4; ++c) {
        if (uv[c][0] < min_s) min_s = uv[c][0];
        if (uv[c][1] < min_t) min_t = uv[c][1];
    }
    int32_t off_s = floor_div_i32(min_s, 1024) * 1024;
    int32_t off_t = floor_div_i32(min_t, 1024) * 1024;
    for (int c = 0; c < 4; ++c) {
        uv[c][0] = clamp_i16((long long)uv[c][0] - (long long)off_s);
        uv[c][1] = clamp_i16((long long)uv[c][1] - (long long)off_t);
    }
}

static char *decode_txb_alloc(const d64_hog_t *hog, const char *name, size_t *out_len);

static int parse_two_ints(const char *s, int *a, int *b)
{
    char *end1 = NULL;
    long v1 = strtol(s, &end1, 10);
    if (!end1 || end1 == s) return 0;
    const char *comma = strchr(end1, ',');
    if (!comma) return 0;
    char *end2 = NULL;
    long v2 = strtol(comma + 1, &end2, 10);
    if (!end2 || end2 == comma + 1) return 0;
    *a = (int)v1;
    *b = (int)v2;
    return 1;
}

static int parse_two_doubles(const char *s, double *a, double *b)
{
    char *end1 = NULL;
    double v1 = strtod(s, &end1);
    if (!end1 || end1 == s) return 0;
    const char *comma = strchr(end1, ',');
    if (!comma) return 0;
    char *end2 = NULL;
    double v2 = strtod(comma + 1, &end2);
    if (!end2 || end2 == comma + 1) return 0;
    *a = v1;
    *b = v2;
    return 1;
}

typedef struct {
    char     terrain_bm[32];
    char     height_bm[32];
    char     sat_bm[32];
    int      bmx;
    int      bmy;
    double   exit_heading_deg;
    double   sat_head_deg;
    double   sat_pitch_deg;
    uint16_t sat_size;
    double   sta_head_deg;
    double   sta_pitch_deg;
} exit_txb_cfg_t;

static void parse_exit_txb(const d64_hog_t *hog, uint16_t level_idx, exit_txb_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->terrain_bm, sizeof(cfg->terrain_bm), "moon01.bbm");
    snprintf(cfg->height_bm, sizeof(cfg->height_bm), "lev01ter.bbm");
    snprintf(cfg->sat_bm, sizeof(cfg->sat_bm), "earth.bbm");
    cfg->bmx = 5;
    cfg->bmy = 10;
    cfg->exit_heading_deg = 1.0;
    cfg->sat_head_deg = 205.0;
    cfg->sat_pitch_deg = 5.0;
    cfg->sat_size = 200u;
    cfg->sta_head_deg = 90.0;
    cfg->sta_pitch_deg = 40.0;

    if (!hog || !hog->file_data)
        return;

    char fname[32];
    size_t tlen = 0;
    snprintf(fname, sizeof(fname), "level%02u.txb", (unsigned)(level_idx + 1u));
    char *txt = decode_txb_alloc(hog, fname, &tlen);
    if (!txt)
        txt = decode_txb_alloc(hog, "level01.txb", &tlen);
    if (!txt)
        return;

    char lines[8][32];
    int nlines = 0;
    const char *p = txt;
    const char *end = txt + tlen;
    while (p < end && nlines < 8) {
        const char *nl = strchr(p, '\n');
        const char *le = nl ? nl : end;
        /* Strip ';' comments and leading/trailing whitespace. */
        const char *semi = memchr(p, ';', (size_t)(le - p));
        if (semi) le = semi;
        while (p < le && (*p == ' ' || *p == '\t' || *p == '\r')) p++;
        while (le > p && (le[-1] == ' ' || le[-1] == '\t' || le[-1] == '\r')) le--;
        if (le > p) {
            size_t n = (size_t)(le - p);
            if (n >= sizeof(lines[0])) n = sizeof(lines[0]) - 1u;
            memcpy(lines[nlines], p, n);
            lines[nlines][n] = '\0';
            nlines++;
        }
        p = nl ? nl + 1 : end;
    }
    free(txt);

    if (nlines >= 1) memcpy(cfg->terrain_bm, lines[0], sizeof(cfg->terrain_bm));
    if (nlines >= 2) memcpy(cfg->height_bm, lines[1], sizeof(cfg->height_bm));
    if (nlines >= 3) {
        int x = cfg->bmx, y = cfg->bmy;
        if (parse_two_ints(lines[2], &x, &y)) {
            if (x < 0) x = 0;
            if (x > 15) x = 15;
            if (y < 0) y = 0;
            if (y > 15) y = 15;
            cfg->bmx = x;
            cfg->bmy = y;
        }
    }
    if (nlines >= 4) cfg->exit_heading_deg = strtod(lines[3], NULL);
    if (nlines >= 5) memcpy(cfg->sat_bm, lines[4], sizeof(cfg->sat_bm));
    if (nlines >= 6) {
        double h = cfg->sat_head_deg, pt = cfg->sat_pitch_deg;
        if (parse_two_doubles(lines[5], &h, &pt)) {
            cfg->sat_head_deg = h;
            cfg->sat_pitch_deg = pt;
        }
    }
    if (nlines >= 7) {
        long s = strtol(lines[6], NULL, 10);
        if (s >= 20 && s <= 600)
            cfg->sat_size = (uint16_t)s;
    }
    if (nlines >= 8) {
        double h = cfg->sta_head_deg, pt = cfg->sta_pitch_deg;
        if (parse_two_doubles(lines[7], &h, &pt)) {
            cfg->sta_head_deg = h;
            cfg->sta_pitch_deg = pt;
        }
    }
}

static void vec3d_norm(double v[3])
{
    double len = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len < 1e-8) {
        v[0] = 0.0; v[1] = 0.0; v[2] = 1.0;
        return;
    }
    v[0] /= len; v[1] /= len; v[2] /= len;
}

static void vec3d_cross(const double a[3], const double b[3], double out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static double vec3d_dot(const double a[3], const double b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void make_synth_terrain_64(uint8_t pixels[4096], uint8_t pal_rgb[768])
{
    memset(pal_rgb, 0, 768);
    for (int i = 0; i < 256; ++i) {
        uint8_t g = (uint8_t)(48 + (i * 150) / 255);
        pal_rgb[i * 3 + 0] = g;
        pal_rgb[i * 3 + 1] = (uint8_t)((g * 15) / 16);
        pal_rgb[i * 3 + 2] = (uint8_t)((g * 14) / 16);
    }
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            unsigned h = (unsigned)((x * 73u) ^ (y * 151u) ^ ((x + y) * 37u));
            int dx = x - 32, dy = y - 32;
            int r2 = dx * dx + dy * dy;
            int v = 96 + (int)(h & 63u);
            if (r2 < 169 && r2 > 81) v += 36;
            else if (r2 <= 81) v -= 28;
            if (v < 16) v = 16;
            if (v > 240) v = 240;
            pixels[y * 64 + x] = (uint8_t)v;
        }
    }
}

static void make_synth_sat_64(uint8_t pixels[4096], uint8_t pal_rgb[768])
{
    memset(pal_rgb, 0, 768);
    /* Index 0 = transparent black, 1..127 = ocean blues, 128..255 = cloud/land highlights. */
    for (int i = 1; i < 128; ++i) {
        pal_rgb[i * 3 + 0] = (uint8_t)(12 + (i / 4));
        pal_rgb[i * 3 + 1] = (uint8_t)(48 + i);
        pal_rgb[i * 3 + 2] = (uint8_t)(112 + i);
    }
    for (int i = 128; i < 256; ++i) {
        int k = i - 128;
        pal_rgb[i * 3 + 0] = (uint8_t)(128 + k);
        pal_rgb[i * 3 + 1] = (uint8_t)(148 + (k * 107) / 128);
        pal_rgb[i * 3 + 2] = (uint8_t)(160 + (k * 95) / 128);
    }
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            int dx = x - 32, dy = y - 32;
            int r2 = dx * dx + dy * dy;
            if (r2 > 28 * 28) {
                pixels[y * 64 + x] = 0u;
            } else {
                int lit = 100 - dx * 2 - dy;
                if (lit < 10) lit = 10;
                if (lit > 120) lit = 120;
                int cloud = (((x * 3 + y * 5) & 31) < 10) && (dx < 12);
                pixels[y * 64 + x] = (uint8_t)(cloud ? (128 + lit) : (1 + lit));
            }
        }
    }
}

static void make_synth_heightmap_16(uint8_t hmap[256])
{
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 16; ++j) {
            double dx = (double)(j - 7.5);
            double dy = (double)(i - 7.5);
            double r = sqrt(dx * dx + dy * dy);
            double h = (r < 3.5) ? 0.0 : ((r - 3.5) * 14.0);
            if (h > 108.0) h = 108.0;
            hmap[i * 16 + j] = (uint8_t)llround(h);
        }
    }
}

static int load_bbm_64(const d64_hog_t *hog, const char *name, uint8_t out64[4096],
                       uint8_t out_pal[768], int *out_trans_idx, int want_cutout)
{
    size_t rlen = 0;
    d64_bbm_image_t img;
    if (!hog || !hog->file_data || !name || !name[0])
        return -1;
    const uint8_t *raw = d64_hog_find(hog, name, &rlen);
    if (!raw || rlen == 0u)
        return -1;
    int rc = d64_bbm_decode(raw, rlen, &img);
    if (rc != 0 || img.width == 0 || img.height == 0 || !img.pixels) {
        d64_bbm_free(&img);
        return -1;
    }
    memcpy(out_pal, img.pal_rgb, 768u);
    for (unsigned y = 0; y < 64u; ++y) {
        unsigned sy = (y * img.height) / 64u;
        for (unsigned x = 0; x < 64u; ++x) {
            unsigned sx = (x * img.width) / 64u;
            out64[y * 64u + x] = img.pixels[sy * img.width + sx];
        }
    }
    if (out_trans_idx) {
        *out_trans_idx = (want_cutout && img.masking == 2u && img.transparent_color < 256u)
                             ? (int)img.transparent_color
                             : -1;
    }
    d64_bbm_free(&img);
    return 0;
}

static int load_bbm_height16(const d64_hog_t *hog, const char *name, uint8_t hmap[256])
{
    size_t rlen = 0;
    d64_bbm_image_t img;
    if (!hog || !hog->file_data || !name || !name[0])
        return -1;
    const uint8_t *raw = d64_hog_find(hog, name, &rlen);
    if (!raw || rlen == 0u)
        return -1;
    int rc = d64_bbm_decode(raw, rlen, &img);
    if (rc != 0 || img.width == 0 || img.height == 0 || !img.pixels) {
        d64_bbm_free(&img);
        return -1;
    }
    for (unsigned y = 0; y < 16u; ++y) {
        unsigned sy = (y * img.height) / 16u;
        for (unsigned x = 0; x < 16u; ++x) {
            unsigned sx = (x * img.width) / 16u;
            hmap[y * 16u + x] = img.pixels[sy * img.width + sx];
        }
    }
    d64_bbm_free(&img);
    return 0;
}

static int find_eclip_for_tmap(const d64_pig_tables_t *tbl, uint16_t tmap)
{
    if (!tbl) return -1;
    for (uint32_t e = 0u; e < tbl->neffects; ++e) {
        const d64_pig_effect_t *ef = &tbl->effects[e];
        int is_event_target = 0;
        if (ef->changing_wall_texture != (int16_t)tmap)
            continue;
        if (ef->play_time <= 0 || ef->num_frames <= 1 || (ef->flags & 7u) != 0u)
            continue;
        for (uint32_t s = 0u; s < tbl->neffects; ++s) {
            const d64_pig_effect_t *src = &tbl->effects[s];
            if (src->num_frames <= 0 || src->changing_wall_texture < 0)
                continue;
            if (src->dest_eclip == (int32_t)e || src->crit_clip == (int32_t)e) {
                is_event_target = 1;
                break;
            }
        }
        if (is_event_target)
            continue;
        return (int)e;
    }
    return -1;
}

static int find_destructible_dest_tmap(const d64_pig_tables_t *tbl, uint16_t tmap2)
{
    uint16_t slot;
    if (!tbl || tmap2 == 0u)
        return -1;
    slot = (uint16_t)(tmap2 & 0x3fffu);
    if (slot == 0u)
        return -1;
    for (uint32_t e = 0u; e < tbl->neffects; ++e) {
        const d64_pig_effect_t *ef = &tbl->effects[e];
        if (ef->changing_wall_texture == (int16_t)slot &&
            ef->dest_bm_num >= 0 &&
            (ef->flags & 2u) == 0u)
            return (int)ef->dest_bm_num;
    }
    if (slot < tbl->ntmaps && tbl->tmap_destroyed[slot] >= 0)
        return (int)tbl->tmap_destroyed[slot];
    return -1;
}

static int find_or_add_mat(mat_key_t *mats, uint16_t *nmats, const d64_pig_tables_t *tbl,
                           uint16_t tmap1, uint16_t tmap2, int allow_eclip)
{
    for (uint16_t i = 0; i < *nmats; ++i) {
        if (mats[i].is_base && mats[i].tmap1 == tmap1 && mats[i].tmap2 == tmap2)
            return (int)i;
    }

    int e1 = (allow_eclip && tbl) ? find_eclip_for_tmap(tbl, tmap1) : -1;
    int e2 = (allow_eclip && tbl && (tmap2 & 0x3fffu) != 0u)
                 ? find_eclip_for_tmap(tbl, (uint16_t)(tmap2 & 0x3fffu)) : -1;

    if ((e1 >= 0 || e2 >= 0) && (uint32_t)(*nmats) + 4u <= D64_MAX_MATERIALS) {
        const d64_pig_effect_t *ef = (e1 >= 0) ? &tbl->effects[e1] : &tbl->effects[e2];
        int play_ticks = (int)(((int64_t)ef->play_time * 30) >> 16);
        int at = play_ticks / 4;
        if (at < 2) at = 2;
        if (at > 12) at = 12;

        uint16_t base = *nmats;
        *nmats = (uint16_t)(base + 4u);
        for (unsigned k = 0u; k < 4u; ++k) {
            mat_key_t *mk = &mats[base + k];
            memset(mk, 0, sizeof(*mk));
            mk->tmap1      = tmap1;
            mk->tmap2      = tmap2;
            mk->anim_count = (k == 0u) ? 4u : 1u;
            mk->anim_ticks = (k == 0u) ? (uint8_t)at : 1u;
            mk->is_base    = (k == 0u) ? 1u : 0u;
            if (e1 >= 0) {
                int nf = tbl->effects[e1].num_frames;
                if (nf > 30) nf = 30;
                int fi = (int)((k * (unsigned)(nf - 1)) / 3u);
                mk->bm1_override = tbl->effects[e1].frames[fi];
            }
            if (e2 >= 0) {
                int nf = tbl->effects[e2].num_frames;
                if (nf > 30) nf = 30;
                int fi = (int)((k * (unsigned)(nf - 1)) / 3u);
                mk->bm2_override = tbl->effects[e2].frames[fi];
            }
        }
        return (int)base;
    }

    if (*nmats >= D64_MAX_MATERIALS)
        return 0;
    mat_key_t *mk = &mats[*nmats];
    memset(mk, 0, sizeof(*mk));
    mk->tmap1      = tmap1;
    mk->tmap2      = tmap2;
    mk->anim_count = 1u;
    mk->anim_ticks = 1u;
    mk->is_base    = 1u;
    return (int)((*nmats)++);
}

static int cook_level(uint16_t level_idx, const d64_hog_t *hog, const d64_rdl_mine_t *mine,
                      const d64_rdl_game_t *game, const d64_pig_t *pig,
                      const d64_pig_tables_t *tbl, const uint8_t pal_rgb[768])
{
    uint16_t nsegs = mine->nsegs;
    if (nsegs > D64_MAX_SEGS) nsegs = D64_MAX_SEGS;

    /* Dynamic host arrays for cooking (1x1 wall quads + doors + 16 exterior terrain parts). */
    uint32_t max_batches = (uint32_t)nsegs * 6u;
    uint32_t max_parts   = (uint32_t)nsegs * 6u + D64_MAX_DOORS + 32u;
    uint32_t max_verts   = (uint32_t)nsegs * 24u + D64_MAX_DOORS * 4u + 512u;
    uint32_t max_indices = (uint32_t)nsegs * 36u + D64_MAX_DOORS * 6u + 2048u;
    uint32_t max_portals = (uint32_t)nsegs * 6u;
    uint32_t max_coll    = (uint32_t)nsegs * 12u;

    d64_seg_t          *segs    = (d64_seg_t *)calloc(nsegs, sizeof(*segs));
    d64_seg_batch_t    *batches = (d64_seg_batch_t *)calloc(max_batches, sizeof(*batches));
    d64_gpu_part_t     *parts   = (d64_gpu_part_t *)calloc(max_parts, sizeof(*parts));
    d64_gpu_vtx_t      *verts   = (d64_gpu_vtx_t *)calloc(max_verts, sizeof(*verts));
    uint8_t            *indices = (uint8_t *)calloc(max_indices, 1);
    d64_portal_t       *portals = (d64_portal_t *)calloc(max_portals, sizeof(*portals));
    d64_coll_tri_t     *coll    = (d64_coll_tri_t *)calloc(max_coll, sizeof(*coll));
    d64_entity_spawn_t  robots[D64_MAX_ROBOTS];
    d64_entity_spawn_t  items[D64_MAX_ITEMS];
    d64_door_spawn_t    doors[D64_MAX_DOORS];
    uint16_t            door_tmap1[D64_MAX_DOORS];
    uint16_t            door_tmap2[D64_MAX_DOORS];
    uint8_t             door_has_tex[D64_MAX_DOORS];
    uint8_t             door_clip[D64_MAX_DOORS];
    uint8_t             door_needs_quad[D64_MAX_DOORS];
    d64_matcen_spawn_t  matcens[8];
    d64_panel_t         panels[D64_MAX_PANELS];
    d64_trig_spawn_t    triggers[D64_MAX_TRIGGERS];
    mat_key_t           mats[D64_MAX_MATERIALS];
    uint16_t            nmats = 0;

    memset(door_tmap1, 0, sizeof(door_tmap1));
    memset(door_tmap2, 0, sizeof(door_tmap2));
    memset(door_has_tex, 0, sizeof(door_has_tex));
    memset(door_clip, 0xff, sizeof(door_clip));
    memset(door_needs_quad, 0, sizeof(door_needs_quad));
    memset(panels, 0, sizeof(panels));
    memset(triggers, 0, sizeof(triggers));

    uint32_t nbatches = 0, nparts = 0, nverts = 0, nindices = 0;
    uint32_t nportals = 0, ncoll = 0;
    uint16_t nrobots = 0, nitems = 0, ndoors = 0, nmatcens = 0, npanels = 0, ntriggers = 0, nstill_bots = 0;

    int16_t lvl_min[3] = { 32767, 32767, 32767 };
    int16_t lvl_max[3] = { -32768, -32768, -32768 };

    /* Collect portal doors, blastable walls, illusory walls, and open/closed portals from RDL walls + mine.
     * Solid-wall WALL_OVERLAY switches live in triggers[] + panels[] without consuming door slots. */
    for (uint16_t si = 0; si < nsegs; ++si) {
        const d64_rdl_seg_t *s = &mine->segs[si];
        for (int side = 0; side < 6; ++side) {
            uint16_t child = s->children[side];
            uint8_t wnum = s->sides[side].wall_num;
            if (wnum == D64_RDL_WALL_NONE)
                continue;
            const d64_rdl_wall_t *gw = (game && wnum < game->nwalls) ? &game->walls[wnum] : NULL;
            uint16_t partner_seg = (child < nsegs) ? child : 0xffffu;
            /* Skip solid sides (no child segment); solid-wall switches are emitted in triggers[] + panels[]. */
            if (partner_seg == 0xffffu)
                continue;

            /* Find existing record for undirected (si, partner_seg) pair (or same seg+side). */
            int existing = -1;
            for (uint16_t d = 0; d < ndoors; ++d) {
                if (partner_seg != 0xffffu) {
                    if ((doors[d].seg0 == si && doors[d].seg1 == partner_seg) ||
                        (doors[d].seg0 == partner_seg && doors[d].seg1 == si)) {
                        existing = (int)d;
                        break;
                    }
                } else if (doors[d].seg0 == si && doors[d].side0 == (uint8_t)side) {
                    existing = (int)d;
                    break;
                }
            }

            int is_wall_anim = (gw && tbl && gw->clip_num < tbl->nwall_anims &&
                                tbl->wall_anims[gw->clip_num].num_frames > 1 &&
                                s->sides[side].has_tex);
            d64_door_spawn_t *dr = NULL;
            uint16_t cur_di = 0u;
            if (existing >= 0) {
                cur_di = (uint16_t)existing;
                dr = &doors[existing];
                if (door_clip[existing] == 0xffu &&
                    ((door_tmap2[existing] == 0u && s->sides[side].tmap2 != 0u) ||
                     (!door_has_tex[existing] && s->sides[side].has_tex))) {
                    door_tmap1[existing] = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                    door_tmap2[existing] = s->sides[side].tmap2;
                    door_has_tex[existing] = s->sides[side].has_tex;
                    for (int c = 0; c < 4; ++c) {
                        const d64_rdl_vert_t *rv = &mine->verts[s->verts[k_side_verts[side][c]]];
                        dr->verts[c][0] = (int16_t)D64_RDL_F2I(rv->x);
                        dr->verts[c][1] = (int16_t)D64_RDL_F2I(rv->y);
                        dr->verts[c][2] = (int16_t)D64_RDL_F2I(rv->z);
                        if (s->sides[side].has_tex) {
                            dr->uv[c][0] = (int16_t)(s->sides[side].uvls[c].u / 2);
                            dr->uv[c][1] = (int16_t)(s->sides[side].uvls[c].v / 2);
                        } else {
                            dr->uv[c][0] = (c == 1 || c == 2) ? 1024 : 0;
                            dr->uv[c][1] = (c == 2 || c == 3) ? 1024 : 0;
                        }
                    }
                    recenter_quad_uv(dr->uv);
                }
            } else {
                if (ndoors >= D64_MAX_DOORS)
                    continue;
                int32_t cx = 0, cy = 0, cz = 0;
                int16_t dmin[3] = { 32767, 32767, 32767 }, dmax[3] = { -32768, -32768, -32768 };
                for (int c = 0; c < 4; ++c) {
                    const d64_rdl_vert_t *rv = &mine->verts[s->verts[k_side_verts[side][c]]];
                    int16_t vx = (int16_t)D64_RDL_F2I(rv->x);
                    int16_t vy = (int16_t)D64_RDL_F2I(rv->y);
                    int16_t vz = (int16_t)D64_RDL_F2I(rv->z);
                    cx += vx; cy += vy; cz += vz;
                    if (vx < dmin[0]) dmin[0] = vx;
                    if (vx > dmax[0]) dmax[0] = vx;
                    if (vy < dmin[1]) dmin[1] = vy;
                    if (vy > dmax[1]) dmax[1] = vy;
                    if (vz < dmin[2]) dmin[2] = vz;
                    if (vz > dmax[2]) dmax[2] = vz;
                }
                uint16_t di = ndoors++;
                cur_di = di;
                dr = &doors[di];
                memset(dr, 0, sizeof(*dr));
                dr->seg0 = si;
                dr->seg1 = partner_seg;
                dr->side0 = (uint8_t)side;
                dr->side1 = 0xffu;
                if (partner_seg != 0xffffu) {
                    for (int os = 0; os < 6; ++os) {
                        if (mine->segs[partner_seg].children[os] == si) {
                            dr->side1 = (uint8_t)os;
                            break;
                        }
                    }
                }
                dr->wall_type = gw ? gw->type : D64_WALL_DOOR;
                dr->center[0] = (int16_t)(cx / 4);
                dr->center[1] = (int16_t)(cy / 4);
                dr->center[2] = (int16_t)(cz / 4);
                dr->half_extents[0] = (int16_t)((dmax[0] - dmin[0]) / 2 + 2);
                dr->half_extents[1] = (int16_t)((dmax[1] - dmin[1]) / 2 + 2);
                dr->half_extents[2] = (int16_t)((dmax[2] - dmin[2]) / 2 + 2);
                dr->anim_count = 1u;
                door_tmap1[di] = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                door_tmap2[di] = s->sides[side].tmap2;
                door_has_tex[di] = s->sides[side].has_tex;
                dr->hp = (dr->wall_type == D64_WALL_BLASTABLE) ? 60 : 0;
                dr->initial_open = (dr->wall_type == D64_WALL_OPEN || dr->wall_type == D64_WALL_ILLUSION) ? 1u : 0u;
                dr->part_idx = 0xffffu;
                for (int c = 0; c < 4; ++c) {
                    const d64_rdl_vert_t *rv = &mine->verts[s->verts[k_side_verts[side][c]]];
                    dr->verts[c][0] = (int16_t)D64_RDL_F2I(rv->x);
                    dr->verts[c][1] = (int16_t)D64_RDL_F2I(rv->y);
                    dr->verts[c][2] = (int16_t)D64_RDL_F2I(rv->z);
                    if (s->sides[side].has_tex) {
                        dr->uv[c][0] = (int16_t)(s->sides[side].uvls[c].u / 2);
                        dr->uv[c][1] = (int16_t)(s->sides[side].uvls[c].v / 2);
                    } else {
                        dr->uv[c][0] = (c == 1 || c == 2) ? 1024 : 0;
                        dr->uv[c][1] = (c == 2 || c == 3) ? 1024 : 0;
                    }
                }
                recenter_quad_uv(dr->uv);
            }

            /* Merge wall key flags, locked flags, triggers, WallAnims clip, and reactor control links. */
            if (gw) {
                if (tbl && gw->clip_num < tbl->nwall_anims) {
                    const d64_pig_wall_anim_t *wa = &tbl->wall_anims[gw->clip_num];
                    if ((wa->flags & D64_PIG_WCF_HIDDEN) != 0)
                        dr->d2_flags |= D64_DOOR_FLAG_HIDDEN;
                    if (is_wall_anim && door_clip[cur_di] == 0xffu &&
                        dr->wall_type != D64_WALL_OPEN && dr->wall_type != D64_WALL_ILLUSION) {
                        door_clip[cur_di]  = gw->clip_num;
                        door_tmap1[cur_di] = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                        door_tmap2[cur_di] = s->sides[side].tmap2;
                        door_has_tex[cur_di] = 1u;
                    }
                }
                if (gw->keys & D64_RDL_WKEY_BLUE) dr->key_flags |= D64_KEY_BLUE;
                if (gw->keys & D64_RDL_WKEY_GOLD) dr->key_flags |= D64_KEY_GOLD;
                if (gw->keys & D64_RDL_WKEY_RED)  dr->key_flags |= D64_KEY_RED;
                if (gw->flags & D64_RDL_WFLAG_DOOR_AUTO)   dr->key_flags |= D64_DOOR_FLAG_AUTO;
                if (gw->flags & D64_RDL_WFLAG_DOOR_LOCKED) dr->key_flags |= D64_DOOR_FLAG_LOCKED;
                if (gw->type == D64_WALL_CLOSED || gw->type == D64_WALL_CLOAKED)
                    dr->key_flags |= D64_DOOR_FLAG_LOCKED;
                if (gw->type == D64_WALL_CLOAKED)
                    dr->d2_flags |= D64_DOOR_FLAG_CLOAKED;
                if (tbl && tbl->ntmaps > 0u && s->sides[side].has_tex) {
                    uint16_t wt1 = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                    uint16_t wt2 = (uint16_t)(s->sides[side].tmap2 & 0x3fffu);
                    if ((wt1 < tbl->ntmaps && (tbl->tmap_flags[wt1] & 0x04u)) ||
                        (wt2 > 0u && wt2 < tbl->ntmaps && (tbl->tmap_flags[wt2] & 0x04u))) {
                        dr->d2_flags |= D64_DOOR_FLAG_FORCEFIELD;
                        if (gw->type != D64_WALL_OPEN && dr->wall_type != D64_WALL_OPEN)
                            dr->key_flags |= D64_DOOR_FLAG_LOCKED;
                    }
                }
                if (gw->flags & D64_RDL_WFLAG_DOOR_OPENED) dr->initial_open = 1u;
                if (gw->type == D64_WALL_BLASTABLE && dr->hp == 0) dr->hp = 60;
                if (gw->trigger != 0xffu && gw->trigger < game->ntriggers) {
                    const d64_rdl_trigger_t *tr = &game->triggers[gw->trigger];
                    if ((tr->is_d2 && tr->type == D64_TACT_SECRET_EXIT) ||
                        (!tr->is_d2 && (tr->flags & D64_RDL_TFLAG_SECRET_EXIT))) {
                        dr->trig_kind = D64_TRIG_SECRET_EXIT;
                        dr->key_flags |= D64_DOOR_FLAG_EXIT_TRIG;
                    } else if ((tr->is_d2 && tr->type == D64_TACT_EXIT) ||
                               (!tr->is_d2 && (tr->flags & D64_RDL_TFLAG_EXIT))) {
                        dr->trig_kind = D64_TRIG_EXIT;
                        dr->key_flags |= D64_DOOR_FLAG_EXIT_TRIG;
                    }
                }
            }
        }
    }

    /* Bind reactor-controlled doors, mark trigger-controlled doors (unlock_mask != 0 suppresses auto-close),
     * and flag WALL_OPEN portals targeted by CLOSE_WALL / ILLUSORY_WALL / ILLUSION_ON so quads are baked. */
    if (game) {
        for (uint16_t d = 0; d < ndoors; ++d) {
            d64_door_spawn_t *dr = &doors[d];
            for (uint16_t k = 0; k < game->rctrl_nlinks; ++k) {
                if ((dr->seg0 == (uint16_t)game->rctrl_seg[k] && dr->side0 == (uint8_t)game->rctrl_side[k]) ||
                    (dr->seg1 == (uint16_t)game->rctrl_seg[k] && dr->side1 == (uint8_t)game->rctrl_side[k])) {
                    dr->key_flags |= D64_DOOR_FLAG_REACTOR | D64_DOOR_FLAG_LOCKED;
                }
            }
            for (uint16_t ti = 0; ti < game->ntriggers; ++ti) {
                const d64_rdl_trigger_t *tr = &game->triggers[ti];
                int is_door_ctrl = tr->is_d2
                    ? (tr->type == D64_TACT_OPEN_DOOR || tr->type == D64_TACT_UNLOCK_DOOR || tr->type == D64_TACT_OPEN_WALL)
                    : ((tr->flags & D64_RDL_TFLAG_CONTROL_DOORS) != 0u);
                int needs_quad = tr->is_d2
                    ? (tr->type == D64_TACT_CLOSE_WALL || tr->type == D64_TACT_ILLUSORY_WALL || tr->type == D64_TACT_ILLUSION_ON)
                    : ((tr->flags & D64_RDL_TFLAG_ILLUSION_ON) != 0u);
                if (!is_door_ctrl && !needs_quad)
                    continue;
                for (uint16_t k = 0; k < tr->num_links; ++k) {
                    if ((dr->seg0 == (uint16_t)tr->seg[k] && dr->side0 == (uint8_t)tr->side[k]) ||
                        (dr->seg1 == (uint16_t)tr->seg[k] && dr->side1 == (uint8_t)tr->side[k])) {
                        if (is_door_ctrl)
                            dr->unlock_mask |= 1u;
                        if (needs_quad)
                            door_needs_quad[d] = 1u;
                    }
                }
            }
        }
    }

    /* Cook each segment's bounds, portals, collision tris, and material-grouped 1x1 RSP quads.
     * Un-subdivided 1x1 wall quads share exact integer int16_t segment corners (zero seams),
     * with lossless modulo-1024 UV recentering. */
    uint16_t spawn_seg = 0;
    int32_t spawn_pos[3] = { 0, 0, 0 };
    int32_t spawn_orient[9] = { 65536, 0, 0, 0, 65536, 0, 0, 0, 65536 };
    uint32_t off_segs = 0, off_batches = 0, off_parts = 0, off_verts = 0;
    uint32_t off_indices = 0, off_portals = 0, off_coll = 0;
    uint32_t off_robots = 0, off_items = 0, off_doors = 0, off_matcens = 0, off_panels = 0, off_triggers = 0;
    uint32_t total_lvl = 0;

    typedef struct {
        d64_panel_t p;
        uint8_t     is_switch;
    } cand_panel_t;
    uint32_t max_cand_panels = (uint32_t)nsegs * 6u + 1u;
    cand_panel_t *cand_panels = (cand_panel_t *)calloc(max_cand_panels, sizeof(*cand_panels));
    uint32_t ncand_panels = 0u;

    nbatches = 0; nparts = 0; nverts = 0; nindices = 0;
    nportals = 0; ncoll = 0;
    nrobots = 0; nitems = 0; nmatcens = 0; npanels = 0; ntriggers = 0; nstill_bots = 0;
    lvl_min[0] = lvl_min[1] = lvl_min[2] = 32767;
    lvl_max[0] = lvl_max[1] = lvl_max[2] = -32768;
    for (uint16_t d = 0; d < ndoors; ++d)
        doors[d].part_idx = 0xffffu;

    for (uint16_t si = 0; si < nsegs; ++si) {
        const d64_rdl_seg_t *s = &mine->segs[si];
        d64_seg_t *out = &segs[si];
        int16_t sv[8][3];
        double cx = 0, cy = 0, cz = 0;
        int16_t smin[3] = { 32767, 32767, 32767 }, smax[3] = { -32768, -32768, -32768 };

        for (int vi = 0; vi < 8; ++vi) {
            const d64_rdl_vert_t *rv = &mine->verts[s->verts[vi]];
            sv[vi][0] = (int16_t)D64_RDL_F2I(rv->x);
            sv[vi][1] = (int16_t)D64_RDL_F2I(rv->y);
            sv[vi][2] = (int16_t)D64_RDL_F2I(rv->z);
            cx += sv[vi][0]; cy += sv[vi][1]; cz += sv[vi][2];
            for (int k = 0; k < 3; ++k) {
                if (sv[vi][k] < smin[k]) smin[k] = sv[vi][k];
                if (sv[vi][k] > smax[k]) smax[k] = sv[vi][k];
                if (sv[vi][k] < lvl_min[k]) lvl_min[k] = sv[vi][k];
                if (sv[vi][k] > lvl_max[k]) lvl_max[k] = sv[vi][k];
            }
        }
        cx /= 8.0; cy /= 8.0; cz /= 8.0;
        double max_r2 = 0.0;
        for (int vi = 0; vi < 8; ++vi) {
            double dx = sv[vi][0] - cx, dy = sv[vi][1] - cy, dz = sv[vi][2] - cz;
            double r2 = dx * dx + dy * dy + dz * dz;
            if (r2 > max_r2) max_r2 = r2;
        }
        out->sphere_center[0] = (int16_t)llround(cx);
        out->sphere_center[1] = (int16_t)llround(cy);
        out->sphere_center[2] = (int16_t)llround(cz);
        out->sphere_radius = (uint16_t)ceil(sqrt(max_r2));
        for (int k = 0; k < 3; ++k) {
            out->aabb_min[k] = smin[k];
            out->aabb_max[k] = smax[k];
        }
        for (int side = 0; side < 6; ++side) {
            uint16_t ch = s->children[side];
            out->children[side] = (ch < nsegs) ? ch : 0xffffu;
        }
        out->static_light = s->static_light;
        out->flags = 0u;
        if (s->special == 1u) out->flags |= D64_SEG_FLAG_FUELCEN;
        else if (s->special == 2u) out->flags |= D64_SEG_FLAG_REPAIR;
        else if (s->special == 3u) out->flags |= D64_SEG_FLAG_CNTRLCEN;
        else if (s->special == 4u) out->flags |= D64_SEG_FLAG_MATCEN;
        out->batch_first = (uint16_t)nbatches;
        out->portal_first = (uint16_t)nportals;
        out->coll_first = (uint16_t)ncoll;

        /* 1. Portals for open / door-bearing sides with valid neighbor. */
        for (int side = 0; side < 6; ++side) {
            uint16_t ch = s->children[side];
            if (ch >= nsegs) continue;
            uint8_t door_idx = 0xffu;
            for (uint16_t d = 0; d < ndoors; ++d) {
                if ((doors[d].seg0 == si && doors[d].seg1 == ch) ||
                    (doors[d].seg0 == ch && doors[d].seg1 == si)) {
                    door_idx = (uint8_t)d;
                    break;
                }
            }
            d64_portal_t *pt = &portals[nportals++];
            pt->neighbor_seg = ch;
            pt->side = (uint8_t)side;
            pt->door_idx = door_idx;
            for (int c = 0; c < 4; ++c) {
                int lv = k_side_verts[side][c];
                pt->verts[c][0] = sv[lv][0];
                pt->verts[c][1] = sv[lv][1];
                pt->verts[c][2] = sv[lv][2];
            }
            /* Compute inward-pointing unit normal in Q2.14. */
            double ax = pt->verts[1][0] - pt->verts[0][0];
            double ay = pt->verts[1][1] - pt->verts[0][1];
            double az = pt->verts[1][2] - pt->verts[0][2];
            double bx = pt->verts[2][0] - pt->verts[0][0];
            double by = pt->verts[2][1] - pt->verts[0][1];
            double bz = pt->verts[2][2] - pt->verts[0][2];
            double nx = ay * bz - az * by;
            double ny = az * bx - ax * bz;
            double nz = ax * by - ay * bx;
            double len = sqrt(nx * nx + ny * ny + nz * nz);
            if (len < 1e-6) { nx = 0; ny = 0; nz = 1; len = 1; }
            nx /= len; ny /= len; nz /= len;
            double to_cx = cx - pt->verts[0][0];
            double to_cy = cy - pt->verts[0][1];
            double to_cz = cz - pt->verts[0][2];
            if (nx * to_cx + ny * to_cy + nz * to_cz < 0.0) {
                nx = -nx; ny = -ny; nz = -nz;
            }
            pt->plane_n[0] = (int16_t)llround(nx * 16384.0);
            pt->plane_n[1] = (int16_t)llround(ny * 16384.0);
            pt->plane_n[2] = (int16_t)llround(nz * 16384.0);
            pt->plane_d = (int32_t)pt->plane_n[0] * pt->verts[0][0] +
                          (int32_t)pt->plane_n[1] * pt->verts[0][1] +
                          (int32_t)pt->plane_n[2] * pt->verts[0][2];
        }
        out->portal_count = (uint16_t)(nportals - out->portal_first);

        /* 2. Solid sides -> group by material into RSP parts & emit collision tris.
         * Destructible display/monitor/switch/light sides get their own dedicated single-quad batch. */
        int side_mat[6];
        int side_dest_tmap[6];
        uint8_t side_dest_is_t1[6];
        uint8_t side_dest_lit[6];
        int side_is_switch[6];
        for (int side = 0; side < 6; ++side) {
            uint16_t ch = s->children[side];
            int is_solid = (ch >= nsegs);
            side_dest_tmap[side] = -1;
            side_dest_is_t1[side] = 0u;
            side_dest_lit[side] = 0u;
            side_is_switch[side] = 0;
            if (!is_solid) {
                side_mat[side] = -1;
                continue;
            }
            uint16_t mt1 = 0u, mt2 = 0u;
            if (s->sides[side].has_tex) {
                mt1 = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                mt2 = s->sides[side].tmap2;
                int dt = find_destructible_dest_tmap(tbl, mt2);
                if (dt >= 0) {
                    uint16_t s2 = (uint16_t)(mt2 & 0x3fffu);
                    side_dest_tmap[side] = dt;
                    side_dest_is_t1[side] = 0u;
                    if (tbl && s2 < D64_MAX_TMAPS && tbl->tmap_lit[s2])
                        side_dest_lit[side] = 1u;
                } else {
                    dt = find_destructible_dest_tmap(tbl, mt1);
                    if (dt >= 0) {
                        side_dest_tmap[side] = dt;
                        side_dest_is_t1[side] = 1u;
                        if (tbl && mt1 < D64_MAX_TMAPS && tbl->tmap_lit[mt1])
                            side_dest_lit[side] = 1u;
                    }
                }
            }
            if (game && s->sides[side].wall_num != D64_RDL_WALL_NONE &&
                s->sides[side].wall_num < game->nwalls) {
                const d64_rdl_wall_t *gw = &game->walls[s->sides[side].wall_num];
                if (gw->trigger != 0xffu && gw->trigger < game->ntriggers)
                    side_is_switch[side] = 1;
            }
            side_mat[side] = find_or_add_mat(mats, &nmats, tbl, mt1, mt2, 1);
        }

        int visited_side[6] = { 0 };
        for (int s0 = 0; s0 < 6; ++s0) {
            if (side_mat[s0] < 0 || visited_side[s0])
                continue;
            int mat_id = side_mat[s0];
            int is_panel_batch = (side_dest_tmap[s0] >= 0);
            uint32_t batch_part_first = nparts;
            uint32_t v_first = nverts;
            uint32_t i_first = nindices;
            uint32_t local_v = 0;
            uint32_t local_t = 0;

            for (int side = s0; side < 6; ++side) {
                if (side_mat[side] != mat_id) continue;
                if (is_panel_batch && side != s0) continue;
                if (!is_panel_batch && side_dest_tmap[side] >= 0) continue;
                visited_side[side] = 1;

                /* 4 corners for this 1x1 quad sharing exact integer segment vertices. */
                int16_t qpos[4][3];
                int16_t quv[4][2];
                uint8_t qlum[4];
                for (int c = 0; c < 4; ++c) {
                    int lv = k_side_verts[side][c];
                    qpos[c][0] = sv[lv][0];
                    qpos[c][1] = sv[lv][1];
                    qpos[c][2] = sv[lv][2];
                    qlum[c] = light_byte(s->sides[side].has_tex ? s->sides[side].uvls[c].light : 24576u);
                    /* D1 raw UV is 5.11 (2048 = 1 repeat); rsp_d3gpu uses 1/1024 repeat (1024 = 1 repeat). */
                    if (s->sides[side].has_tex) {
                        quv[c][0] = (int16_t)(s->sides[side].uvls[c].u / 2);
                        quv[c][1] = (int16_t)(s->sides[side].uvls[c].v / 2);
                    } else {
                        quv[c][0] = (c == 1 || c == 2) ? 1024 : 0;
                        quv[c][1] = (c == 2 || c == 3) ? 1024 : 0;
                    }
                }
                recenter_quad_uv(quv);

                /* Check geometric normal vs segment center to guarantee inward winding. */
                double e1x = qpos[1][0] - qpos[0][0], e1y = qpos[1][1] - qpos[0][1], e1z = qpos[1][2] - qpos[0][2];
                double e2x = qpos[2][0] - qpos[0][0], e2y = qpos[2][1] - qpos[0][1], e2z = qpos[2][2] - qpos[0][2];
                double nx = e1y * e2z - e1z * e2y;
                double ny = e1z * e2x - e1x * e2z;
                double nz = e1x * e2y - e1y * e2x;
                double nlen = sqrt(nx * nx + ny * ny + nz * nz);
                if (nlen < 1e-6) continue;
                double to_cx = cx - qpos[0][0], to_cy = cy - qpos[0][1], to_cz = cz - qpos[0][2];
                int inward_pos = (nx * to_cx + ny * to_cy + nz * to_cz) >= 0.0;

                if (local_t > 0u &&
                    (local_v + 4u > D64_GPU_PART_VERTS || local_t + 2u > D64_GPU_PART_TRIS)) {
                    d64_gpu_part_t *pt = &parts[nparts++];
                    pt->vtx_first = (uint16_t)v_first;
                    pt->vtx_count = (uint16_t)local_v;
                    pt->idx_first = (uint16_t)i_first;
                    pt->tri_count = (uint16_t)local_t;
                    v_first = nverts;
                    i_first = nindices;
                    local_v = 0u;
                    local_t = 0u;
                }

                uint8_t base_v = (uint8_t)local_v;
                for (int c = 0; c < 4; ++c) {
                    d64_gpu_vtx_t *gv = &verts[nverts++];
                    uint8_t lum = qlum[c];
                    gv->x   = qpos[c][0];
                    gv->y   = qpos[c][1];
                    gv->z   = qpos[c][2];
                    gv->pad = 0;
                    gv->s   = quv[c][0];
                    gv->t   = quv[c][1];
                    gv->rg  = (uint16_t)(((uint16_t)lum << 8) | lum);
                    gv->ba  = (uint16_t)(((uint16_t)lum << 8) | 0xffu);
                    local_v++;
                }

                /* Screen-space CCW when viewed from inside segment. */
                if (!inward_pos) {
                    indices[nindices++] = (uint8_t)(base_v + 0u);
                    indices[nindices++] = (uint8_t)(base_v + 1u);
                    indices[nindices++] = (uint8_t)(base_v + 2u);
                    indices[nindices++] = (uint8_t)(base_v + 0u);
                    indices[nindices++] = (uint8_t)(base_v + 2u);
                    indices[nindices++] = (uint8_t)(base_v + 3u);
                } else {
                    indices[nindices++] = (uint8_t)(base_v + 0u);
                    indices[nindices++] = (uint8_t)(base_v + 2u);
                    indices[nindices++] = (uint8_t)(base_v + 1u);
                    indices[nindices++] = (uint8_t)(base_v + 0u);
                    indices[nindices++] = (uint8_t)(base_v + 3u);
                    indices[nindices++] = (uint8_t)(base_v + 2u);
                }
                local_t += 2u;

                /* Precomputed solid-wall collision triangles (inward unit normal). */
                double inx = (inward_pos ? nx : -nx) / nlen;
                double iny = (inward_pos ? ny : -ny) / nlen;
                double inz = (inward_pos ? nz : -nz) / nlen;
                int16_t qn[3] = {
                    (int16_t)llround(inx * 16384.0),
                    (int16_t)llround(iny * 16384.0),
                    (int16_t)llround(inz * 16384.0)
                };
                int32_t qd = (int32_t)qn[0] * qpos[0][0] +
                             (int32_t)qn[1] * qpos[0][1] +
                             (int32_t)qn[2] * qpos[0][2];
                uint16_t t1_id = s->sides[side].has_tex ? (uint16_t)(s->sides[side].tmap1 & 0x3fffu) : 0u;
                uint16_t sflags = (uint16_t)side;
                if (tbl && tbl->ntmaps > 0u) {
                    if (t1_id < tbl->ntmaps && (tbl->tmap_flags[t1_id] & 0x01u))
                        sflags |= D64_COLL_FLAG_LAVA;
                } else if (t1_id == 333u || t1_id == 356u) {
                    sflags |= D64_COLL_FLAG_LAVA;
                }
                for (int t = 0; t < 2; ++t) {
                    d64_coll_tri_t *ct = &coll[ncoll++];
                    int c1 = (t == 0) ? 1 : 2;
                    int c2 = (t == 0) ? 2 : 3;
                    for (int k = 0; k < 3; ++k) {
                        ct->v0[k] = qpos[0][k];
                        ct->v1[k] = qpos[c1][k];
                        ct->v2[k] = qpos[c2][k];
                        ct->n[k]  = qn[k];
                    }
                    ct->d = qd;
                    ct->radius_pad = 0;
                    ct->side_flags = sflags;
                }
            }

            if (local_t > 0u) {
                d64_gpu_part_t *pt = &parts[nparts++];
                pt->vtx_first = (uint16_t)v_first;
                pt->vtx_count = (uint16_t)local_v;
                pt->idx_first = (uint16_t)i_first;
                pt->tri_count = (uint16_t)local_t;
            }
            if (nparts > batch_part_first) {
                uint16_t batch_idx = (uint16_t)nbatches;
                d64_seg_batch_t *sb = &batches[nbatches++];
                sb->material_id = (uint16_t)mat_id;
                sb->part_first = (uint16_t)batch_part_first;
                sb->part_count = (uint16_t)(nparts - batch_part_first);
                sb->flags = 0u;
                if (is_panel_batch && cand_panels && ncand_panels < max_cand_panels) {
                    uint16_t mt1 = s->sides[s0].has_tex ? (uint16_t)(s->sides[s0].tmap1 & 0x3fffu) : 0u;
                    uint16_t mt2 = s->sides[s0].has_tex ? s->sides[s0].tmap2 : 0u;
                    uint16_t dest_t1 = mt1;
                    uint16_t dest_t2 = mt2;
                    if (side_dest_is_t1[s0]) {
                        dest_t1 = (uint16_t)(side_dest_tmap[s0] & 0x3fffu);
                    } else {
                        dest_t2 = (uint16_t)(((uint16_t)side_dest_tmap[s0] & 0x3fffu) |
                                             (mt2 & 0xc000u));
                    }
                    uint16_t dest_mat = (uint16_t)find_or_add_mat(mats, &nmats, tbl, dest_t1, dest_t2, 0);
                    int32_t pcx = 0, pcy = 0, pcz = 0;
                    for (int c = 0; c < 4; ++c) {
                        int lv = k_side_verts[s0][c];
                        pcx += sv[lv][0];
                        pcy += sv[lv][1];
                        pcz += sv[lv][2];
                    }
                    cand_panel_t *cp = &cand_panels[ncand_panels++];
                    memset(cp, 0, sizeof(*cp));
                    cp->is_switch    = (uint8_t)side_is_switch[s0];
                    cp->p.seg        = si;
                    cp->p.batch_idx  = batch_idx;
                    cp->p.dest_mat   = dest_mat;
                    cp->p.side       = (uint8_t)s0;
                    cp->p.flags      = side_dest_lit[s0] ? (uint8_t)D64_PANEL_FLAG_LIGHT : 0u;
                    cp->p.center[0]  = (int16_t)(pcx / 4);
                    cp->p.center[1]  = (int16_t)(pcy / 4);
                    cp->p.center[2]  = (int16_t)(pcz / 4);
                }
            }
        }

        out->batch_count = (uint16_t)(nbatches - out->batch_first);
        out->coll_count  = (uint16_t)(ncoll - out->coll_first);
    }

    /* Prioritize WALL_OVERLAY shootable switch sides into panels[D64_MAX_PANELS] before regular panels. */
    if (cand_panels) {
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t ci = 0u; ci < ncand_panels && npanels < D64_MAX_PANELS; ++ci) {
                if ((pass == 0) != (cand_panels[ci].is_switch != 0u))
                    continue;
                panels[npanels++] = cand_panels[ci].p;
            }
        }
        free(cand_panels);
        cand_panels = NULL;
    }

    /* Bake door materials AFTER solid walls & panels so walls and exterior terrain/sky are never starved!
     * Choose the highest uniform frame cap (D64_DOOR_MAX_FRAMES=12 down to 3) that fits within 318 materials. */
    {
        /* First register non-WallAnim doors (fans, grates, illusions, forcefields, static walls). */
        for (uint16_t d = 0u; d < ndoors; ++d) {
            d64_door_spawn_t *dr = &doors[d];
            if (door_clip[d] != 0xffu)
                continue;
            if (dr->wall_type == D64_WALL_OPEN && !door_needs_quad[d])
                continue;
            dr->material_id = (uint16_t)find_or_add_mat(mats, &nmats, tbl, door_tmap1[d], door_tmap2[d], 1);
            dr->anim_mats[0] = dr->material_id;
            dr->anim_count = 1u;
        }
        /* Pick highest uniform frame cap <= D64_DOOR_MAX_FRAMES fitting in (D64_MAX_MATERIALS - 2). */
        unsigned best_cap = 3u;
        for (unsigned cap = D64_DOOR_MAX_FRAMES; cap >= 3u; --cap) {
            mat_key_t tmp_mats[D64_MAX_MATERIALS];
            uint16_t tmp_nmats = nmats;
            int fits = 1;
            memcpy(tmp_mats, mats, (size_t)nmats * sizeof(mat_key_t));
            for (uint16_t d = 0u; d < ndoors && fits; ++d) {
                uint8_t cn = door_clip[d];
                if (cn == 0xffu || !tbl || cn >= tbl->nwall_anims)
                    continue;
                const d64_pig_wall_anim_t *wa = &tbl->wall_anims[cn];
                int nf = wa->num_frames;
                if (nf > (int)D64_MAX_WCLIP_FRAMES) nf = (int)D64_MAX_WCLIP_FRAMES;
                if (nf <= 1) continue;
                unsigned fc = ((unsigned)nf <= cap) ? (unsigned)nf : cap;
                uint16_t base_t1 = door_tmap1[d];
                uint16_t base_t2 = door_tmap2[d];
                uint16_t base_rot = (uint16_t)(base_t2 & 0xc000u);
                for (unsigned k = 0u; k < fc; ++k) {
                    int fi = (fc > 1u) ? (int)((k * (unsigned)(nf - 1)) / (fc - 1u)) : 0;
                    int16_t ftmap = wa->frames[fi];
                    uint16_t ft1 = base_t1, ft2 = base_t2;
                    if (ftmap >= 0) {
                        if (wa->flags & D64_PIG_WCF_TMAP1) ft1 = (uint16_t)ftmap;
                        else ft2 = (uint16_t)(((uint16_t)ftmap & 0x3fffu) | base_rot);
                    }
                    int found = 0;
                    for (uint16_t mi = 0u; mi < tmp_nmats; ++mi) {
                        if (tmp_mats[mi].is_base && tmp_mats[mi].tmap1 == ft1 && tmp_mats[mi].tmap2 == ft2) {
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        if (tmp_nmats >= D64_MAX_MATERIALS - 2u) {
                            fits = 0;
                            break;
                        }
                        memset(&tmp_mats[tmp_nmats], 0, sizeof(mat_key_t));
                        tmp_mats[tmp_nmats].tmap1 = ft1;
                        tmp_mats[tmp_nmats].tmap2 = ft2;
                        tmp_mats[tmp_nmats].is_base = 1u;
                        tmp_nmats++;
                    }
                }
            }
            if (fits) {
                best_cap = cap;
                break;
            }
        }
        for (uint16_t d = 0u; d < ndoors; ++d) {
            d64_door_spawn_t *dr = &doors[d];
            uint8_t cn = door_clip[d];
            if (cn == 0xffu || !tbl || cn >= tbl->nwall_anims)
                continue;
            const d64_pig_wall_anim_t *wa = &tbl->wall_anims[cn];
            int nf = wa->num_frames;
            if (nf > (int)D64_MAX_WCLIP_FRAMES) nf = (int)D64_MAX_WCLIP_FRAMES;
            if (nf <= 1) continue;
            unsigned fc = ((unsigned)nf <= best_cap) ? (unsigned)nf : best_cap;
            uint16_t base_t1 = door_tmap1[d];
            uint16_t base_t2 = door_tmap2[d];
            uint16_t base_rot = (uint16_t)(base_t2 & 0xc000u);
            for (unsigned k = 0u; k < fc; ++k) {
                int fi = (fc > 1u) ? (int)((k * (unsigned)(nf - 1)) / (fc - 1u)) : 0;
                int16_t ftmap = wa->frames[fi];
                uint16_t ft1 = base_t1, ft2 = base_t2;
                if (ftmap >= 0) {
                    if (wa->flags & D64_PIG_WCF_TMAP1) ft1 = (uint16_t)ftmap;
                    else ft2 = (uint16_t)(((uint16_t)ftmap & 0x3fffu) | base_rot);
                }
                dr->anim_mats[k] = (uint16_t)find_or_add_mat(mats, &nmats, tbl, ft1, ft2, 0);
            }
            dr->anim_count  = (uint8_t)fc;
            dr->material_id = dr->anim_mats[0];
        }
    }

    /* Bake static world-space textured 4-corner portal quads for doors, fans/grates,
     * blastable walls, textured illusion forcefields, and WALL_OPEN portals targeted by CLOSE_WALL/ILLUSORY_WALL. */
    for (uint16_t d = 0; d < ndoors; ++d) {
        d64_door_spawn_t *dr = &doors[d];
        if (dr->wall_type == D64_WALL_OVERLAY)
            continue;
        if (dr->wall_type == D64_WALL_OPEN && !door_needs_quad[d])
            continue;
        const d64_rdl_side_t *ds = (dr->seg0 < nsegs && dr->side0 < 6u)
            ? &mine->segs[dr->seg0].sides[dr->side0] : NULL;
        const d64_rdl_side_t *ds1 = (dr->seg1 < nsegs && dr->side1 < 6u)
            ? &mine->segs[dr->seg1].sides[dr->side1] : NULL;
        if ((dr->wall_type == D64_WALL_ILLUSION || dr->wall_type == D64_WALL_OPEN) &&
            !(ds && ds->has_tex) && !(ds1 && ds1->has_tex))
            continue;
        if ((!ds || !ds->has_tex) && ds1 && ds1->has_tex)
            ds = ds1;
        if (nparts >= max_parts || nverts + 4u > max_verts || nindices + 6u > max_indices ||
            nparts >= 65535u || nverts + 4u > 65535u || nindices + 6u > 65535u) {
            continue;
        }

        int seamless = ((dr->d2_flags & D64_DOOR_FLAG_HIDDEN) != 0u) ||
                       (dr->wall_type == D64_WALL_BLASTABLE);
        uint8_t tr = 232u, tg = 232u, tb = 232u;
        if (seamless) {
            tr = 255u; tg = 255u; tb = 255u;
        } else if (dr->key_flags & D64_KEY_BLUE) {
            tr = 112u; tg = 192u; tb = 255u;
        } else if (dr->key_flags & D64_KEY_GOLD) {
            tr = 255u; tg = 232u; tb = 104u;
        } else if (dr->key_flags & D64_KEY_RED) {
            tr = 255u; tg = 112u; tb = 104u;
        } else if (dr->key_flags & D64_DOOR_FLAG_REACTOR) {
            tr = 255u; tg = 176u; tb = 96u;
        }

        uint32_t vf = nverts;
        uint32_t ifirst = nindices;
        for (int c = 0; c < 4; ++c) {
            d64_gpu_vtx_t *gv = &verts[nverts++];
            uint8_t lum = (ds && ds->has_tex) ? light_byte(ds->uvls[c].light) : 220u;
            if (!seamless && lum < 150u) lum = 150u;
            uint8_t vr = (uint8_t)(((uint32_t)tr * lum) / 255u);
            uint8_t vg = (uint8_t)(((uint32_t)tg * lum) / 255u);
            uint8_t vb = (uint8_t)(((uint32_t)tb * lum) / 255u);
            gv->x   = dr->verts[c][0];
            gv->y   = dr->verts[c][1];
            gv->z   = dr->verts[c][2];
            gv->pad = 0;
            gv->s   = dr->uv[c][0];
            gv->t   = dr->uv[c][1];
            gv->rg  = (uint16_t)(((uint16_t)vr << 8) | vg);
            gv->ba  = (uint16_t)(((uint16_t)vb << 8) | 0xffu);
        }
        indices[nindices++] = 0u;
        indices[nindices++] = 1u;
        indices[nindices++] = 2u;
        indices[nindices++] = 0u;
        indices[nindices++] = 2u;
        indices[nindices++] = 3u;

        dr->part_idx = (uint16_t)nparts;
        d64_gpu_part_t *pt = &parts[nparts++];
        pt->vtx_first = (uint16_t)vf;
        pt->vtx_count = 4u;
        pt->idx_first = (uint16_t)ifirst;
        pt->tri_count = 2u;
    }

    /* Extract genuine player spawn, robots, and items from rdl_game. */
    spawn_seg = 0;
    spawn_pos[0] = D64_I2F(segs[0].sphere_center[0]);
    spawn_pos[1] = D64_I2F(segs[0].sphere_center[1]);
    spawn_pos[2] = D64_I2F(segs[0].sphere_center[2]);
    spawn_orient[0] = 65536; spawn_orient[1] = 0;     spawn_orient[2] = 0;
    spawn_orient[3] = 0;     spawn_orient[4] = 65536; spawn_orient[5] = 0;
    spawn_orient[6] = 0;     spawn_orient[7] = 0;     spawn_orient[8] = 65536;

    if (game) {
        const d64_rdl_object_t *pl = d64_rdl_game_find_player(game);
        if (pl && pl->segnum < nsegs) {
            spawn_seg = pl->segnum;
            for (int k = 0; k < 3; ++k) spawn_pos[k] = pl->pos[k];
            for (int k = 0; k < 9; ++k) spawn_orient[k] = pl->orient[k];
        }
        /* Pass 1: priority entities first (Reactors, Bosses, Keys, Hostages) so they can never be truncated. */
        for (int pass = 0; pass < 2; ++pass) {
            for (uint16_t i = 0; i < game->nobjects; ++i) {
                const d64_rdl_object_t *o = &game->objects[i];
                if (o->segnum >= nsegs) continue;
                if (o->type == D64_RDL_OBJ_ROBOT || o->type == D64_RDL_OBJ_CNTRLCEN) {
                    int is_boss = (o->type == D64_RDL_OBJ_ROBOT) &&
                                  ((tbl && o->id < tbl->nrobots)
                                       ? (tbl->robots[o->id].boss_flag != 0u)
                                       : (o->id == 17u || o->id == 23u));
                    int is_prio = (o->type == D64_RDL_OBJ_CNTRLCEN) || is_boss;
                    if ((pass == 0) != is_prio) continue;
                    if (nrobots < D64_MAX_ROBOTS) {
                        d64_entity_spawn_t *e = &robots[nrobots++];
                        memset(e, 0, sizeof(*e));
                        e->type = o->type;
                        e->id = o->id;
                        e->segnum = o->segnum;
                        e->flags = is_boss ? D64_ENT_FLAG_BOSS : 0u;
                        if (o->type == D64_RDL_OBJ_ROBOT && o->ai_behavior == 0x80u) {
                            e->flags |= D64_ENT_FLAG_STILL;
                            nstill_bots++;
                        }
                        if (o->type == D64_RDL_OBJ_ROBOT && (int8_t)o->contains_count > 0 &&
                            (o->contains_type == D64_RDL_OBJ_POWERUP || o->contains_type == D64_RDL_OBJ_ROBOT)) {
                            e->flags |= D64_ENT_FLAG_HAS_CONTAINS;
                            e->contains_type  = o->contains_type;
                            e->contains_id    = o->contains_id;
                            e->contains_count = o->contains_count;
                        }
                        for (int k = 0; k < 3; ++k) {
                            e->pos[k] = o->pos[k];
                            e->fwd[k] = (int16_t)(o->orient[6 + k] >> 2);
                            e->up[k]  = (int16_t)(o->orient[3 + k] >> 2);
                        }
                    }
                } else if (o->type == D64_RDL_OBJ_POWERUP || o->type == D64_RDL_OBJ_HOSTAGE) {
                    int is_prio = (o->type == D64_RDL_OBJ_HOSTAGE) ||
                                  (o->type == D64_RDL_OBJ_POWERUP && (o->id == 4u || o->id == 5u || o->id == 6u));
                    if ((pass == 0) != is_prio) continue;
                    if (nitems < D64_MAX_ITEMS) {
                        d64_entity_spawn_t *e = &items[nitems++];
                        memset(e, 0, sizeof(*e));
                        e->type = o->type; e->id = o->id; e->segnum = o->segnum; e->flags = 0;
                        for (int k = 0; k < 3; ++k) {
                            e->pos[k] = o->pos[k];
                            e->fwd[k] = 0;
                            e->up[k]  = (k == 1) ? 16384 : 0;
                        }
                    }
                }
            }
        }
    } else {
        /* Synth corridor: place a few deterministic robots and energy powerups. */
        for (uint16_t s = 3; s < nsegs && nrobots < 4; s += 3) {
            d64_entity_spawn_t *e = &robots[nrobots++];
            memset(e, 0, sizeof(*e));
            e->type = D64_RDL_OBJ_ROBOT; e->id = (uint8_t)(nrobots & 1); e->segnum = s;
            e->pos[0] = D64_I2F(segs[s].sphere_center[0]);
            e->pos[1] = D64_I2F(segs[s].sphere_center[1]);
            e->pos[2] = D64_I2F(segs[s].sphere_center[2]);
            e->fwd[2] = -16384;
            e->up[1]  = 16384;
        }
        for (uint16_t s = 2; s < nsegs && nitems < 4; s += 4) {
            d64_entity_spawn_t *e = &items[nitems++];
            memset(e, 0, sizeof(*e));
            e->type = D64_RDL_OBJ_POWERUP; e->id = 1; e->segnum = s;
            e->pos[0] = D64_I2F(segs[s].sphere_center[0]);
            e->pos[1] = D64_I2F(segs[s].sphere_center[1]);
            e->pos[2] = D64_I2F(segs[s].sphere_center[2]);
            e->up[1]  = 16384;
        }
    }

    /* Collect real RDL matcens[] (up to 8), falling back to D64_SEG_FLAG_MATCEN segments. */
    memset(matcens, 0, sizeof(matcens));
    if (game && game->nmatcens > 0u) {
        for (uint16_t mi = 0; mi < game->nmatcens && nmatcens < 8u; ++mi) {
            int16_t ms = game->matcens[mi].segnum;
            if (ms >= 0 && (uint16_t)ms < nsegs) {
                matcens[nmatcens].robot_flags    = game->matcens[mi].robot_flags;
                matcens[nmatcens].robot_flags_hi = game->matcens[mi].robot_flags_hi;
                matcens[nmatcens].segnum         = (uint16_t)ms;
                matcens[nmatcens].pad            = 0u;
                nmatcens++;
            }
        }
    }
    if (nmatcens == 0u) {
        static const uint8_t k_mc_fb[6] = { 3u, 4u, 1u, 0u, 5u, 11u };
        for (uint16_t si = 0; si < nsegs && nmatcens < 8u; ++si) {
            if (segs[si].flags & D64_SEG_FLAG_MATCEN) {
                matcens[nmatcens].robot_flags = 1u << k_mc_fb[(level_idx + nmatcens) % 6u];
                matcens[nmatcens].segnum      = si;
                matcens[nmatcens].pad         = 0u;
                nmatcens++;
            }
        }
    }

    /* Cook explicit per-face trigger table (d64_trig_spawn_t, up to D64_MAX_TRIGGERS = 64).
     * Emits one entry per wall (seg, side) with gw->trigger != 0xff so opposite sides of a
     * portal carry independent directional triggers and solid-wall WALL_OVERLAY switches work cleanly. */
    if (game) {
        for (uint16_t si = 0; si < nsegs; ++si) {
            const d64_rdl_seg_t *s = &mine->segs[si];
            for (int side = 0; side < 6; ++side) {
                uint8_t wnum = s->sides[side].wall_num;
                if (wnum == D64_RDL_WALL_NONE || wnum >= game->nwalls)
                    continue;
                const d64_rdl_wall_t *gw = &game->walls[wnum];
                if (gw->trigger == 0xffu || gw->trigger >= game->ntriggers)
                    continue;
                const d64_rdl_trigger_t *rtr = &game->triggers[gw->trigger];
                uint8_t action = 0xffu;
                uint8_t tflags = 0u;
                if (rtr->is_d2) {
                    if (rtr->type > D64_TACT_LIGHT_ON)
                        continue;
                    action = rtr->type;
                    if (rtr->behav_flags & 0x01u) tflags |= D64_TFLAG_NO_MESSAGE;
                    if (rtr->behav_flags & 0x02u) tflags |= D64_TFLAG_ONE_SHOT;
                } else {
                    if (rtr->flags & D64_RDL_TFLAG_SECRET_EXIT)      action = D64_TACT_SECRET_EXIT;
                    else if (rtr->flags & D64_RDL_TFLAG_EXIT)        action = D64_TACT_EXIT;
                    else if (rtr->flags & D64_RDL_TFLAG_CONTROL_DOORS) action = D64_TACT_OPEN_DOOR;
                    else if (rtr->flags & D64_RDL_TFLAG_MATCEN)      action = D64_TACT_MATCEN;
                    else if (rtr->flags & D64_RDL_TFLAG_ILLUSION_OFF) action = D64_TACT_ILLUSION_OFF;
                    else if (rtr->flags & D64_RDL_TFLAG_ILLUSION_ON) action = D64_TACT_ILLUSION_ON;
                    else continue;
                    if (rtr->flags & D64_RDL_TFLAG_ONE_SHOT) tflags |= D64_TFLAG_ONE_SHOT;
                }
                if (ntriggers >= D64_MAX_TRIGGERS) {
                    printf("cook: warning: level %u trigger cap (%u) exceeded at seg %u:%d\n",
                           level_idx, D64_MAX_TRIGGERS, si, side);
                    continue;
                }

                uint16_t src_door_idx = 0xffffu;
                uint16_t child = s->children[side];
                if (child < nsegs) {
                    for (uint16_t d = 0; d < ndoors; ++d) {
                        if ((doors[d].seg0 == si && doors[d].side0 == (uint8_t)side) ||
                            (doors[d].seg1 == si && doors[d].side1 == (uint8_t)side)) {
                            src_door_idx = d;
                            break;
                        }
                    }
                    if (src_door_idx == 0xffffu) {
                        for (uint16_t d = 0; d < ndoors; ++d) {
                            if ((doors[d].seg0 == si && doors[d].seg1 == child) ||
                                (doors[d].seg0 == child && doors[d].seg1 == si)) {
                                src_door_idx = d;
                                break;
                            }
                        }
                    }
                }

                uint16_t src_panel_idx = 0xffffu;
                for (uint16_t pi = 0; pi < npanels; ++pi) {
                    if (panels[pi].seg == si && panels[pi].side == (uint8_t)side) {
                        src_panel_idx = pi;
                        break;
                    }
                }

                int dest_tmap = s->sides[side].has_tex
                    ? find_destructible_dest_tmap(tbl, s->sides[side].tmap2) : -1;
                uint16_t dest_mat = 0xffffu;
                if (gw->type == D64_WALL_OVERLAY) {
                    tflags |= D64_TFLAG_SHOOTABLE;
                    if (src_panel_idx == 0xffffu && dest_tmap >= 0 && s->sides[side].has_tex) {
                        uint16_t mt1 = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                        uint16_t mt2 = s->sides[side].tmap2;
                        uint16_t dest_tmap2 = (uint16_t)(((uint16_t)dest_tmap & 0x3fffu) | (mt2 & 0xc000u));
                        dest_mat = (uint16_t)find_or_add_mat(mats, &nmats, tbl, mt1, dest_tmap2, 0);
                    }
                } else if (gw->type == D64_WALL_CLOSED && dest_tmap >= 0) {
                    tflags |= D64_TFLAG_SHOOTABLE;
                    if (s->sides[side].has_tex) {
                        uint16_t mt1 = (uint16_t)(s->sides[side].tmap1 & 0x3fffu);
                        uint16_t mt2 = s->sides[side].tmap2;
                        uint16_t dest_tmap2 = (uint16_t)(((uint16_t)dest_tmap & 0x3fffu) | (mt2 & 0xc000u));
                        dest_mat = (uint16_t)find_or_add_mat(mats, &nmats, tbl, mt1, dest_tmap2, 0);
                    }
                }

                int32_t tcx = 0, tcy = 0, tcz = 0;
                for (int c = 0; c < 4; ++c) {
                    const d64_rdl_vert_t *rv = &mine->verts[s->verts[k_side_verts[side][c]]];
                    tcx += (int16_t)D64_RDL_F2I(rv->x);
                    tcy += (int16_t)D64_RDL_F2I(rv->y);
                    tcz += (int16_t)D64_RDL_F2I(rv->z);
                }

                d64_trig_spawn_t *out_tr = &triggers[ntriggers++];
                memset(out_tr, 0, sizeof(*out_tr));
                out_tr->src_seg       = si;
                out_tr->src_side      = (uint8_t)side;
                out_tr->action        = action;
                out_tr->flags         = tflags;
                out_tr->src_door_idx  = src_door_idx;
                out_tr->src_panel_idx = src_panel_idx;
                out_tr->dest_mat      = dest_mat;
                out_tr->src_center[0] = (int16_t)(tcx / 4);
                out_tr->src_center[1] = (int16_t)(tcy / 4);
                out_tr->src_center[2] = (int16_t)(tcz / 4);
                for (unsigned k = 0; k < D64_MAX_TRIG_LINKS; ++k)
                    out_tr->targets[k] = 0xffffu;

                uint16_t nl = rtr->num_links;
                if (nl > D64_MAX_TRIG_LINKS)
                    nl = D64_MAX_TRIG_LINKS;
                out_tr->nlinks = (uint8_t)nl;
                for (uint16_t k = 0; k < nl; ++k) {
                    int16_t tseg = rtr->seg[k];
                    int16_t tside = rtr->side[k];
                    uint16_t tgt = 0xffffu;
                    if (action == D64_TACT_MATCEN) {
                        for (uint16_t m = 0; m < nmatcens; ++m) {
                            if (matcens[m].segnum == (uint16_t)tseg) {
                                tgt = m;
                                break;
                            }
                        }
                    } else if (action == D64_TACT_LIGHT_OFF || action == D64_TACT_LIGHT_ON) {
                        if (tseg >= 0 && (uint16_t)tseg < nsegs)
                            tgt = (uint16_t)tseg;
                    } else if (action != D64_TACT_EXIT && action != D64_TACT_SECRET_EXIT) {
                        for (uint16_t d = 0; d < ndoors; ++d) {
                            if ((doors[d].seg0 == (uint16_t)tseg && doors[d].side0 == (uint8_t)tside) ||
                                (doors[d].seg1 == (uint16_t)tseg && doors[d].side1 == (uint8_t)tside)) {
                                tgt = d;
                                break;
                            }
                        }
                    }
                    out_tr->targets[k] = tgt;
                }
            }
        }
    }

    /* Cook planet-surface exterior exit metadata, 16x16 terrain RSP parts, and sky/terrain textures. */
    d64_exit_exterior_t ext;
    memset(&ext, 0, sizeof(ext));
    exit_txb_cfg_t ext_cfg;
    parse_exit_txb(hog, level_idx, &ext_cfg);

    uint16_t exit_seg = (nsegs > 0u) ? (uint16_t)(nsegs - 1u) : 0u;
    uint8_t  exit_side = 4u;
    for (uint16_t si = 0; si < nsegs; ++si) {
        for (int side = 0; side < 6; ++side) {
            if (mine->segs[si].children[side] == D64_RDL_CHILD_EXIT) {
                exit_seg = si;
                exit_side = (uint8_t)side;
                goto found_exit_seg;
            }
        }
    }
found_exit_seg:
    {
        const double PI = 3.14159265358979323846;
        const d64_rdl_seg_t *es = &mine->segs[exit_seg];
        double ex_pt[3] = { 0.0, 0.0, 0.0 };
        double side_pt[3] = { 0.0, 0.0, 0.0 };
        double top_pt[3] = { 0.0, 0.0, 0.0 };
        for (int vi = 0; vi < 8; ++vi) {
            const d64_rdl_vert_t *rv = &mine->verts[es->verts[vi]];
            ex_pt[0] += (double)rv->x / 65536.0;
            ex_pt[1] += (double)rv->y / 65536.0;
            ex_pt[2] += (double)rv->z / 65536.0;
        }
        ex_pt[0] /= 8.0; ex_pt[1] /= 8.0; ex_pt[2] /= 8.0;
        for (int c = 0; c < 4; ++c) {
            const d64_rdl_vert_t *rv = &mine->verts[es->verts[k_side_verts[exit_side][c]]];
            side_pt[0] += (double)rv->x / 65536.0;
            side_pt[1] += (double)rv->y / 65536.0;
            side_pt[2] += (double)rv->z / 65536.0;
            int up_side = (exit_side != 1u && exit_side != 3u) ? 1 : 5;
            const d64_rdl_vert_t *tv = &mine->verts[es->verts[k_side_verts[up_side][c]]];
            top_pt[0] += (double)tv->x / 65536.0;
            top_pt[1] += (double)tv->y / 65536.0;
            top_pt[2] += (double)tv->z / 65536.0;
        }
        side_pt[0] /= 4.0; side_pt[1] /= 4.0; side_pt[2] /= 4.0;
        top_pt[0]  /= 4.0; top_pt[1]  /= 4.0; top_pt[2]  /= 4.0;

        double ex_f[3] = { side_pt[0] - ex_pt[0], side_pt[1] - ex_pt[1], side_pt[2] - ex_pt[2] };
        vec3d_norm(ex_f);
        double ex_u[3] = { top_pt[0] - ex_pt[0], top_pt[1] - ex_pt[1], top_pt[2] - ex_pt[2] };
        double uf = vec3d_dot(ex_u, ex_f);
        ex_u[0] -= uf * ex_f[0]; ex_u[1] -= uf * ex_f[1]; ex_u[2] -= uf * ex_f[2];
        if (sqrt(vec3d_dot(ex_u, ex_u)) < 1e-4) {
            ex_u[0] = (fabs(ex_f[1]) < 0.9) ? 0.0 : 1.0;
            ex_u[1] = (fabs(ex_f[1]) < 0.9) ? 1.0 : 0.0;
            ex_u[2] = 0.0;
            uf = vec3d_dot(ex_u, ex_f);
            ex_u[0] -= uf * ex_f[0]; ex_u[1] -= uf * ex_f[1]; ex_u[2] -= uf * ex_f[2];
        }
        vec3d_norm(ex_u);
        double ex_r[3];
        vec3d_cross(ex_u, ex_f, ex_r);
        vec3d_norm(ex_r);
        vec3d_cross(ex_f, ex_r, ex_u);
        vec3d_norm(ex_u);

        double gnd_pt[3] = {
            ex_pt[0] - 20.0 * ex_u[0],
            ex_pt[1] - 20.0 * ex_u[1],
            ex_pt[2] - 20.0 * ex_u[2]
        };

        /* surface_orient: rotate exit_orient by pitch=-14.0625 deg then transposed heading (-exit_heading). */
        double p_rad = (-14.0625) * PI / 180.0;
        double h_rad = ext_cfg.exit_heading_deg * PI / 180.0;
        double cp = cos(p_rad), sp = sin(p_rad);
        double ch = cos(h_rad), sh = sin(h_rad);
        double f1[3], u1[3], r1[3];
        for (int k = 0; k < 3; ++k) {
            r1[k] = ex_r[k];
            f1[k] = ex_f[k] * cp + ex_u[k] * sp;
            u1[k] = ex_u[k] * cp - ex_f[k] * sp;
        }
        double sf_r[3], sf_u[3], sf_f[3];
        for (int k = 0; k < 3; ++k) {
            sf_u[k] = u1[k];
            sf_f[k] = f1[k] * ch - r1[k] * sh;
            sf_r[k] = r1[k] * ch + f1[k] * sh;
        }
        vec3d_norm(sf_f);
        vec3d_cross(sf_u, sf_f, sf_r);
        vec3d_norm(sf_r);
        vec3d_cross(sf_f, sf_r, sf_u);
        vec3d_norm(sf_u);

        /* World-space sat_dir and station_dir from azimuth/elevation in surface_orient frame. */
        double sat_h = ext_cfg.sat_head_deg * PI / 180.0;
        double sat_p = ext_cfg.sat_pitch_deg * PI / 180.0;
        double sta_h = ext_cfg.sta_head_deg * PI / 180.0;
        double sta_p = ext_cfg.sta_pitch_deg * PI / 180.0;
        double sat_d[3], sta_d[3];
        for (int k = 0; k < 3; ++k) {
            sat_d[k] = (sf_f[k] * cos(sat_h) + sf_r[k] * sin(sat_h)) * cos(sat_p) + sf_u[k] * sin(sat_p);
            sta_d[k] = (sf_f[k] * cos(sta_h) + sf_r[k] * sin(sta_h)) * cos(sta_p) + sf_u[k] * sin(sta_p);
        }
        vec3d_norm(sat_d);
        vec3d_norm(sta_d);

        /* Pre-bake 16x16 heightmap into 16 RSP parts (4x4 patches of <= 5x5 verts, <= 32 tris). */
        uint8_t hmap[256];
        if (load_bbm_height16(hog, ext_cfg.height_bm, hmap) != 0)
            make_synth_heightmap_16(hmap);
        int min_h = 255;
        for (int idx = 0; idx < 256; ++idx) {
            if ((int)hmap[idx] < min_h) min_h = (int)hmap[idx];
        }

        /* Compute Gouraud directional sunlight brightness per grid vertex in [48, 255]. */
        double light_dir[3] = { 0.45, 0.78, 0.43 };
        vec3d_norm(light_dir);
        uint8_t glight[256];
        for (int gi = 0; gi < 16; ++gi) {
            for (int gj = 0; gj < 16; ++gj) {
                int j0 = gj > 0 ? gj - 1 : 0;
                int j1 = gj < 15 ? gj + 1 : 15;
                int i0 = gi > 0 ? gi - 1 : 0;
                int i1 = gi < 15 ? gi + 1 : 15;
                double dhdx = (double)((int)hmap[gi * 16 + j1] - (int)hmap[gi * 16 + j0]) / (double)((j1 - j0) * 40);
                double dhdz = (double)((int)hmap[i0 * 16 + gj] - (int)hmap[i1 * 16 + gj]) / (double)((i1 - i0) * 40);
                double nrm[3] = { -dhdx, 1.0, -dhdz };
                vec3d_norm(nrm);
                double ndl = vec3d_dot(nrm, light_dir);
                if (ndl < 0.0) ndl = 0.0;
                long long lum = llround(48.0 + ndl * 207.0);
                if (lum < 48) lum = 48;
                if (lum > 255) lum = 255;
                glight[gi * 16 + gj] = (uint8_t)lum;
            }
        }

        uint32_t terr_part_first = nparts;
        int org_i = ext_cfg.bmy;
        int org_j = ext_cfg.bmx;
        for (int pi = 0; pi < 4; ++pi) {
            int i0 = pi * 4;
            int i1 = (i0 + 4 <= 15) ? (i0 + 4) : 15;
            int rows = i1 - i0 + 1;
            int off_t = floor_div_i32(i0 * 256, 1024) * 1024;
            for (int pj = 0; pj < 4; ++pj) {
                int j0 = pj * 4;
                int j1 = (j0 + 4 <= 15) ? (j0 + 4) : 15;
                int cols = j1 - j0 + 1;
                int off_s = floor_div_i32(j0 * 256, 1024) * 1024;
                uint32_t pv = (uint32_t)(rows * cols);
                uint32_t pt_tris = (uint32_t)((rows - 1) * (cols - 1) * 2);
                if (nparts >= max_parts || nverts + pv > max_verts ||
                    nindices + pt_tris * 3u > max_indices ||
                    nparts >= 65535u || nverts + pv > 65535u || nindices + pt_tris * 3u > 65535u) {
                    continue;
                }
                uint32_t vf = nverts;
                uint32_t ifirst = nindices;
                for (int gi = i0; gi <= i1; ++gi) {
                    for (int gj = j0; gj <= j1; ++gj) {
                        d64_gpu_vtx_t *gv = &verts[nverts++];
                        uint8_t lum = glight[gi * 16 + gj];
                        gv->x   = (int16_t)((gj - org_j) * 40);
                        gv->y   = (int16_t)((int)hmap[gi * 16 + gj] - min_h);
                        gv->z   = (int16_t)((org_i - gi) * 40);
                        gv->pad = 0;
                        gv->s   = clamp_i16((long long)gj * 256 - (long long)off_s);
                        gv->t   = clamp_i16((long long)gi * 256 - (long long)off_t);
                        gv->rg  = (uint16_t)(((uint16_t)lum << 8) | lum);
                        gv->ba  = (uint16_t)(((uint16_t)lum << 8) | 0xffu);
                    }
                }
                for (int r = 0; r < rows - 1; ++r) {
                    for (int c = 0; c < cols - 1; ++c) {
                        uint8_t c00 = (uint8_t)(r * cols + c);
                        uint8_t c10 = (uint8_t)(r * cols + c + 1);
                        uint8_t c01 = (uint8_t)((r + 1) * cols + c);
                        uint8_t c11 = (uint8_t)((r + 1) * cols + c + 1);
                        indices[nindices++] = c00;
                        indices[nindices++] = c10;
                        indices[nindices++] = c11;
                        indices[nindices++] = c00;
                        indices[nindices++] = c11;
                        indices[nindices++] = c01;
                    }
                }
                d64_gpu_part_t *pt = &parts[nparts++];
                pt->vtx_first = (uint16_t)vf;
                pt->vtx_count = (uint16_t)pv;
                pt->idx_first = (uint16_t)ifirst;
                pt->tri_count = (uint16_t)pt_tris;
            }
        }

        ext.valid     = 1u;
        ext.exit_seg  = exit_seg;
        ext.exit_side = exit_side;
        for (int k = 0; k < 3; ++k) {
            ext.exit_point[k]        = (int32_t)llround(ex_pt[k] * 65536.0);
            ext.exit_side_point[k]   = (int32_t)llround(side_pt[k] * 65536.0);
            ext.exit_ground_point[k] = (int32_t)llround(gnd_pt[k] * 65536.0);
            ext.exit_orient[0 + k]    = (int32_t)llround(ex_r[k] * 65536.0);
            ext.exit_orient[3 + k]    = (int32_t)llround(ex_u[k] * 65536.0);
            ext.exit_orient[6 + k]    = (int32_t)llround(ex_f[k] * 65536.0);
            ext.surface_orient[0 + k] = (int32_t)llround(sf_r[k] * 65536.0);
            ext.surface_orient[3 + k] = (int32_t)llround(sf_u[k] * 65536.0);
            ext.surface_orient[6 + k] = (int32_t)llround(sf_f[k] * 65536.0);
            ext.sat_dir[k]            = (int32_t)llround(sat_d[k] * 65536.0);
            ext.station_dir[k]        = (int32_t)llround(sta_d[k] * 65536.0);
        }
        ext.sat_size        = ext_cfg.sat_size;
        ext.terr_part_first = (uint16_t)terr_part_first;
        ext.terr_part_count = (uint16_t)(nparts - terr_part_first);
    }

    /* Reserve 2 extra DTEX material IDs at the end for exterior planet terrain & sky billboard. */
    uint16_t total_mats = nmats;
    if ((uint32_t)nmats + 2u <= D64_MAX_MATERIALS) {
        ext.terrain_mat = nmats;
        ext.sat_mat     = (uint16_t)(nmats + 1u);
        total_mats      = (uint16_t)(nmats + 2u);
    } else {
        ext.terrain_mat = 0u;
        ext.sat_mat     = 0u;
    }

    /* Layout DLVL in 16-byte-aligned big-endian buffer. */
    off_segs    = align16((uint32_t)sizeof(d64_lvl_hdr_t));
    off_batches = align16(off_segs + nsegs * (uint32_t)sizeof(d64_seg_t));
    off_parts   = align16(off_batches + nbatches * (uint32_t)sizeof(d64_seg_batch_t));
    off_verts   = align16(off_parts + nparts * (uint32_t)sizeof(d64_gpu_part_t));
    off_indices = align16(off_verts + nverts * (uint32_t)sizeof(d64_gpu_vtx_t));
    off_portals = align16(off_indices + nindices);
    off_coll    = align16(off_portals + nportals * (uint32_t)sizeof(d64_portal_t));
    off_robots  = align16(off_coll + ncoll * (uint32_t)sizeof(d64_coll_tri_t));
    off_items   = align16(off_robots + nrobots * (uint32_t)sizeof(d64_entity_spawn_t));
    off_doors   = align16(off_items + nitems * (uint32_t)sizeof(d64_entity_spawn_t));
    off_matcens = align16(off_doors + ndoors * (uint32_t)sizeof(d64_door_spawn_t));
    off_panels   = align16(off_matcens + nmatcens * (uint32_t)sizeof(d64_matcen_spawn_t));
    off_triggers = align16(off_panels + npanels * (uint32_t)sizeof(d64_panel_t));
    total_lvl    = align16(off_triggers + ntriggers * (uint32_t)sizeof(d64_trig_spawn_t));

    if (total_lvl > 768u * 1024u) {
        printf("cook: level %u DLVL exceeds 768 KiB (%u bytes)\n", level_idx, total_lvl);
        free(segs); free(batches); free(parts); free(verts); free(indices); free(portals); free(coll);
        return -1;
    }

    uint8_t *lbuf = (uint8_t *)calloc(1, total_lvl);
    d64_lvl_hdr_t *lh = (d64_lvl_hdr_t *)lbuf;
    lh->magic       = be32(D64_LVL_MAGIC);
    lh->version     = be32(D64_PACK_VERSION);
    lh->level_index = be16(level_idx);
    lh->nsegs       = be16(nsegs);
    lh->nbatches    = be16((uint16_t)nbatches);
    lh->nparts      = be16((uint16_t)nparts);
    lh->nverts      = be32(nverts);
    lh->nindices    = be32(nindices);
    lh->nportals    = be16((uint16_t)nportals);
    lh->ncoll_tris  = be16((uint16_t)ncoll);
    lh->nrobots     = be16(nrobots);
    lh->nitems      = be16(nitems);
    lh->ndoors      = be16(ndoors);
    lh->nmaterials  = be16(total_mats);
    lh->spawn_seg   = be16(spawn_seg);
    lh->flags       = be16(game ? 1u : 0u);
    for (int k = 0; k < 3; ++k) lh->spawn_pos[k] = bes32(spawn_pos[k]);
    for (int k = 0; k < 9; ++k) lh->spawn_orient[k] = bes32(spawn_orient[k]);
    for (int k = 0; k < 3; ++k) { lh->aabb_min[k] = bes16(lvl_min[k]); lh->aabb_max[k] = bes16(lvl_max[k]); }
    lh->off_segs    = be32(off_segs);
    lh->off_batches = be32(off_batches);
    lh->off_parts   = be32(off_parts);
    lh->off_verts   = be32(off_verts);
    lh->off_indices = be32(off_indices);
    lh->off_portals = be32(off_portals);
    lh->off_coll    = be32(off_coll);
    lh->off_robots  = be32(off_robots);
    lh->off_items   = be32(off_items);
    lh->off_doors   = be32(off_doors);
    lh->total_bytes = be32(total_lvl);
    lh->nmatcens     = be16(nmatcens);
    lh->npanels      = be16(npanels);
    lh->off_matcens  = be32(off_matcens);
    lh->off_panels   = be32(off_panels);
    lh->ntriggers    = be16(ntriggers);
    lh->pad_trig     = 0u;
    lh->off_triggers = be32(off_triggers);
    lh->pad_hdr      = 0u;
    lh->exit_ext.valid     = be16(ext.valid);
    lh->exit_ext.exit_seg  = be16(ext.exit_seg);
    lh->exit_ext.exit_side = ext.exit_side;
    for (int k = 0; k < 3; ++k) {
        lh->exit_ext.exit_point[k]        = bes32(ext.exit_point[k]);
        lh->exit_ext.exit_side_point[k]   = bes32(ext.exit_side_point[k]);
        lh->exit_ext.exit_ground_point[k] = bes32(ext.exit_ground_point[k]);
        lh->exit_ext.sat_dir[k]           = bes32(ext.sat_dir[k]);
        lh->exit_ext.station_dir[k]       = bes32(ext.station_dir[k]);
    }
    for (int k = 0; k < 9; ++k) {
        lh->exit_ext.exit_orient[k]    = bes32(ext.exit_orient[k]);
        lh->exit_ext.surface_orient[k] = bes32(ext.surface_orient[k]);
    }
    lh->exit_ext.sat_size        = be16(ext.sat_size);
    lh->exit_ext.terrain_mat     = be16(ext.terrain_mat);
    lh->exit_ext.sat_mat         = be16(ext.sat_mat);
    lh->exit_ext.terr_part_first = be16(ext.terr_part_first);
    lh->exit_ext.terr_part_count = be16(ext.terr_part_count);

    /* Big-endian copy arrays. */
    d64_seg_t *os = (d64_seg_t *)(lbuf + off_segs);
    for (uint16_t i = 0; i < nsegs; ++i) {
        for (int k = 0; k < 3; ++k) {
            os[i].sphere_center[k] = bes16(segs[i].sphere_center[k]);
            os[i].aabb_min[k]      = bes16(segs[i].aabb_min[k]);
            os[i].aabb_max[k]      = bes16(segs[i].aabb_max[k]);
        }
        os[i].sphere_radius = be16(segs[i].sphere_radius);
        for (int k = 0; k < 6; ++k) os[i].children[k] = be16(segs[i].children[k]);
        os[i].batch_first  = be16(segs[i].batch_first);
        os[i].batch_count  = be16(segs[i].batch_count);
        os[i].portal_first = be16(segs[i].portal_first);
        os[i].portal_count = be16(segs[i].portal_count);
        os[i].coll_first   = be16(segs[i].coll_first);
        os[i].coll_count   = be16(segs[i].coll_count);
        os[i].static_light = bes16(segs[i].static_light);
        os[i].flags        = be16(segs[i].flags);
    }

    d64_seg_batch_t *ob = (d64_seg_batch_t *)(lbuf + off_batches);
    for (uint32_t i = 0; i < nbatches; ++i) {
        ob[i].material_id = be16(batches[i].material_id);
        ob[i].part_first  = be16(batches[i].part_first);
        ob[i].part_count  = be16(batches[i].part_count);
        ob[i].flags       = be16(batches[i].flags);
    }

    d64_gpu_part_t *op = (d64_gpu_part_t *)(lbuf + off_parts);
    for (uint32_t i = 0; i < nparts; ++i) {
        op[i].vtx_first = be16(parts[i].vtx_first);
        op[i].vtx_count = be16(parts[i].vtx_count);
        op[i].idx_first = be16(parts[i].idx_first);
        op[i].tri_count = be16(parts[i].tri_count);
    }

    d64_gpu_vtx_t *ov = (d64_gpu_vtx_t *)(lbuf + off_verts);
    for (uint32_t i = 0; i < nverts; ++i) {
        ov[i].x   = bes16(verts[i].x);
        ov[i].y   = bes16(verts[i].y);
        ov[i].z   = bes16(verts[i].z);
        ov[i].pad = 0;
        ov[i].s   = bes16(verts[i].s);
        ov[i].t   = bes16(verts[i].t);
        ov[i].rg  = be16(verts[i].rg);
        ov[i].ba  = be16(verts[i].ba);
    }

    memcpy(lbuf + off_indices, indices, nindices);

    d64_portal_t *opt = (d64_portal_t *)(lbuf + off_portals);
    for (uint32_t i = 0; i < nportals; ++i) {
        opt[i].neighbor_seg = be16(portals[i].neighbor_seg);
        opt[i].side = portals[i].side;
        opt[i].door_idx = portals[i].door_idx;
        for (int k = 0; k < 3; ++k) opt[i].plane_n[k] = bes16(portals[i].plane_n[k]);
        opt[i].plane_d = bes32(portals[i].plane_d);
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 3; ++k)
                opt[i].verts[c][k] = bes16(portals[i].verts[c][k]);
    }

    d64_coll_tri_t *oct = (d64_coll_tri_t *)(lbuf + off_coll);
    for (uint32_t i = 0; i < ncoll; ++i) {
        for (int k = 0; k < 3; ++k) {
            oct[i].v0[k] = bes16(coll[i].v0[k]);
            oct[i].v1[k] = bes16(coll[i].v1[k]);
            oct[i].v2[k] = bes16(coll[i].v2[k]);
            oct[i].n[k]  = bes16(coll[i].n[k]);
        }
        oct[i].d = bes32(coll[i].d);
        oct[i].radius_pad = 0;
        oct[i].side_flags = be16(coll[i].side_flags);
    }

    d64_entity_spawn_t *orb = (d64_entity_spawn_t *)(lbuf + off_robots);
    for (uint16_t i = 0; i < nrobots; ++i) {
        orb[i].type   = robots[i].type;
        orb[i].id     = robots[i].id;
        orb[i].segnum = be16(robots[i].segnum);
        orb[i].flags  = robots[i].flags;
        for (int k = 0; k < 3; ++k) {
            orb[i].pos[k] = bes32(robots[i].pos[k]);
            orb[i].fwd[k] = bes16(robots[i].fwd[k]);
            orb[i].up[k]  = bes16(robots[i].up[k]);
        }
        orb[i].contains_type  = robots[i].contains_type;
        orb[i].contains_id    = robots[i].contains_id;
        orb[i].contains_count = robots[i].contains_count;
    }

    d64_entity_spawn_t *oit = (d64_entity_spawn_t *)(lbuf + off_items);
    for (uint16_t i = 0; i < nitems; ++i) {
        oit[i].type   = items[i].type;
        oit[i].id     = items[i].id;
        oit[i].segnum = be16(items[i].segnum);
        oit[i].flags  = items[i].flags;
        for (int k = 0; k < 3; ++k) {
            oit[i].pos[k] = bes32(items[i].pos[k]);
            oit[i].fwd[k] = bes16(items[i].fwd[k]);
            oit[i].up[k]  = bes16(items[i].up[k]);
        }
        oit[i].contains_type  = 0u;
        oit[i].contains_id    = 0u;
        oit[i].contains_count = 0u;
    }

    d64_door_spawn_t *odr = (d64_door_spawn_t *)(lbuf + off_doors);
    for (uint16_t i = 0; i < ndoors; ++i) {
        odr[i].seg0 = be16(doors[i].seg0); odr[i].seg1 = be16(doors[i].seg1);
        odr[i].side0 = doors[i].side0; odr[i].side1 = doors[i].side1;
        odr[i].wall_type = doors[i].wall_type; odr[i].key_flags = doors[i].key_flags;
        for (int k = 0; k < 3; ++k) {
            odr[i].center[k] = bes16(doors[i].center[k]);
            odr[i].half_extents[k] = bes16(doors[i].half_extents[k]);
        }
        odr[i].material_id = be16(doors[i].material_id);
        odr[i].trig_kind = doors[i].trig_kind;
        odr[i].initial_open = doors[i].initial_open;
        odr[i].hp = bes16(doors[i].hp);
        odr[i].trig_mask = be16(doors[i].trig_mask);
        odr[i].unlock_mask = be16(doors[i].unlock_mask);
        odr[i].part_idx = be16(doors[i].part_idx);
        for (int c = 0; c < 4; ++c) {
            for (int k = 0; k < 3; ++k)
                odr[i].verts[c][k] = bes16(doors[i].verts[c][k]);
            odr[i].uv[c][0] = bes16(doors[i].uv[c][0]);
            odr[i].uv[c][1] = bes16(doors[i].uv[c][1]);
        }
        for (unsigned k = 0u; k < D64_DOOR_MAX_FRAMES; ++k)
            odr[i].anim_mats[k] = be16(doors[i].anim_mats[k]);
        odr[i].anim_count = doors[i].anim_count;
        odr[i].d2_flags = doors[i].d2_flags;
    }

    if (nmatcens > 0u) {
        d64_matcen_spawn_t *omc = (d64_matcen_spawn_t *)(lbuf + off_matcens);
        for (uint16_t i = 0; i < nmatcens; ++i) {
            omc[i].robot_flags    = be32(matcens[i].robot_flags);
            omc[i].robot_flags_hi = be32(matcens[i].robot_flags_hi);
            omc[i].segnum         = be16(matcens[i].segnum);
            omc[i].pad            = 0u;
        }
    }

    if (npanels > 0u) {
        d64_panel_t *opn = (d64_panel_t *)(lbuf + off_panels);
        for (uint16_t i = 0; i < npanels; ++i) {
            opn[i].seg       = be16(panels[i].seg);
            opn[i].batch_idx = be16(panels[i].batch_idx);
            opn[i].dest_mat  = be16(panels[i].dest_mat);
            opn[i].side      = panels[i].side;
            opn[i].flags     = panels[i].flags;
            for (int k = 0; k < 3; ++k)
                opn[i].center[k] = bes16(panels[i].center[k]);
            opn[i].pad2      = 0;
        }
    }

    if (ntriggers > 0u) {
        d64_trig_spawn_t *otr = (d64_trig_spawn_t *)(lbuf + off_triggers);
        for (uint16_t i = 0; i < ntriggers; ++i) {
            otr[i].src_seg       = be16(triggers[i].src_seg);
            otr[i].src_side      = triggers[i].src_side;
            otr[i].action        = triggers[i].action;
            otr[i].flags         = triggers[i].flags;
            otr[i].nlinks        = triggers[i].nlinks;
            otr[i].src_door_idx  = be16(triggers[i].src_door_idx);
            otr[i].src_panel_idx = be16(triggers[i].src_panel_idx);
            otr[i].dest_mat      = be16(triggers[i].dest_mat);
            for (int k = 0; k < 3; ++k)
                otr[i].src_center[k] = bes16(triggers[i].src_center[k]);
            for (unsigned k = 0; k < D64_MAX_TRIG_LINKS; ++k)
                otr[i].targets[k] = be16(triggers[i].targets[k]);
            otr[i].pad = 0u;
        }
    }

    pack_add(D64_FID_LVL_BASE + level_idx, lbuf, total_lvl);

    /* Cook DTEX: 64x64 CI4 + 32B TLUT per material (2080 B each!), plus exterior terrain & sky. */
    uint32_t tex_dir_end = align16((uint32_t)sizeof(d64_tex_hdr_t) + total_mats * (uint32_t)sizeof(d64_tex_entry_t));
    uint32_t tex_stride = 2048u + 32u; /* 16-byte aligned */
    uint32_t total_tex = tex_dir_end + total_mats * tex_stride;
    uint8_t *tbuf = (uint8_t *)calloc(1, total_tex);
    d64_tex_hdr_t *th = (d64_tex_hdr_t *)tbuf;
    th->magic = be32(D64_TEX_MAGIC);
    th->version = be32(D64_PACK_VERSION);
    th->count = be16(total_mats);
    th->total_bytes = be32(total_tex);

    d64_tex_entry_t *te = (d64_tex_entry_t *)(tbuf + sizeof(*th));
    for (uint16_t m = 0; m < nmats; ++m) {
        uint8_t raw64[4096];
        uint32_t toff = tex_dir_end + m * tex_stride;
        uint32_t poff = toff + 2048u;
        uint8_t flags = 0;
        uint8_t mflags = 0;
        int8_t  su_i8 = 0, sv_i8 = 0;
        uint16_t avg = 0;
        extract_material_64(pig, mats[m], m, raw64);
        quantize_64x64_ci4(raw64, pal_rgb, tbuf + toff, (uint16_t *)(tbuf + poff), &flags, &avg);
        if (tbl && tbl->ntmaps > 0u) {
            uint16_t mt1 = (uint16_t)(mats[m].tmap1 & 0x3fffu);
            uint16_t mt2 = (uint16_t)(mats[m].tmap2 & 0x3fffu);
            uint8_t tf = 0u;
            int16_t rsu = 0, rsv = 0;
            if (mt1 < tbl->ntmaps) {
                tf  |= tbl->tmap_flags[mt1];
                rsu  = tbl->tmap_slide_u[mt1];
                rsv  = tbl->tmap_slide_v[mt1];
            }
            if (mt2 > 0u && mt2 < tbl->ntmaps) {
                tf |= tbl->tmap_flags[mt2];
                if (rsu == 0) rsu = tbl->tmap_slide_u[mt2];
                if (rsv == 0) rsv = tbl->tmap_slide_v[mt2];
            }
            if (tf & 0x01u) mflags |= D64_MAT_LAVA;
            if (tf & 0x02u) mflags |= D64_MAT_WATER;
            if (tf & 0x04u) mflags |= D64_MAT_FORCEFIELD;
            {
                int32_t su = (int32_t)rsu / 16;
                int32_t sv = (int32_t)rsv / 16;
                if (rsu != 0 && su == 0) su = (rsu > 0) ? 1 : -1;
                if (rsv != 0 && sv == 0) sv = (rsv > 0) ? 1 : -1;
                if (su < -127) su = -127;
                if (su >  127) su =  127;
                if (sv < -127) sv = -127;
                if (sv >  127) sv =  127;
                su_i8 = (int8_t)su;
                sv_i8 = (int8_t)sv;
            }
        }
        te[m].texel_off  = be32(toff);
        te[m].tlut_off   = be32(poff);
        te[m].width      = be16(64u);
        te[m].height     = be16(64u);
        te[m].format     = D64_GPU_CI4;
        te[m].flags      = (uint8_t)((flags & (uint8_t)~D64_TEX_MAT_MASK) |
                                     ((mflags & 7u) << D64_TEX_MAT_SHIFT));
        te[m].avg_color  = be16(avg);
        te[m].anim_count = mats[m].anim_count ? mats[m].anim_count : 1u;
        te[m].anim_ticks = mats[m].anim_ticks ? mats[m].anim_ticks : 1u;
        te[m].slide_u    = su_i8;
        te[m].slide_v    = sv_i8;
    }
    if (total_mats == (uint16_t)(nmats + 2u)) {
        /* Slot nmats: exterior planet surface (moon01..03.bbm, opaque 64x64 CI4). */
        uint8_t raw64[4096], bbm_pal[768];
        int trans_idx = -1;
        uint32_t toff = tex_dir_end + nmats * tex_stride;
        uint32_t poff = toff + 2048u;
        uint8_t flags = 0;
        uint16_t avg = 0;
        if (load_bbm_64(hog, ext_cfg.terrain_bm, raw64, bbm_pal, &trans_idx, 0) != 0)
            make_synth_terrain_64(raw64, bbm_pal);
        quantize_ci4_ex(raw64, 4096u, bbm_pal, -1, 0, tbuf + toff, (uint16_t *)(tbuf + poff), &flags, &avg);
        te[nmats].texel_off  = be32(toff);
        te[nmats].tlut_off   = be32(poff);
        te[nmats].width      = be16(64u);
        te[nmats].height     = be16(64u);
        te[nmats].format     = D64_GPU_CI4;
        te[nmats].flags      = flags;
        te[nmats].avg_color  = be16(avg);
        te[nmats].anim_count = 1u;
        te[nmats].anim_ticks = 1u;
        te[nmats].slide_u    = 0;
        te[nmats].slide_v    = 0;

        /* Slot nmats + 1: exterior sky billboard (earth.bbm / sun.bbm, cutout 64x64 CI4). */
        uint16_t sm = (uint16_t)(nmats + 1u);
        toff = tex_dir_end + sm * tex_stride;
        poff = toff + 2048u;
        trans_idx = 0;
        if (load_bbm_64(hog, ext_cfg.sat_bm, raw64, bbm_pal, &trans_idx, 1) != 0) {
            make_synth_sat_64(raw64, bbm_pal);
            trans_idx = 0;
        }
        quantize_ci4_ex(raw64, 4096u, bbm_pal, trans_idx, (trans_idx >= 0),
                        tbuf + toff, (uint16_t *)(tbuf + poff), &flags, &avg);
        flags |= D64_GPU_CLAMP_S | D64_GPU_CLAMP_T;
        te[sm].texel_off  = be32(toff);
        te[sm].tlut_off   = be32(poff);
        te[sm].width      = be16(64u);
        te[sm].height     = be16(64u);
        te[sm].format     = D64_GPU_CI4;
        te[sm].flags      = flags;
        te[sm].avg_color  = be16(avg);
        te[sm].anim_count = 1u;
        te[sm].anim_ticks = 1u;
        te[sm].slide_u    = 0;
        te[sm].slide_v    = 0;
    }
    if (total_tex > 672u * 1024u) {
        printf("cook: level %u DTEX exceeds 672 KiB (%u bytes, %u mats)\n",
               level_idx, total_tex, total_mats);
        free(tbuf);
        free(segs); free(batches); free(parts); free(verts); free(indices); free(portals); free(coll);
        return -1;
    }
    pack_add(D64_FID_TEX_BASE + level_idx, tbuf, total_tex);

    {
        unsigned n_lit_panels = 0u, n_hidden_doors = 0u, max_door_frames = 0u;
        for (uint16_t i = 0u; i < npanels; ++i)
            if (panels[i].flags & D64_PANEL_FLAG_LIGHT) n_lit_panels++;
        for (uint16_t i = 0u; i < ndoors; ++i) {
            if (doors[i].d2_flags & D64_DOOR_FLAG_HIDDEN) n_hidden_doors++;
            if (doors[i].anim_count > max_door_frames) max_door_frames = doors[i].anim_count;
        }
        printf("  level %u: segs=%u parts=%u verts=%u portals=%u coll=%u mats=%u bots=%u still=%u items=%u doors=%u(hid=%u,maxf=%u) mc=%u panels=%u(lit=%u) trigs=%u ext_seg=%u (%s/%s) (DLVL=%uB DTEX=%uB)\n",
               level_idx, nsegs, nparts, nverts, nportals, ncoll, total_mats, nrobots, nstill_bots, nitems,
               ndoors, n_hidden_doors, max_door_frames, nmatcens, npanels, n_lit_panels, ntriggers,
               (unsigned)ext.exit_seg, ext_cfg.terrain_bm, ext_cfg.sat_bm, total_lvl, total_tex);
    }

    free(segs); free(batches); free(parts); free(verts); free(indices); free(portals); free(coll);
    return 0;
}

/* --- Cook Full-Detail Textured Entity Meshes (DMSH v2: 38..128 slots) + Object Textures (DOBJ) --- */
#define DMSH_MAX_PARTS   4096u
#define DMSH_MAX_VERTS   49152u
#define DMSH_MAX_INDICES 65535u
#define POF_MAX_PTS      1024u
#define POF_MAX_TRIS     4096u
#define DOBJ_MAX_TEX     224u

typedef struct {
    uint16_t bm_ids[DOBJ_MAX_TEX]; /* 1-based PIG bitmap IDs */
    uint16_t count;
} objtex_list_t;

static uint16_t objtex_find_or_add(objtex_list_t *ot, uint16_t bm_id)
{
    if (!ot || bm_id == 0u)
        return 0xffffu;
    for (uint16_t i = 0u; i < ot->count; ++i) {
        if (ot->bm_ids[i] == bm_id)
            return i;
    }
    if (ot->count >= DOBJ_MAX_TEX)
        return 0xffffu;
    ot->bm_ids[ot->count] = bm_id;
    return ot->count++;
}

typedef struct {
    d64_gpu_vtx_t        *verts;
    uint8_t              *indices;
    d64_gpu_part_t       *parts;
    d64_mesh_part_meta_t *part_meta;
    d64_mesh_entry_t      entries[D64_MESH_MAX];
    d64_mesh_rig_t        rigs[D64_MESH_MAX];
    uint32_t              np, nv, ni, nrigs;
} mesh_build_t;

typedef struct {
    d64_gpu_vtx_t v[3];
    uint16_t      tex_id;   /* 0xffff = FLATPOLY / luminous, else DOBJ index */
    uint8_t       submodel;
    uint8_t       pad;
    uint32_t      order;    /* preserves original emission order for stable grouping */
} pof_tri_t;

typedef struct {
    const uint8_t          *blob;
    size_t                  blob_len;
    uint8_t                *visited;
    const d64_pig_t        *pig;
    const d64_pig_tables_t *tbl;
    const d64_pig_pof_t    *pof;
    const uint8_t          *pal_rgb;
    objtex_list_t          *objtex;
    int                     luminous_white; /* 1 for projectile POFs tinted at runtime by PRIM */
    int                     skip_subcall;   /* 1 when iterating submodel_ptrs[0..n_submodels-1] */
    uint8_t                 cur_submodel;
    int32_t                 pts[POF_MAX_PTS][3];
    pof_tri_t              *tris;
    uint32_t                ntris;
} pof_walk_ctx_t;

static uint16_t pof_rd_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t pof_rd_s16(const uint8_t *p)
{
    return (int16_t)pof_rd_u16(p);
}

static int32_t pof_rd_s32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

static int16_t pof_scale_q13_3(int32_t q16)
{
    int32_t v = q16 >> 13;
    if (v > 32767) v = 32767;
    if (v < -32767) v = -32767;
    return (int16_t)v;
}

static void pof_emit_poly(pof_walk_ctx_t *ctx, uint16_t nv, const uint16_t *idxs,
                          const int16_t *us, const int16_t *vs, uint16_t tex_id,
                          int32_t nx_q16, int32_t ny_q16, int32_t nz_q16,
                          uint8_t base_r, uint8_t base_g, uint8_t base_b)
{
    if (nv < 3u)
        return;

    /* Directional Gouraud lighting from POF face normal (docs/formats/pof-sprites-tables.md). */
    double nx = (double)nx_q16 / 65536.0;
    double ny = (double)ny_q16 / 65536.0;
    double nz = (double)nz_q16 / 65536.0;
    double nlen = sqrt(nx * nx + ny * ny + nz * nz);
    if (nlen > 1e-5) {
        nx /= nlen; ny /= nlen; nz /= nlen;
    } else {
        nx = 0.0; ny = 1.0; nz = 0.0;
    }
    const double lx = 0.399501, ly = 0.799002, lz = 0.449439; /* normalize(0.4, 0.8, 0.45) */
    double nd = nx * lx + ny * ly + nz * lz;
    double shade;
    if (ctx->luminous_white) {
        /* Luminous projectiles are runtime-tinted via RDP PRIM color: bright white Gouraud base. */
        base_r = 255u; base_g = 255u; base_b = 255u;
        shade = 0.70 + 0.30 * (0.5 * nd + 0.5);
        tex_id = 0xffffu;
    } else if (tex_id != 0xffffu) {
        /* Textured TMAPPOLY: bright neutral Gouraud lighting so RDP TEX0 * SHADE is vibrant. */
        base_r = 255u; base_g = 255u; base_b = 255u;
        shade = 0.72 + 0.28 * (0.5 * nd + 0.5);
    } else {
        /* FLATPOLY: directional color shading. */
        shade = 0.62 + 0.82 * (0.5 * nd + 0.5);
    }

    int ir = (int)((double)base_r * shade + 0.5);
    int ig = (int)((double)base_g * shade + 0.5);
    int ib = (int)((double)base_b * shade + 0.5);
    if (ir > 255) ir = 255;
    if (ig > 255) ig = 255;
    if (ib > 255) ib = 255;
    if (ir < 0) ir = 0;
    if (ig < 0) ig = 0;
    if (ib < 0) ib = 0;
    uint8_t cr = (uint8_t)ir;
    uint8_t cg = (uint8_t)ig;
    uint8_t cb = (uint8_t)ib;
    uint16_t rg = (uint16_t)(((uint16_t)cr << 8) | cg);
    uint16_t ba = (uint16_t)(((uint16_t)cb << 8) | 0xffu);

    uint16_t i0 = idxs[0];
    if (i0 >= POF_MAX_PTS)
        return;
    for (uint16_t k = 1u; k + 1u < nv; ++k) {
        uint16_t i1 = idxs[k];
        uint16_t i2 = idxs[k + 1u];
        if (i1 >= POF_MAX_PTS || i2 >= POF_MAX_PTS || ctx->ntris >= POF_MAX_TRIS)
            continue;
        pof_tri_t *tr = &ctx->tris[ctx->ntris];
        tr->tex_id   = tex_id;
        tr->submodel = ctx->cur_submodel;
        tr->pad      = 0u;
        tr->order    = ctx->ntris;
        ctx->ntris++;
        uint16_t tri_idx[3] = { i0, i1, i2 };
        uint16_t uv_idx[3]  = { 0u, k, (uint16_t)(k + 1u) };
        for (int c = 0; c < 3; ++c) {
            d64_gpu_vtx_t *gv = &tr->v[c];
            gv->x   = pof_scale_q13_3(ctx->pts[tri_idx[c]][0]);
            gv->y   = pof_scale_q13_3(ctx->pts[tri_idx[c]][1]);
            gv->z   = pof_scale_q13_3(ctx->pts[tri_idx[c]][2]);
            gv->pad = 0;
            gv->s   = (tex_id != 0xffffu && us) ? us[uv_idx[c]] : 0;
            gv->t   = (tex_id != 0xffffu && vs) ? vs[uv_idx[c]] : 0;
            gv->rg  = rg;
            gv->ba  = ba;
        }
    }
}

static void walk_pof_node(pof_walk_ctx_t *ctx, size_t off, int32_t ox, int32_t oy, int32_t oz, int depth)
{
    if (depth > 32)
        return;
    while (off + 2u <= ctx->blob_len) {
        if (ctx->visited[off])
            return;
        ctx->visited[off] = 1u;

        const uint8_t *p = ctx->blob + off;
        uint16_t op = pof_rd_u16(p);
        if (op == 0u) {
            return;
        } else if (op == 1u) { /* DEFPOINTS */
            if (off + 4u > ctx->blob_len) return;
            uint16_t nv = pof_rd_u16(p + 2u);
            size_t adv = 4u + (size_t)nv * 12u;
            if (off + adv > ctx->blob_len) return;
            for (uint16_t k = 0; k < nv && k < POF_MAX_PTS; ++k) {
                const uint8_t *vp = p + 4u + (size_t)k * 12u;
                ctx->pts[k][0] = pof_rd_s32(vp + 0u) + ox;
                ctx->pts[k][1] = pof_rd_s32(vp + 4u) + oy;
                ctx->pts[k][2] = pof_rd_s32(vp + 8u) + oz;
            }
            off += adv;
        } else if (op == 7u) { /* DEFP_START */
            if (off + 8u > ctx->blob_len) return;
            uint16_t nv = pof_rd_u16(p + 2u);
            uint16_t st = pof_rd_u16(p + 4u);
            size_t adv = 8u + (size_t)nv * 12u;
            if (off + adv > ctx->blob_len) return;
            for (uint16_t k = 0; k < nv && (uint32_t)st + k < POF_MAX_PTS; ++k) {
                const uint8_t *vp = p + 8u + (size_t)k * 12u;
                ctx->pts[st + k][0] = pof_rd_s32(vp + 0u) + ox;
                ctx->pts[st + k][1] = pof_rd_s32(vp + 4u) + oy;
                ctx->pts[st + k][2] = pof_rd_s32(vp + 8u) + oz;
            }
            off += adv;
        } else if (op == 2u) { /* FLATPOLY */
            if (off + 30u > ctx->blob_len) return;
            uint16_t nv = pof_rd_u16(p + 2u);
            size_t idx_bytes = (size_t)(nv | 1u) * 2u;
            size_t adv = 30u + idx_bytes;
            if (off + adv > ctx->blob_len) return;
            int32_t nx = pof_rd_s32(p + 16u);
            int32_t ny = pof_rd_s32(p + 20u);
            int32_t nz = pof_rd_s32(p + 24u);
            uint16_t c555 = pof_rd_u16(p + 28u);
            uint8_t r = (uint8_t)((((c555 >> 10) & 31u) * 255u) / 31u);
            uint8_t g = (uint8_t)((((c555 >> 5) & 31u) * 255u) / 31u);
            uint8_t b = (uint8_t)(((c555 & 31u) * 255u) / 31u);
            if (r < 32u && g < 32u && b < 32u) { r = 48u; g = 50u; b = 58u; }
            uint16_t idxs[64];
            uint16_t nuse = nv < 64u ? nv : 64u;
            for (uint16_t k = 0; k < nuse; ++k)
                idxs[k] = pof_rd_u16(p + 30u + (size_t)k * 2u);
            pof_emit_poly(ctx, nuse, idxs, NULL, NULL, 0xffffu, nx, ny, nz, r, g, b);
            off += adv;
        } else if (op == 3u) { /* TMAPPOLY */
            if (off + 30u > ctx->blob_len) return;
            uint16_t nv = pof_rd_u16(p + 2u);
            size_t idx_bytes = (size_t)(nv | 1u) * 2u;
            size_t adv = 30u + idx_bytes + (size_t)nv * 12u;
            if (off + adv > ctx->blob_len) return;
            int32_t nx = pof_rd_s32(p + 16u);
            int32_t ny = pof_rd_s32(p + 20u);
            int32_t nz = pof_rd_s32(p + 24u);
            uint16_t tmap_id = pof_rd_u16(p + 28u);
            uint8_t r = 176u, g = 176u, b = 188u;
            uint16_t tex_id = 0xffffu;
            uint32_t tslot = (uint32_t)ctx->pof->first_texture + (uint32_t)tmap_id;
            if (tslot < D64_PIG_MAX_OBJBMS) {
                uint16_t ptr = ctx->tbl->obj_bitmap_ptrs[tslot];
                if (ptr < D64_PIG_MAX_OBJBMS) {
                    uint16_t bm_id = ctx->tbl->obj_bitmaps[ptr];
                    if (bm_id >= 1u && bm_id <= ctx->pig->nbitmaps) {
                        uint8_t avg = ctx->pig->bitmaps[bm_id - 1u].avg_color;
                        r = ctx->pal_rgb[(size_t)avg * 3u + 0u];
                        g = ctx->pal_rgb[(size_t)avg * 3u + 1u];
                        b = ctx->pal_rgb[(size_t)avg * 3u + 2u];
                        if (r < 36u && g < 36u && b < 36u) { r = 54u; g = 56u; b = 64u; }
                        if (!ctx->luminous_white && ctx->objtex)
                            tex_id = objtex_find_or_add(ctx->objtex, bm_id);
                    }
                }
            }
            uint16_t idxs[64];
            int16_t us[64], vs[64];
            uint16_t nuse = nv < 64u ? nv : 64u;
            const uint8_t *uv_base = p + 30u + idx_bytes;
            for (uint16_t k = 0; k < nuse; ++k) {
                idxs[k] = pof_rd_u16(p + 30u + (size_t)k * 2u);
                int32_t u = pof_rd_s32(uv_base + (size_t)k * 12u + 0u);
                int32_t v = pof_rd_s32(uv_base + (size_t)k * 12u + 4u);
                if (u > 20 * 65536 || u < -20 * 65536 || v > 20 * 65536 || v < -20 * 65536) {
                    us[k] = 0;
                    vs[k] = 0;
                } else {
                    int32_t s = u >> 6;
                    int32_t t = v >> 6;
                    if (s > 32767) s = 32767;
                    if (s < -32767) s = -32767;
                    if (t > 32767) t = 32767;
                    if (t < -32767) t = -32767;
                    us[k] = (int16_t)s;
                    vs[k] = (int16_t)t;
                }
            }
            pof_emit_poly(ctx, nuse, idxs, us, vs, tex_id, nx, ny, nz, r, g, b);
            off += adv;
        } else if (op == 4u) { /* SORTNORM */
            if (off + 32u > ctx->blob_len) return;
            int16_t back_off  = pof_rd_s16(p + 28u);
            int16_t front_off = pof_rd_s16(p + 30u);
            intptr_t bo = (intptr_t)off + (intptr_t)back_off;
            intptr_t fo = (intptr_t)off + (intptr_t)front_off;
            if (bo >= 0 && (size_t)bo < ctx->blob_len)
                walk_pof_node(ctx, (size_t)bo, ox, oy, oz, depth + 1);
            if (fo >= 0 && (size_t)fo < ctx->blob_len)
                walk_pof_node(ctx, (size_t)fo, ox, oy, oz, depth + 1);
            off += 32u;
        } else if (op == 5u) { /* RODBM */
            off += 36u;
        } else if (op == 6u) { /* SUBCALL */
            if (off + 20u > ctx->blob_len) return;
            if (!ctx->skip_subcall) {
                int32_t dx = pof_rd_s32(p + 4u);
                int32_t dy = pof_rd_s32(p + 8u);
                int32_t dz = pof_rd_s32(p + 12u);
                int16_t call_off = pof_rd_s16(p + 16u);
                intptr_t target = (intptr_t)off + (intptr_t)call_off;
                if (target >= 0 && (size_t)target < ctx->blob_len) {
                    int32_t *saved = (int32_t *)malloc(sizeof(ctx->pts));
                    if (saved) memcpy(saved, ctx->pts, sizeof(ctx->pts));
                    walk_pof_node(ctx, (size_t)target, ox + dx, oy + dy, oz + dz, depth + 1);
                    if (saved) {
                        memcpy(ctx->pts, saved, sizeof(ctx->pts));
                        free(saved);
                    }
                }
            }
            off += 20u;
        } else if (op == 8u) { /* GLOW */
            off += 4u;
        } else {
            return;
        }
    }
}

static int cmp_pof_tri(const void *a, const void *b)
{
    const pof_tri_t *ta = (const pof_tri_t *)a;
    const pof_tri_t *tb = (const pof_tri_t *)b;
    if (ta->submodel != tb->submodel)
        return (int)ta->submodel - (int)tb->submodel;
    if (ta->tex_id != tb->tex_id)
        return (int)ta->tex_id - (int)tb->tex_id;
    return ta->order < tb->order ? -1 : (ta->order > tb->order ? 1 : 0);
}

static int vtx_equal(const d64_gpu_vtx_t *a, const d64_gpu_vtx_t *b)
{
    return a->x == b->x && a->y == b->y && a->z == b->z &&
           a->s == b->s && a->t == b->t &&
           a->rg == b->rg && a->ba == b->ba;
}

static void flush_rsp_part(mesh_build_t *mb, const d64_gpu_vtx_t *pv, uint32_t pnv,
                           const uint8_t *pi, uint32_t pnt, uint16_t tex_id, uint8_t submodel)
{
    if (pnt == 0u || pnv == 0u)
        return;
    if (mb->np >= DMSH_MAX_PARTS || mb->nv + pnv > DMSH_MAX_VERTS ||
        mb->ni + pnt * 3u > DMSH_MAX_INDICES) {
        g_pack_err = 1;
        return;
    }
    d64_gpu_part_t *pt = &mb->parts[mb->np];
    d64_mesh_part_meta_t *pm = &mb->part_meta[mb->np];
    mb->np++;
    pt->vtx_first = (uint16_t)mb->nv;
    pt->vtx_count = (uint16_t)pnv;
    pt->idx_first = (uint16_t)mb->ni;
    pt->tri_count = (uint16_t)pnt;
    pm->tex_id    = tex_id;
    pm->submodel  = submodel;
    pm->flags     = 0u;
    memcpy(&mb->verts[mb->nv], pv, pnv * sizeof(d64_gpu_vtx_t));
    memcpy(&mb->indices[mb->ni], pi, pnt * 3u);
    mb->nv += pnv;
    mb->ni += pnt * 3u;
}

static int pof_needs_rig(const d64_pig_tables_t *tbl, int32_t model_num)
{
    if (!tbl || model_num < 0 || (uint32_t)model_num >= tbl->npofs || tbl->njoints == 0u)
        return 0;
    if (tbl->pofs[(uint32_t)model_num].n_submodels <= 1)
        return 0;
    for (uint32_t r = 0u; r < tbl->nrobots; ++r) {
        const d64_pig_robot_t *rb = &tbl->robots[r];
        int ng;
        if (rb->model_num != model_num)
            continue;
        ng = rb->n_guns;
        if (ng < 0) ng = 0;
        if (ng > 8) ng = 8;
        for (int g = 0; g <= ng; ++g) {
            for (int st = 0; st < 5; ++st) {
                int16_t nj = rb->anim_states[g][st].n_joints;
                int16_t off = rb->anim_states[g][st].offset;
                if (nj <= 0 || off < 0 || (uint32_t)(off + nj) > tbl->njoints)
                    continue;
                for (int k = 0; k < nj; ++k) {
                    const d64_pig_jointpos_t *jp = &tbl->joints[(uint32_t)(off + k)];
                    if (jp->jointnum > 0 && jp->jointnum < 10 &&
                        (jp->p != 0 || jp->b != 0 || jp->h != 0))
                        return 1;
                }
            }
        }
    }
    return 0;
}

static int add_pof_mesh(mesh_build_t *mb, objtex_list_t *objtex, unsigned slot,
                        const d64_pig_t *pig, const d64_pig_tables_t *tbl,
                        const uint8_t pal_rgb[768], int32_t model_num, int luminous_white,
                        int want_rig)
{
    if (!pig || !tbl || model_num < 0 || (uint32_t)model_num >= tbl->npofs)
        return -1;

    /* NEVER replace robot POFs with simpler_model! Cook full-detail POFs with all submodels. */
    const d64_pig_pof_t *pof = &tbl->pofs[(uint32_t)model_num];
    if (pof->model_data_size <= 0)
        return -1;
    const uint8_t *blob = pof->blob_ptr;
    if (!blob) {
        if (!pig->file_data || pof->data_off + (size_t)pof->model_data_size > pig->file_len)
            return -1;
        blob = pig->file_data + pof->data_off;
    }

    pof_walk_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.blob           = blob;
    ctx.blob_len       = (size_t)pof->model_data_size;
    ctx.visited        = (uint8_t *)calloc(1, ctx.blob_len);
    ctx.pig            = pig;
    ctx.tbl            = tbl;
    ctx.pof            = pof;
    ctx.pal_rgb        = pal_rgb;
    ctx.objtex         = objtex;
    ctx.luminous_white = luminous_white;
    ctx.tris           = (pof_tri_t *)calloc(POF_MAX_TRIS, sizeof(pof_tri_t));
    if (!ctx.visited || !ctx.tris) {
        free(ctx.visited);
        free(ctx.tris);
        return -1;
    }

    int nsub = pof->n_submodels;
    if (nsub < 1) nsub = 1;
    if (nsub > 10) nsub = 10;
    int use_rig = (want_rig && nsub > 1 && mb->nrigs < D64_MESH_MAX);

    if (nsub > 1) {
        ctx.skip_subcall = 1;
        for (int s = 0; s < nsub; ++s) {
            int32_t sp = pof->submodel_ptrs[s];
            if (sp < 0 || (size_t)sp >= ctx.blob_len)
                continue;
            int32_t ox = 0, oy = 0, oz = 0;
            if (!use_rig) {
                uint8_t cur = (uint8_t)s;
                int guard = 0;
                while (cur < 10u && cur != 0xffu && guard++ < 10) {
                    ox += pof->submodel_offsets[cur][0];
                    oy += pof->submodel_offsets[cur][1];
                    oz += pof->submodel_offsets[cur][2];
                    cur = pof->submodel_parents[cur];
                }
            }
            memset(ctx.visited, 0, ctx.blob_len);
            ctx.cur_submodel = (uint8_t)s;
            walk_pof_node(&ctx, (size_t)sp, ox, oy, oz, 0);
        }
    } else {
        size_t start_off = (pof->submodel_ptrs[0] >= 0 && (size_t)pof->submodel_ptrs[0] < ctx.blob_len)
                               ? (size_t)pof->submodel_ptrs[0] : 0u;
        ctx.skip_subcall = 0;
        ctx.cur_submodel = 0u;
        memset(ctx.visited, 0, ctx.blob_len);
        walk_pof_node(&ctx, start_off, 0, 0, 0, 0);
    }
    free(ctx.visited);

    if (ctx.ntris == 0u) {
        free(ctx.tris);
        return -1;
    }

    /* Group triangles by (submodel, tex_id) so each RSP part has one uniform texture & submodel. */
    qsort(ctx.tris, ctx.ntris, sizeof(pof_tri_t), cmp_pof_tri);

    /* Pack triangles into <= 32-vert / <= 84-tri RSP parts with per-part vertex dedup. */
    uint32_t part_first = mb->np;
    d64_gpu_vtx_t pv[D64_GPU_PART_VERTS];
    uint8_t pi[D64_GPU_PART_TRIS * 3u];
    uint32_t pnv = 0u, pnt = 0u;
    uint16_t cur_tex = ctx.tris[0].tex_id;
    uint8_t  cur_sub = ctx.tris[0].submodel;

    for (uint32_t t = 0; t < ctx.ntris; ++t) {
        const pof_tri_t *tr = &ctx.tris[t];
        if (pnt > 0u && (tr->submodel != cur_sub || tr->tex_id != cur_tex)) {
            flush_rsp_part(mb, pv, pnv, pi, pnt, cur_tex, cur_sub);
            pnv = 0u;
            pnt = 0u;
            cur_tex = tr->tex_id;
            cur_sub = tr->submodel;
        }
        int found[3] = { -1, -1, -1 };
        uint32_t need = 0u;
        for (int c = 0; c < 3; ++c) {
            for (uint32_t j = 0; j < pnv; ++j) {
                if (vtx_equal(&pv[j], &tr->v[c])) {
                    found[c] = (int)j;
                    break;
                }
            }
            if (found[c] < 0) {
                /* Also check duplicates within the same triangle. */
                int dup_self = 0;
                for (int prev = 0; prev < c; ++prev) {
                    if (vtx_equal(&tr->v[prev], &tr->v[c])) { dup_self = 1; break; }
                }
                if (!dup_self) need++;
            }
        }
        if (pnv + need > D64_GPU_PART_VERTS || pnt >= D64_GPU_PART_TRIS) {
            flush_rsp_part(mb, pv, pnv, pi, pnt, cur_tex, cur_sub);
            pnv = 0u;
            pnt = 0u;
        }
        uint8_t tri_i[3];
        for (int c = 0; c < 3; ++c) {
            int idx = -1;
            for (uint32_t j = 0; j < pnv; ++j) {
                if (vtx_equal(&pv[j], &tr->v[c])) { idx = (int)j; break; }
            }
            if (idx < 0) {
                idx = (int)pnv;
                pv[pnv++] = tr->v[c];
            }
            tri_i[c] = (uint8_t)idx;
        }
        pi[pnt * 3u + 0u] = tri_i[0];
        pi[pnt * 3u + 1u] = tri_i[1];
        pi[pnt * 3u + 2u] = tri_i[2];
        pnt++;
    }
    flush_rsp_part(mb, pv, pnv, pi, pnt, cur_tex, cur_sub);
    free(ctx.tris);

    mb->entries[slot].part_first  = (uint16_t)part_first;
    mb->entries[slot].part_count  = (uint16_t)(mb->np - part_first);
    mb->entries[slot].flat_color  = rgb888_to_5551(255, 255, 255, 1);
    mb->entries[slot].shift       = 3; /* Q13.3 right-shift (v = q16 >> 13, world = v / 8) */
    mb->entries[slot].flags       = 1u; /* bit 0 = cooked from POF */
    mb->entries[slot].n_submodels = (uint8_t)nsub;
    if (use_rig) {
        d64_mesh_rig_t *rig = &mb->rigs[mb->nrigs];
        memset(rig, 0, sizeof(*rig));
        for (int s = 0; s < 10; ++s) {
            if (s < nsub) {
                uint8_t par = pof->submodel_parents[s];
                rig->parent[s] = (s == 0 || par >= (uint8_t)nsub) ? 0xffu : par;
                for (int k = 0; k < 3; ++k) {
                    int32_t v = pof->submodel_offsets[s][k] >> 13;
                    if (v < -32767) v = -32767;
                    if (v > 32767)  v = 32767;
                    rig->offset[s][k] = (int16_t)v;
                }
            } else {
                rig->parent[s] = 0xffu;
            }
        }
        mb->entries[slot].rig_idx = (uint8_t)mb->nrigs++;
    } else {
        mb->entries[slot].rig_idx = 0xffu;
    }
    return 0;
}

static void add_octa_mesh(mesh_build_t *mb, unsigned slot, int16_t sx, int16_t sy, int16_t sz,
                          uint8_t r, uint8_t g, uint8_t b, uint16_t flat5551)
{
    static const int8_t pts[6][3] = {
        { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { -1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 }
    };
    static const uint8_t tris[8][3] = {
        { 0, 2, 1 }, { 0, 3, 2 }, { 0, 4, 3 }, { 0, 1, 4 },
        { 5, 1, 2 }, { 5, 2, 3 }, { 5, 3, 4 }, { 5, 4, 1 }
    };
    static const uint8_t shade[6] = { 255, 215, 235, 165, 145, 110 };
    d64_gpu_vtx_t pv[6];
    uint8_t pi[24];
    for (int i = 0; i < 6; ++i) {
        uint8_t cr = (uint8_t)((r * shade[i]) / 255);
        uint8_t cg = (uint8_t)((g * shade[i]) / 255);
        uint8_t cb = (uint8_t)((b * shade[i]) / 255);
        pv[i].x = (int16_t)(pts[i][0] * sx);
        pv[i].y = (int16_t)(pts[i][1] * sy);
        pv[i].z = (int16_t)(pts[i][2] * sz);
        pv[i].pad = 0; pv[i].s = 0; pv[i].t = 0;
        pv[i].rg = (uint16_t)(((uint16_t)cr << 8) | cg);
        pv[i].ba = (uint16_t)(((uint16_t)cb << 8) | 0xffu);
    }
    for (int t = 0; t < 8; ++t) {
        pi[t * 3 + 0] = tris[t][0];
        pi[t * 3 + 1] = tris[t][1];
        pi[t * 3 + 2] = tris[t][2];
    }
    uint32_t pf = mb->np;
    flush_rsp_part(mb, pv, 6u, pi, 8u, 0xffffu, 0u);
    mb->entries[slot].part_first  = (uint16_t)pf;
    mb->entries[slot].part_count  = 1u;
    mb->entries[slot].flat_color  = flat5551;
    mb->entries[slot].shift       = 0;
    mb->entries[slot].flags       = 0u;
    mb->entries[slot].n_submodels = 1u;
    mb->entries[slot].rig_idx     = 0xffu;
}

static void make_synth_objtex_32(uint8_t out32[1024])
{
    for (unsigned y = 0; y < 32u; ++y) {
        for (unsigned x = 0; x < 32u; ++x) {
            int border = (x < 2u || y < 2u || x >= 30u || y >= 30u);
            if (border)
                out32[y * 32u + x] = 2u;
            else
                out32[y * 32u + x] = (((x >> 3) ^ (y >> 3)) & 1u) ? 5u : 4u;
        }
    }
}

static void cook_objtex(const d64_pig_t *pig, const objtex_list_t *ot, const uint8_t pal_rgb[768])
{
    uint16_t count = (ot && ot->count > 0u) ? ot->count : 1u;
    uint32_t dir_end = align16((uint32_t)sizeof(d64_tex_hdr_t) +
                               (uint32_t)count * (uint32_t)sizeof(d64_tex_entry_t));
    uint32_t stride = 512u + 32u; /* 32x32 CI4 (512 B) + 32 B RGBA5551 TLUT */
    uint32_t total  = dir_end + (uint32_t)count * stride;
    uint8_t *buf    = (uint8_t *)calloc(1, total);
    if (!buf) { g_pack_err = 1; return; }

    d64_tex_hdr_t *th = (d64_tex_hdr_t *)buf;
    th->magic       = be32(D64_OBJTEX_MAGIC);
    th->version     = be32(D64_PACK_VERSION);
    th->count       = be16(count);
    th->total_bytes = be32(total);

    d64_tex_entry_t *te = (d64_tex_entry_t *)(buf + sizeof(*th));
    unsigned real_tex = 0u;

    for (uint16_t i = 0u; i < count; ++i) {
        uint8_t raw32[1024];
        int decoded = 0;
        if (pig && ot && i < ot->count && ot->bm_ids[i] >= 1u && ot->bm_ids[i] <= pig->nbitmaps) {
            d64_pig_bitmap_t bm;
            memset(&bm, 0, sizeof(bm));
            if (d64_pig_decode_bitmap(pig, (uint32_t)(ot->bm_ids[i] - 1u), &bm) == 0 &&
                bm.width > 0u && bm.height > 0u && bm.pixels) {
                for (unsigned y = 0u; y < 32u; ++y) {
                    unsigned sy = (y * bm.height) / 32u;
                    for (unsigned x = 0u; x < 32u; ++x) {
                        unsigned sx = (x * bm.width) / 32u;
                        raw32[y * 32u + x] = bm.pixels[sy * bm.width + sx];
                    }
                }
                decoded = 1;
                real_tex++;
            }
            d64_pig_bitmap_free(&bm);
        }
        if (!decoded)
            make_synth_objtex_32(raw32);

        uint32_t toff = dir_end + (uint32_t)i * stride;
        uint32_t poff = toff + 512u;
        uint8_t flags = 0u;
        uint16_t avg = 0u;
        /* force_trans = 0: set D64_GPU_CUTOUT only if pixel 255 present; wrap S/T (CLAMP=0). */
        quantize_ci4(raw32, 1024u, pal_rgb, 0, buf + toff, (uint16_t *)(buf + poff), &flags, &avg);

        te[i].texel_off  = be32(toff);
        te[i].tlut_off   = be32(poff);
        te[i].width      = be16(32u);
        te[i].height     = be16(32u);
        te[i].format     = D64_GPU_CI4;
        te[i].flags      = flags;
        te[i].avg_color  = be16(avg);
        te[i].anim_count = 1u;
        te[i].anim_ticks = 1u;
        te[i].slide_u    = 0;
        te[i].slide_v    = 0;
    }

    printf("cook: DOBJ bank %u/%u real 32x32 CI4 POF textures (%u bytes = %.1f KiB)\n",
           real_tex, (unsigned)count, total, (double)total / 1024.0);
    pack_add(D64_FID_OBJTEX, buf, total);
}

static int32_t tbl_wpn_model(const d64_pig_tables_t *tbl, uint32_t widx)
{
    if (!tbl || widx >= tbl->nweapons) return -1;
    int16_t m = tbl->weapons[widx].model_num;
    return (m >= 0 && (uint32_t)m < tbl->npofs) ? (int32_t)m : -1;
}

static int32_t tbl_wpn_inner(const d64_pig_tables_t *tbl, uint32_t widx)
{
    if (!tbl || widx >= tbl->nweapons) return -1;
    int32_t m = tbl->weapon_model_inner[widx];
    return (m >= 0 && (uint32_t)m < tbl->npofs) ? m : -1;
}

static void cook_meshes(const d64_pig_t *pig, const d64_pig_tables_t *tbl,
                        const uint8_t pal_rgb[768], int is_d2,
                        const uint8_t *used_robots, const uint8_t *used_reactors,
                        uint8_t robot_mesh_slot[D64_ROB_MAX],
                        uint8_t reactor_mesh_slot[D64_MAX_REACTORS],
                        uint32_t *out_reactor_base,
                        uint32_t *out_pof_ok)
{
    if (out_pof_ok) *out_pof_ok = 0u;
    if (out_reactor_base) *out_reactor_base = 0u;
    if (robot_mesh_slot) {
        for (unsigned r = 0u; r < D64_ROB_MAX; ++r)
            robot_mesh_slot[r] = (r < D64_ROB_COUNT) ? (uint8_t)r : 0u;
    }
    if (reactor_mesh_slot) {
        for (unsigned ri = 0u; ri < D64_MAX_REACTORS; ++ri)
            reactor_mesh_slot[ri] = (uint8_t)D64_MESH_REACTOR;
    }

    mesh_build_t mb;
    objtex_list_t objtex;
    memset(&mb, 0, sizeof(mb));
    for (unsigned i = 0u; i < D64_MESH_MAX; ++i)
        mb.entries[i].rig_idx = 0xffu;
    memset(&objtex, 0, sizeof(objtex));
    mb.verts     = (d64_gpu_vtx_t *)calloc(DMSH_MAX_VERTS, sizeof(d64_gpu_vtx_t));
    mb.indices   = (uint8_t *)calloc(DMSH_MAX_INDICES, 1u);
    mb.parts     = (d64_gpu_part_t *)calloc(DMSH_MAX_PARTS, sizeof(d64_gpu_part_t));
    mb.part_meta = (d64_mesh_part_meta_t *)calloc(DMSH_MAX_PARTS, sizeof(d64_mesh_part_meta_t));
    if (!mb.verts || !mb.indices || !mb.parts || !mb.part_meta) {
        free(mb.verts); free(mb.indices); free(mb.parts); free(mb.part_meta);
        g_pack_err = 1;
        return;
    }

    int16_t model_to_slot[D64_MAX_POF_MODELS];
    for (unsigned m = 0u; m < D64_MAX_POF_MODELS; ++m)
        model_to_slot[m] = -1;

    uint16_t white = rgb888_to_5551(255, 255, 255, 1);
    unsigned pof_ok = 0u;

    /* Slots 0..23: Full-detail Robot POF models (D1 robots 0..23, or active D2 robots 0..23) */
    for (unsigned r = 0u; r < D64_ROB_COUNT; ++r) {
        int want_real = (!is_d2) || (!used_robots) || (used_robots[r] != 0u);
        int32_t mnum = (want_real && tbl && r < tbl->nrobots) ? tbl->robots[r].model_num : -1;
        if (is_d2 && mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS && model_to_slot[mnum] >= 0) {
            if (robot_mesh_slot)
                robot_mesh_slot[r] = (uint8_t)model_to_slot[mnum];
            add_octa_mesh(&mb, r, 5, 4, 5, 180, 120, 96, white);
        } else if (add_pof_mesh(&mb, &objtex, r, pig, tbl, pal_rgb, mnum, 0,
                                pof_needs_rig(tbl, mnum)) == 0) {
            if (mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS)
                model_to_slot[mnum] = (int16_t)r;
            if (robot_mesh_slot)
                robot_mesh_slot[r] = (uint8_t)r;
            pof_ok++;
        } else {
            int16_t rad = (r == 17u || r == 23u) ? 13 : (int16_t)(5 + (r & 3u));
            uint8_t cr = (uint8_t)(180u + ((r * 37u) & 63u));
            uint8_t cg = (uint8_t)(72u + ((r * 53u) & 95u));
            uint8_t cb = (uint8_t)(56u + ((r * 29u) & 95u));
            add_octa_mesh(&mb, r, rad, (int16_t)(rad - 1), rad, cr, cg, cb, white);
            if (robot_mesh_slot)
                robot_mesh_slot[r] = (uint8_t)r;
        }
    }

    /* Slot 24: Mine Reactor (Registered POF[39], Shareware reactor.pof, or D2 reactor 0) */
    {
        int32_t rm = (tbl && tbl->reactor_modelnum >= 0) ? tbl->reactor_modelnum : -1;
        if (add_pof_mesh(&mb, &objtex, D64_MESH_REACTOR, pig, tbl, pal_rgb, rm, 0, 0) == 0) {
            if (rm >= 0 && (uint32_t)rm < D64_MAX_POF_MODELS)
                model_to_slot[rm] = (int16_t)D64_MESH_REACTOR;
            pof_ok++;
        } else {
            add_octa_mesh(&mb, D64_MESH_REACTOR, 11, 11, 11, 255, 84, 32, white);
        }
    }

    /* Slot 25: Pyro-GX Player Ship */
    {
        int32_t sm = tbl ? tbl->player_ship_model : -1;
        if (add_pof_mesh(&mb, &objtex, D64_MESH_SHIP, pig, tbl, pal_rgb, sm, 0, 0) == 0 ||
            (!is_d2 && pig && pig->data_off >= 0x10000u &&
             add_pof_mesh(&mb, &objtex, D64_MESH_SHIP, pig, tbl, pal_rgb, 44, 0, 0) == 0))
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_SHIP, 6, 3, 8, 76, 180, 240, white);
    }

    /* Slot 26: Laser Outer Sheath — luminous white tinted by weapon color */
    {
        int32_t lm = tbl_wpn_model(tbl, 0u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_LASER, pig, tbl, pal_rgb, lm, 1, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_LASER, 1, 1, 5, 255, 255, 255, white);
    }

    /* Slot 27: Concussion Missile (textured!) */
    {
        int32_t cm = tbl_wpn_model(tbl, 8u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_MISSILE, pig, tbl, pal_rgb, cm, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_MISSILE, 2, 2, 7, 255, 255, 255, white);
    }

    /* Slot 28: Mega / Heavy Missile (fallback Smart or Concussion in Shareware!) */
    {
        int32_t mm = tbl_wpn_model(tbl, 18u);
        if (mm < 0) mm = tbl_wpn_model(tbl, 17u);
        if (mm < 0) mm = tbl_wpn_model(tbl, 8u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_MISSILE_HVY, pig, tbl, pal_rgb, mm, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_MISSILE_HVY, 3, 3, 8, 255, 255, 255, white);
    }

    /* Slot 29: Fallback Door / Cube (synth mode) */
    add_octa_mesh(&mb, D64_MESH_DOOR, 10, 10, 2, 160, 148, 128, white);

    /* Slot 30: Fusion Outer Sheath (fallback Laser L2 outer in Shareware!) */
    {
        int32_t fm = tbl_wpn_model(tbl, 14u);
        if (fm < 0) fm = tbl_wpn_model(tbl, 1u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_FUSION, pig, tbl, pal_rgb, fm, 1, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_FUSION, 2, 2, 6, 255, 255, 255, white);
    }

    /* Slot 31: Flare (textured!) */
    {
        int32_t flm = tbl_wpn_model(tbl, 9u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_FLARE, pig, tbl, pal_rgb, flm, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_FLARE, 1, 1, 4, 255, 255, 192, white);
    }

    /* Slot 32: Intact Mine Exit Structure (textured!) */
    {
        int32_t ex_m = (tbl && tbl->exit_modelnum >= 0) ? tbl->exit_modelnum : -1;
        if (add_pof_mesh(&mb, &objtex, D64_MESH_EXIT, pig, tbl, pal_rgb, ex_m, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_EXIT, 22, 18, 22, 168, 172, 184, white);
    }

    /* Slot 33: Destroyed Mine Exit Crater (textured!) */
    {
        int32_t dex_m = (tbl && tbl->destroyed_exit_modelnum >= 0) ? tbl->destroyed_exit_modelnum : -1;
        if (add_pof_mesh(&mb, &objtex, D64_MESH_EXIT_DESTROYED, pig, tbl, pal_rgb, dex_m, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_EXIT_DESTROYED, 24, 8, 24, 108, 92, 80, white);
    }

    /* Slot 34: Laser Inner Core — luminous white tinted by bright core color */
    {
        int32_t lim = tbl_wpn_inner(tbl, 0u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_LASER_INNER, pig, tbl, pal_rgb, lim, 1, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_LASER_INNER, 1, 1, 4, 255, 255, 255, white);
    }

    /* Slot 35: Fusion Inner Core (fallback Laser L2 inner in Shareware!) */
    {
        int32_t fim = tbl_wpn_inner(tbl, 14u);
        if (fim < 0) fim = tbl_wpn_inner(tbl, 1u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_FUSION_INNER, pig, tbl, pal_rgb, fim, 1, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_FUSION_INNER, 1, 1, 5, 255, 255, 255, white);
    }

    /* Slot 36: Homing Missile (fallback Concussion Missile in Shareware!) */
    {
        int32_t hm = tbl_wpn_model(tbl, 15u);
        if (hm < 0) hm = tbl_wpn_model(tbl, 8u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_HOMING, pig, tbl, pal_rgb, hm, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_HOMING, 2, 2, 7, 255, 224, 96, white);
    }

    /* Slot 37: Smart Missile (fallback Concussion Missile) */
    {
        int32_t smm = tbl_wpn_model(tbl, 17u);
        if (smm < 0) smm = tbl_wpn_model(tbl, 8u);
        if (add_pof_mesh(&mb, &objtex, D64_MESH_SMART, pig, tbl, pal_rgb, smm, 0, 0) == 0)
            pof_ok++;
        else
            add_octa_mesh(&mb, D64_MESH_SMART, 3, 3, 8, 96, 224, 255, white);
    }

    uint32_t mesh_count = D64_MESH_COUNT;

    /* Descent 2: append active robot models (24..nrobots-1) & extra reactors (1..nreactors-1). */
    if (is_d2 && tbl) {
        uint32_t nrob = (tbl->nrobots <= D64_ROB_MAX) ? tbl->nrobots : D64_ROB_MAX;
        for (unsigned r = D64_ROB_COUNT; r < nrob; ++r) {
            if (used_robots && !used_robots[r]) {
                if (robot_mesh_slot) robot_mesh_slot[r] = 0u;
                continue;
            }
            int32_t mnum = tbl->robots[r].model_num;
            if (mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS && model_to_slot[mnum] >= 0) {
                if (robot_mesh_slot)
                    robot_mesh_slot[r] = (uint8_t)model_to_slot[mnum];
            } else if (mesh_count < D64_MESH_MAX &&
                       add_pof_mesh(&mb, &objtex, mesh_count, pig, tbl, pal_rgb, mnum, 0,
                                    pof_needs_rig(tbl, mnum)) == 0) {
                if (mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS)
                    model_to_slot[mnum] = (int16_t)mesh_count;
                if (robot_mesh_slot)
                    robot_mesh_slot[r] = (uint8_t)mesh_count;
                mesh_count++;
                pof_ok++;
            } else {
                if (robot_mesh_slot) robot_mesh_slot[r] = 0u;
            }
        }

        uint32_t rbase = mesh_count;
        uint32_t nreac = (tbl->nreactors <= D64_MAX_REACTORS) ? tbl->nreactors : D64_MAX_REACTORS;
        for (unsigned ri = 1u; ri < nreac; ++ri) {
            if (used_reactors && !used_reactors[ri]) {
                if (reactor_mesh_slot) reactor_mesh_slot[ri] = (uint8_t)D64_MESH_REACTOR;
                continue;
            }
            int32_t mnum = tbl->reactor_models[ri];
            if (mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS && model_to_slot[mnum] >= 0) {
                if (reactor_mesh_slot)
                    reactor_mesh_slot[ri] = (uint8_t)model_to_slot[mnum];
            } else if (mesh_count < D64_MESH_MAX &&
                       add_pof_mesh(&mb, &objtex, mesh_count, pig, tbl, pal_rgb, mnum, 0, 0) == 0) {
                if (mnum >= 0 && (uint32_t)mnum < D64_MAX_POF_MODELS)
                    model_to_slot[mnum] = (int16_t)mesh_count;
                if (reactor_mesh_slot)
                    reactor_mesh_slot[ri] = (uint8_t)mesh_count;
                mesh_count++;
                pof_ok++;
            } else {
                if (reactor_mesh_slot) reactor_mesh_slot[ri] = (uint8_t)D64_MESH_REACTOR;
            }
        }
        if (out_reactor_base)
            *out_reactor_base = (mesh_count > rbase) ? rbase : 0u;
    }

    uint32_t off_e    = align16((uint32_t)sizeof(d64_mesh_hdr_t));
    uint32_t off_p    = align16(off_e + mesh_count * (uint32_t)sizeof(d64_mesh_entry_t));
    uint32_t off_pm   = align16(off_p + mb.np * (uint32_t)sizeof(d64_gpu_part_t));
    uint32_t off_v    = align16(off_pm + mb.np * (uint32_t)sizeof(d64_mesh_part_meta_t));
    uint32_t off_i    = align16(off_v + mb.nv * (uint32_t)sizeof(d64_gpu_vtx_t));
    uint32_t off_rigs = mb.nrigs ? align16(off_i + mb.ni) : 0u;
    uint32_t total    = mb.nrigs ? align16(off_rigs + mb.nrigs * (uint32_t)sizeof(d64_mesh_rig_t))
                                 : align16(off_i + mb.ni);

    if (mb.nv > 65535u || mb.ni > 65535u || total > 352u * 1024u) {
        printf("cook: DMSH v2 budget exceeded (verts=%u idx=%u bytes=%u > 352 KiB)\n",
               mb.nv, mb.ni, total);
        g_pack_err = 1;
        free(mb.verts); free(mb.indices); free(mb.parts); free(mb.part_meta);
        return;
    }

    uint8_t *buf = (uint8_t *)calloc(1, total);
    if (!buf) {
        g_pack_err = 1;
        free(mb.verts); free(mb.indices); free(mb.parts); free(mb.part_meta);
        return;
    }
    d64_mesh_hdr_t *h = (d64_mesh_hdr_t *)buf;
    h->magic         = be32(D64_MESH_MAGIC);
    h->version       = be32(D64_MESH_VERSION);
    h->count         = be16((uint16_t)mesh_count);
    h->nparts        = be16((uint16_t)mb.np);
    h->off_entries   = be32(off_e);
    h->off_parts     = be32(off_p);
    h->off_part_meta = be32(off_pm);
    h->off_verts     = be32(off_v);
    h->off_indices   = be32(off_i);
    h->total_bytes   = be32(total);
    h->nrigs         = be16((uint16_t)mb.nrigs);
    h->pad_rig       = 0u;
    h->off_rigs      = be32(off_rigs);

    d64_mesh_entry_t     *oe  = (d64_mesh_entry_t *)(buf + off_e);
    d64_gpu_part_t       *op  = (d64_gpu_part_t *)(buf + off_p);
    d64_mesh_part_meta_t *opm = (d64_mesh_part_meta_t *)(buf + off_pm);
    d64_gpu_vtx_t        *ov  = (d64_gpu_vtx_t *)(buf + off_v);
    for (unsigned i = 0; i < mesh_count; ++i) {
        oe[i].part_first  = be16(mb.entries[i].part_first);
        oe[i].part_count  = be16(mb.entries[i].part_count);
        oe[i].flat_color  = be16(mb.entries[i].flat_color);
        oe[i].shift       = mb.entries[i].shift;
        oe[i].flags       = mb.entries[i].flags;
        oe[i].n_submodels = mb.entries[i].n_submodels ? mb.entries[i].n_submodels : 1u;
        oe[i].rig_idx     = mb.entries[i].rig_idx;
    }
    for (uint32_t i = 0; i < mb.np; ++i) {
        op[i].vtx_first  = be16(mb.parts[i].vtx_first);
        op[i].vtx_count  = be16(mb.parts[i].vtx_count);
        op[i].idx_first  = be16(mb.parts[i].idx_first);
        op[i].tri_count  = be16(mb.parts[i].tri_count);
        opm[i].tex_id    = be16(mb.part_meta[i].tex_id);
        opm[i].submodel  = mb.part_meta[i].submodel;
        opm[i].flags     = mb.part_meta[i].flags;
    }
    for (uint32_t i = 0; i < mb.nv; ++i) {
        ov[i].x   = bes16(mb.verts[i].x);
        ov[i].y   = bes16(mb.verts[i].y);
        ov[i].z   = bes16(mb.verts[i].z);
        ov[i].pad = 0;
        ov[i].s   = bes16(mb.verts[i].s);
        ov[i].t   = bes16(mb.verts[i].t);
        ov[i].rg  = be16(mb.verts[i].rg);
        ov[i].ba  = be16(mb.verts[i].ba);
    }
    memcpy(buf + off_i, mb.indices, mb.ni);
    if (mb.nrigs > 0u) {
        d64_mesh_rig_t *or = (d64_mesh_rig_t *)(buf + off_rigs);
        for (uint32_t i = 0u; i < mb.nrigs; ++i) {
            memcpy(or[i].parent, mb.rigs[i].parent, sizeof(or[i].parent));
            for (int s = 0; s < 10; ++s) {
                for (int k = 0; k < 3; ++k)
                    or[i].offset[s][k] = bes16(mb.rigs[i].offset[s][k]);
            }
        }
    }
    printf("cook: DMSH v2 bank slots=%u pof=%u rigs=%u parts=%u verts=%u idx=%u objtex=%u (%u bytes = %.1f KiB)\n",
           mesh_count, pof_ok, mb.nrigs, mb.np, mb.nv, mb.ni, (unsigned)objtex.count,
           total, (double)total / 1024.0);
    if (out_pof_ok) *out_pof_ok = pof_ok;
    pack_add(D64_FID_MESHES, buf, total);

    cook_objtex(pig, &objtex, pal_rgb);

    free(mb.verts);
    free(mb.indices);
    free(mb.parts);
    free(mb.part_meta);
}

/* --- Cook 32x32 CI4 Billboard Sprite Bank (DSPR v2: 37 slots) --- */
static void make_synth_sprite_32(unsigned slot, uint8_t out[1024])
{
    memset(out, 255, 1024);
    uint8_t col_main = (uint8_t)(2u + (slot % 6u));
    uint8_t col_hi   = 6u;
    if (slot == D64_SPR_KEY_BLUE)       col_main = 3u;
    else if (slot == D64_SPR_KEY_GOLD)  col_main = 2u;
    else if (slot == D64_SPR_KEY_RED)   col_main = 7u;
    else if (slot == D64_SPR_HOSTAGE)   col_main = 6u;
    else if (slot == D64_SPR_EXPLOSION) col_main = 7u;
    else if (slot == D64_SPR_SPREAD_BLOB || slot == D64_SPR_SPARK_3) { col_main = 3u; col_hi = 6u; }
    else if (slot == D64_SPR_PLASMA_BLOB || slot == D64_SPR_SPARK_4) { col_main = 4u; col_hi = 6u; }
    else if (slot == D64_SPR_PROX_BOMB)  { col_main = 7u; col_hi = 2u; }
    else if (slot == D64_SPR_BLOB_01)    { col_main = 7u; col_hi = 2u; }
    else if (slot == D64_SPR_BLOB_02)    { col_main = 2u; col_hi = 6u; }
    else if (slot == D64_SPR_BLOB_03)    { col_main = 3u; col_hi = 7u; }
    else if (slot == D64_SPR_SPARK_1)    { col_main = 7u; col_hi = 2u; }
    else if (slot == D64_SPR_SPARK_2)    { col_main = 5u; col_hi = 7u; }
    else if (slot == D64_SPR_FUSION_HIT) { col_main = 5u; col_hi = 3u; }
    else if (slot == D64_SPR_EXP_BIG)    { col_main = 7u; col_hi = 2u; }
    else if (slot == D64_SPR_MUZZLE)     { col_main = 2u; col_hi = 6u; }

    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            int dx = x - 16, dy = y - 16;
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int r2 = dx * dx + dy * dy;
            int man = adx + ady;
            if (slot >= D64_SPR_KEY_BLUE && slot <= D64_SPR_KEY_GOLD) {
                /* Recognizable key silhouette */
                int ring = (dx + 5) * (dx + 5) + dy * dy;
                int shaft = (x >= 14 && x <= 28 && y >= 14 && y <= 18);
                int teeth = ((x == 23 || x == 27) && y >= 18 && y <= 23);
                if ((ring <= 49 && ring >= 16) || shaft || teeth)
                    out[y * 32 + x] = (y < 16) ? col_hi : col_main;
            } else if (slot == D64_SPR_HOSTAGE) {
                /* Standing figure */
                int head = (dx * dx + (y - 7) * (y - 7)) <= 16;
                int body = (x >= 12 && x <= 20 && y >= 12 && y <= 24);
                int legs = ((x >= 12 && x <= 14) || (x >= 18 && x <= 20)) && y >= 24 && y <= 30;
                if (head || body || legs)
                    out[y * 32 + x] = head ? col_hi : col_main;
            } else if (slot == D64_SPR_EXPLOSION || slot == D64_SPR_EXP_BIG) {
                if (r2 <= 196 && ((man & 3) != 3 || r2 <= 81))
                    out[y * 32 + x] = (r2 <= 64) ? col_hi : col_main;
            } else if (slot == D64_SPR_PROX_BOMB) {
                /* Spiked floating proximity mine */
                int spike = ((adx <= 2 && ady <= 14) || (ady <= 2 && adx <= 14) ||
                             (adx == ady && adx <= 11));
                if (r2 <= 81 || spike)
                    out[y * 32 + x] = (r2 <= 16) ? col_hi : col_main;
            } else if (slot == D64_SPR_SPREAD_BLOB || slot == D64_SPR_PLASMA_BLOB ||
                       (slot >= D64_SPR_BLOB_01 && slot <= D64_SPR_BLOB_03)) {
                /* Bright energy projectile orb */
                if (r2 <= 121)
                    out[y * 32 + x] = (r2 <= 36) ? col_hi : col_main;
            } else if ((slot >= D64_SPR_SPARK_1 && slot <= D64_SPR_SPARK_4) ||
                       slot == D64_SPR_MUZZLE) {
                /* Starburst impact spark / muzzle flash */
                int ray = (adx <= 2 && ady <= 13) || (ady <= 2 && adx <= 13) ||
                          ((adx - ady >= -1 && adx - ady <= 1) && adx <= 10);
                if (r2 <= 36 || ray)
                    out[y * 32 + x] = (r2 <= 25) ? col_hi : col_main;
            } else if (slot == D64_SPR_FUSION_HIT) {
                /* Expanding purple energy shockwave ring */
                if ((r2 <= 169 && r2 >= 49) || r2 <= 25)
                    out[y * 32 + x] = (r2 <= 25 || r2 >= 121) ? col_hi : col_main;
            } else {
                /* Faceted glowing orb/diamond powerup */
                if (man <= 12)
                    out[y * 32 + x] = (man <= 5) ? col_hi : col_main;
            }
        }
    }
}

static void downsample_bitmap_32(const d64_pig_bitmap_t *bm, uint8_t out32[1024])
{
    memset(out32, 255, 1024);
    if (!bm || !bm->pixels || bm->width == 0u || bm->height == 0u)
        return;
    unsigned maxd = (bm->width > bm->height) ? bm->width : bm->height;
    unsigned dw = (bm->width * 32u + maxd / 2u) / maxd;
    unsigned dh = (bm->height * 32u + maxd / 2u) / maxd;
    if (dw < 1u) dw = 1u;
    if (dh < 1u) dh = 1u;
    if (dw > 32u) dw = 32u;
    if (dh > 32u) dh = 32u;
    unsigned ox = (32u - dw) / 2u;
    unsigned oy = (32u - dh) / 2u;
    for (unsigned y = 0; y < dh; ++y) {
        unsigned sy = (y * bm->height) / dh;
        for (unsigned x = 0; x < dw; ++x) {
            unsigned sx = (x * bm->width) / dw;
            out32[(oy + y) * 32u + (ox + x)] = bm->pixels[sy * bm->width + sx];
        }
    }
}

static void cook_sprites(const d64_pig_t *pig, const d64_pig_tables_t *tbl, const uint8_t pal_rgb[768])
{
    static const uint8_t k_spr_pow_id[22] = {
        0u, 1u, 2u, 3u, 4u, 5u, 6u,
        10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u,
        18u, 19u, 20u, 21u, 22u, 23u, 25u
    };

    typedef struct {
        uint8_t  raw32[1024];
        uint16_t slot;
    } spr_frame_tmp_t;

    unsigned spr_count = (tbl && tbl->npowerups > 29u)
                             ? (unsigned)D64_SPR_D2_COUNT : (unsigned)D64_SPR_COUNT;
    spr_frame_tmp_t *frames = (spr_frame_tmp_t *)calloc(D64_SPR_D2_COUNT * 6u, sizeof(spr_frame_tmp_t));
    d64_spr_slot_t  slots[D64_SPR_D2_COUNT];
    uint16_t        nframes = 0u;
    unsigned        real_spr = 0u;
    if (!frames) { g_pack_err = 1; return; }
    memset(slots, 0, sizeof(slots));

    for (unsigned s = 0u; s < spr_count; ++s) {
        unsigned want = 4u;
        int32_t vc = -1;
        uint16_t direct_bm = 0u;

        if (s == D64_SPR_EXPLOSION || s == D64_SPR_EXP_BIG)
            want = 6u;
        else if (s == D64_SPR_FUSION_HIT)
            want = 5u;
        else if (s == D64_SPR_SPREAD_BLOB)
            want = 1u;
        else if (s == D64_SPR_BLOB_01 || s == D64_SPR_BLOB_02 ||
                 s == D64_SPR_BLOB_03 || s == D64_SPR_MUZZLE)
            want = 3u;
        else if (s >= D64_SPR_D2_GAUSS && s <= D64_SPR_D2_EARTHSHAKER)
            want = 2u;
        else if (s >= D64_SPR_D2_HELIX_BLOB && s <= D64_SPR_D2_SM_BLOB)
            want = 3u;

        if (pig && tbl) {
            if (s < 22u) {
                uint8_t pid = k_spr_pow_id[s];
                if (pid < tbl->npowerups)
                    vc = tbl->powerups[pid].vclip_num;
            } else if (s == D64_SPR_HOSTAGE) {
                vc = 33;
            } else if (s == D64_SPR_EXPLOSION) {
                vc = (tbl->vclips[2].num_frames > 0) ? 2 : 0;
            } else if (s == D64_SPR_SPREAD_BLOB) {
                if (tbl->nweapons > 20u && tbl->weapons[20].bitmap > 0u)
                    direct_bm = tbl->weapons[20].bitmap;
                else if (tbl->nweapons > 12u && tbl->weapons[12].bitmap > 0u)
                    direct_bm = tbl->weapons[12].bitmap;
                else
                    direct_bm = d64_pig_find_bitmap(pig, "sprdblob");
            } else if (s == D64_SPR_PLASMA_BLOB) {
                vc = 54;
            } else if (s == D64_SPR_PROX_BOMB) {
                vc = 53;
            } else if (s == D64_SPR_BLOB_01) {
                vc = 55;
            } else if (s == D64_SPR_BLOB_02) {
                vc = 56;
            } else if (s == D64_SPR_BLOB_03) {
                vc = 64;
            } else if (s == D64_SPR_SPARK_1) {
                vc = 1;
            } else if (s == D64_SPR_SPARK_2) {
                vc = 30;
            } else if (s == D64_SPR_SPARK_3) {
                vc = 31;
            } else if (s == D64_SPR_SPARK_4) {
                vc = 32;
            } else if (s == D64_SPR_FUSION_HIT) {
                vc = 65;
            } else if (s == D64_SPR_EXP_BIG) {
                vc = 5;
            } else if (s == D64_SPR_MUZZLE) {
                vc = 11;
            } else if (s >= D64_SPR_D2_GAUSS && s <= D64_SPR_D2_EARTHSHAKER) {
                uint8_t pid = (uint8_t)(28u + (s - D64_SPR_D2_GAUSS));
                if (pid < tbl->npowerups)
                    vc = tbl->powerups[pid].vclip_num;
            } else if (s == D64_SPR_D2_HELIX_BLOB) {
                vc = 98;
            } else if (s == D64_SPR_D2_PHOENIX_BLOB) {
                vc = 68;
            } else if (s == D64_SPR_D2_OMEGA_BLOB) {
                vc = 103;
            } else if (s == D64_SPR_D2_SMART_MINE) {
                vc = 80;
            } else if (s == D64_SPR_D2_DIM_BLOB) {
                vc = 97;
            } else if (s == D64_SPR_D2_ICE_BLOB) {
                vc = 67;
            } else if (s == D64_SPR_D2_SM_BLOB) {
                vc = 92;
            }
        }

        slots[s].frame_first = nframes;
        unsigned got_frames = 0u;
        uint8_t ft = 4u;

        if (pig && direct_bm >= 1u && direct_bm <= pig->nbitmaps) {
            d64_pig_bitmap_t bm;
            memset(&bm, 0, sizeof(bm));
            if (d64_pig_decode_bitmap(pig, (uint32_t)(direct_bm - 1u), &bm) == 0) {
                downsample_bitmap_32(&bm, frames[nframes].raw32);
                frames[nframes].slot = (uint16_t)s;
                nframes++;
                got_frames = 1u;
            }
            d64_pig_bitmap_free(&bm);
        } else if (pig && tbl && vc >= 0 && (uint32_t)vc < D64_PIG_MAX_VCLIPS &&
                   tbl->vclips[vc].num_frames > 0) {
            int nf = tbl->vclips[vc].num_frames;
            if (nf > 30) nf = 30;
            unsigned fc = ((unsigned)nf < want) ? (unsigned)nf : want;
            int play_ticks = (int)(((int64_t)tbl->vclips[vc].play_time * 30) >> 16);
            int fti = (fc > 0u) ? (play_ticks / (int)fc) : 4;
            if (fti < 2) fti = 2;
            if (fti > 12) fti = 12;
            ft = (uint8_t)fti;

            for (unsigned k = 0u; k < fc; ++k) {
                int fi = (fc > 1u) ? (int)((k * (unsigned)(nf - 1)) / (fc - 1u)) : 0;
                uint16_t bm_id = tbl->vclips[vc].frames[fi];
                d64_pig_bitmap_t bm;
                memset(&bm, 0, sizeof(bm));
                if (bm_id >= 1u && bm_id <= pig->nbitmaps &&
                    d64_pig_decode_bitmap(pig, (uint32_t)(bm_id - 1u), &bm) == 0) {
                    downsample_bitmap_32(&bm, frames[nframes].raw32);
                    frames[nframes].slot = (uint16_t)s;
                    nframes++;
                    got_frames++;
                }
                d64_pig_bitmap_free(&bm);
            }
        }

        if (got_frames > 0u) {
            real_spr++;
        } else {
            make_synth_sprite_32(s, frames[nframes].raw32);
            frames[nframes].slot = (uint16_t)s;
            nframes++;
            got_frames = 1u;
            ft = 4u;
        }
        slots[s].frame_count = (uint8_t)got_frames;
        slots[s].frame_ticks = ft;
    }

    uint32_t dir_end = align16((uint32_t)sizeof(d64_spr_hdr_t) +
                               spr_count * (uint32_t)sizeof(d64_spr_slot_t) +
                               (uint32_t)nframes * (uint32_t)sizeof(d64_spr_entry_t));
    uint32_t stride  = 512u + 32u; /* 32x32 CI4 (512 B) + 16-entry RGBA5551 TLUT (32 B), 16B aligned */
    uint32_t total   = dir_end + (uint32_t)nframes * stride;
    uint8_t *buf     = (uint8_t *)calloc(1, total);
    if (!buf) { free(frames); g_pack_err = 1; return; }

    d64_spr_hdr_t *sh = (d64_spr_hdr_t *)buf;
    sh->magic       = be32(D64_SPR_MAGIC);
    sh->version     = be32(D64_SPR_VERSION);
    sh->count       = be16((uint16_t)spr_count);
    sh->nframes     = be16(nframes);
    sh->total_bytes = be32(total);

    d64_spr_slot_t  *os = (d64_spr_slot_t *)(buf + sizeof(*sh));
    d64_spr_entry_t *se = (d64_spr_entry_t *)(buf + sizeof(*sh) +
                                              spr_count * sizeof(d64_spr_slot_t));

    for (uint16_t fi = 0u; fi < nframes; ++fi) {
        uint32_t toff = dir_end + (uint32_t)fi * stride;
        uint32_t poff = toff + 512u;
        uint8_t flags = 0u;
        uint16_t avg = 0u;
        quantize_ci4(frames[fi].raw32, 1024u, pal_rgb, 1,
                     buf + toff, (uint16_t *)(buf + poff), &flags, &avg);

        se[fi].texel_off = be32(toff);
        se[fi].tlut_off  = be32(poff);
        se[fi].width     = be16(32u);
        se[fi].height    = be16(32u);
        se[fi].format    = D64_GPU_CI4;
        se[fi].flags     = (uint8_t)(D64_GPU_CUTOUT | D64_GPU_CLAMP_S | D64_GPU_CLAMP_T);
        se[fi].avg_color = be16(avg);

        unsigned s = frames[fi].slot;
        if (fi == slots[s].frame_first)
            slots[s].avg_color = avg;
    }

    for (unsigned s = 0u; s < spr_count; ++s) {
        os[s].frame_first = be16(slots[s].frame_first);
        os[s].frame_count = slots[s].frame_count;
        os[s].frame_ticks = slots[s].frame_ticks;
        os[s].avg_color   = be16(slots[s].avg_color);
        os[s].pad         = 0u;
    }

    free(frames);
    printf("cook: DSPR v2 bank %u/%u real slots, %u frames (%u bytes = %.1f KiB)\n",
           real_spr, spr_count, (unsigned)nframes, total, (double)total / 1024.0);
    pack_add(D64_FID_SPRITES, buf, total);
}

/* --- Cook Robot Archetype Table (DROB v3: 24 D1 or up to 72 D2 entries + joint poses) --- */
static void cook_robots(const d64_pig_tables_t *tbl, int is_d2,
                        const uint8_t robot_mesh_slot[D64_ROB_MAX])
{
    uint32_t rcount = (is_d2 && tbl && tbl->nrobots > 0u) ? tbl->nrobots : D64_ROB_COUNT;
    if (rcount > D64_ROB_MAX)
        rcount = D64_ROB_MAX;

    enum { MAX_COOKED_JOINTS = 4096 };
    d64_rob_joint_t *jbuf = (d64_rob_joint_t *)calloc(MAX_COOKED_JOINTS, sizeof(d64_rob_joint_t));
    uint16_t anim_off_tmp[D64_ROB_MAX][5];
    uint8_t  anim_cnt_tmp[D64_ROB_MAX][5];
    uint32_t njoints = 0u;
    memset(anim_off_tmp, 0, sizeof(anim_off_tmp));
    memset(anim_cnt_tmp, 0, sizeof(anim_cnt_tmp));
    if (!jbuf) { g_pack_err = 1; return; }

    /* Gather deduplicated non-zero submodel target poses per (robot, state 0..4). */
    if (tbl && tbl->njoints > 0u) {
        for (unsigned r = 0u; r < rcount && r < tbl->nrobots; ++r) {
            const d64_pig_robot_t *src = &tbl->robots[r];
            int ng = src->n_guns;
            int has_nonzero = 0;
            d64_rob_joint_t state_j[5][10];
            uint8_t state_cnt[5];
            if (ng < 0) ng = 0;
            if (ng > 8) ng = 8;
            memset(state_cnt, 0, sizeof(state_cnt));

            for (int st = 0; st < 5; ++st) {
                uint8_t seen[10];
                memset(seen, 0, sizeof(seen));
                for (int g = 0; g <= ng; ++g) {
                    int16_t nj = src->anim_states[g][st].n_joints;
                    int16_t off = src->anim_states[g][st].offset;
                    if (nj <= 0 || off < 0 || (uint32_t)(off + nj) > tbl->njoints)
                        continue;
                    for (int k = 0; k < nj; ++k) {
                        const d64_pig_jointpos_t *jp = &tbl->joints[(uint32_t)(off + k)];
                        if (jp->jointnum < 1 || jp->jointnum >= 10)
                            continue;
                        if (jp->p == 0 && jp->b == 0 && jp->h == 0)
                            continue;
                        if (seen[jp->jointnum])
                            continue;
                        seen[jp->jointnum] = 1u;
                        has_nonzero = 1;
                        if (state_cnt[st] < 10u) {
                            d64_rob_joint_t *dst = &state_j[st][state_cnt[st]++];
                            dst->sm  = (uint8_t)jp->jointnum;
                            dst->pad = 0u;
                            dst->p   = jp->p;
                            dst->b   = jp->b;
                            dst->h   = jp->h;
                        }
                    }
                }
            }
            if (has_nonzero) {
                for (int st = 0; st < 5; ++st) {
                    if (state_cnt[st] > 0u && njoints + state_cnt[st] <= MAX_COOKED_JOINTS) {
                        anim_off_tmp[r][st] = (uint16_t)njoints;
                        anim_cnt_tmp[r][st] = state_cnt[st];
                        for (uint8_t k = 0u; k < state_cnt[st]; ++k)
                            jbuf[njoints++] = state_j[st][k];
                    }
                }
            }
        }
    }

    uint32_t off_joints = njoints ? align16((uint32_t)sizeof(d64_rob_hdr_t) +
                                            rcount * (uint32_t)sizeof(d64_rob_def_t)) : 0u;
    uint32_t total = njoints ? align16(off_joints + njoints * (uint32_t)sizeof(d64_rob_joint_t))
                             : align16((uint32_t)sizeof(d64_rob_hdr_t) +
                                       rcount * (uint32_t)sizeof(d64_rob_def_t));
    uint8_t *buf = (uint8_t *)calloc(1, total);
    if (!buf) { free(jbuf); g_pack_err = 1; return; }

    d64_rob_hdr_t *rh = (d64_rob_hdr_t *)buf;
    rh->magic       = be32(D64_ROB_MAGIC);
    rh->version     = be32(D64_ROB_VERSION);
    rh->count       = be16((uint16_t)rcount);
    rh->total_bytes = be32(total);
    rh->njoints     = be16((uint16_t)njoints);
    rh->pad_j       = 0u;
    rh->off_joints  = be32(off_joints);

    d64_rob_def_t *rd = (d64_rob_def_t *)(buf + sizeof(*rh));
    unsigned real_rob = 0u;

    for (unsigned r = 0u; r < rcount; ++r) {
        uint8_t mid = robot_mesh_slot ? robot_mesh_slot[r] : (uint8_t)(r < D64_MESH_COUNT ? r : 0u);
        if (tbl && r < tbl->nrobots) {
            const d64_pig_robot_t *src = &tbl->robots[r];
            int32_t hp = src->strength >> 16;
            if (hp < 15) hp = 15;
            if (hp > 10000) hp = 10000;
            int32_t sc = src->score_value;
            if (sc < 0) sc = 0;
            if (sc > 65535) sc = 65535;
            int32_t rad = 6;
            if (src->model_num >= 0 && (uint32_t)src->model_num < tbl->npofs)
                rad = tbl->pofs[src->model_num].rad >> 16;
            if (rad < 3) rad = 3;
            if (rad > 24) rad = 24;
            int32_t ng = src->n_guns;
            if (ng < 1) ng = 1;
            if (ng > 8) ng = 8;
            int32_t mass = src->mass >> 16;
            if (mass < 1) mass = 1;
            if (mass > 255) mass = 255;

            uint32_t max_wpn = is_d2 ? D64_WPN_MAX : D64_WPN_COUNT;
            rd[r].hp             = be16((uint16_t)hp);
            rd[r].score          = be16((uint16_t)sc);
            rd[r].mesh_id        = mid;
            rd[r].radius         = (uint8_t)rad;
            rd[r].weapon_type    = (src->weapon_type >= 0 && (uint32_t)src->weapon_type < max_wpn)
                                       ? (uint8_t)src->weapon_type : 0u;
            rd[r].n_guns         = (uint8_t)ng;
            rd[r].cloak_type     = src->cloak_type;
            rd[r].attack_type    = src->attack_type;
            rd[r].boss_flag      = src->boss_flag;
            rd[r].mass           = (uint8_t)mass;
            rd[r].contains_type  = (src->contains_type > 0) ? (uint8_t)src->contains_type : 0u;
            rd[r].contains_id    = (src->contains_id >= 0) ? (uint8_t)src->contains_id : 0u;
            rd[r].contains_count = (src->contains_count > 0) ? (uint8_t)src->contains_count : 0u;
            rd[r].contains_prob  = (src->contains_prob > 0) ? (uint8_t)src->contains_prob : 0u;
            rd[r].weapon_type2   = (is_d2 && src->weapon_type2 >= 0 && (uint32_t)src->weapon_type2 < max_wpn)
                                       ? (uint8_t)src->weapon_type2 : 0xffu;
            rd[r].d2_flags       = 0u;
            if (is_d2) {
                if (src->companion)    rd[r].d2_flags |= D64_ROB_D2_COMPANION;
                if (src->thief)        rd[r].d2_flags |= D64_ROB_D2_THIEF;
                if (src->kamikaze)     rd[r].d2_flags |= D64_ROB_D2_KAMIKAZE;
                if (src->energy_drain) rd[r].d2_flags |= D64_ROB_D2_EDRAIN;
            }
            rd[r].energy_blobs   = is_d2
                                       ? (uint8_t)(((src->smart_blobs & 0x0fu) << 4) | (src->energy_blobs & 0x0fu))
                                       : 0u;
            rd[r].badass         = is_d2 ? src->badass : 0u;
            for (int d = 0; d < 5; ++d) {
                int32_t fov = src->fov[d] >> 2;
                if (fov < -16384) fov = -16384;
                if (fov > 16384)  fov = 16384;
                int64_t fw = ((int64_t)src->firing_wait[d] * 30) >> 16;
                if (fw < 6) fw = 6;
                if (fw > 600) fw = 600;
                int32_t ms = src->max_speed[d] >> 16;
                if (ms < 0) ms = 0;
                if (ms > 255) ms = 255;
                int32_t cd = src->circle_dist[d] >> 16;
                if (cd < 0) cd = 0;
                if (cd > 255) cd = 255;
                int32_t rf = src->rapidfire[d];
                if (rf < 1) rf = 1;
                if (rf > 8) rf = 8;
                int32_t ev = src->evade[d];
                if (ev < 0) ev = 0;
                if (ev > 8) ev = 8;
                rd[r].fov_q14[d]         = bes16((int16_t)fov);
                rd[r].fire_wait_ticks[d] = be16((uint16_t)fw);
                rd[r].max_speed[d]       = (uint8_t)ms;
                rd[r].circle_dist[d]     = (uint8_t)cd;
                rd[r].rapidfire[d]       = (uint8_t)rf;
                rd[r].evade[d]           = (uint8_t)ev;
            }
            for (int g = 0; g < 2; ++g) {
                for (int k = 0; k < 3; ++k) {
                    int32_t gp = src->gun_points[g][k] >> 13;
                    if (gp < -32767) gp = -32767;
                    if (gp > 32767)  gp = 32767;
                    rd[r].gun_pts[g][k] = bes16((int16_t)gp);
                }
            }
            for (int st = 0; st < 5; ++st) {
                rd[r].anim_off[st] = be16(anim_off_tmp[r][st]);
                rd[r].anim_cnt[st] = anim_cnt_tmp[r][st];
            }
            rd[r].pad_anim = 0u;
            real_rob++;
        } else {
            static const int16_t  k_def_fov[5] = { 4096, 0, -4096, -8192, -16384 };
            static const uint16_t k_def_fw[5]  = { 75u, 60u, 45u, 35u, 25u };
            static const uint8_t  k_def_spd[5] = { 20u, 25u, 30u, 35u, 45u };
            static const uint8_t  k_def_cd[5]  = { 18u, 18u, 18u, 16u, 14u };
            static const uint8_t  k_def_rf[5]  = { 1u, 1u, 2u, 2u, 3u };
            static const uint8_t  k_def_ev[5]  = { 0u, 1u, 2u, 2u, 3u };
            uint16_t hp = (uint16_t)(40u + (r & 3u) * 20u);
            rd[r].hp             = be16(hp);
            rd[r].score          = be16(500u);
            rd[r].mesh_id        = mid;
            rd[r].radius         = (r == 17u || r == 23u) ? 14u : 6u;
            rd[r].weapon_type    = 0u;
            rd[r].n_guns         = 2u;
            rd[r].cloak_type     = 0u;
            rd[r].attack_type    = 0u;
            rd[r].boss_flag      = (r == 17u) ? 1u : (r == 23u ? 2u : 0u);
            rd[r].mass           = (r == 17u || r == 23u) ? 30u : 4u;
            rd[r].contains_type  = 7u;
            rd[r].contains_id    = 1u;
            rd[r].contains_count = 1u;
            rd[r].contains_prob  = 4u;
            for (int d = 0; d < 5; ++d) {
                rd[r].fov_q14[d]         = bes16(k_def_fov[d]);
                rd[r].fire_wait_ticks[d] = be16(k_def_fw[d]);
                rd[r].max_speed[d]       = k_def_spd[d];
                rd[r].circle_dist[d]     = k_def_cd[d];
                rd[r].rapidfire[d]       = k_def_rf[d];
                rd[r].evade[d]           = k_def_ev[d];
            }
            rd[r].gun_pts[0][0] = bes16(16);  rd[r].gun_pts[0][1] = 0; rd[r].gun_pts[0][2] = bes16(24);
            rd[r].gun_pts[1][0] = bes16(-16); rd[r].gun_pts[1][1] = 0; rd[r].gun_pts[1][2] = bes16(24);
            rd[r].weapon_type2  = 0xffu;
            rd[r].d2_flags      = 0u;
            rd[r].energy_blobs  = 0u;
            rd[r].badass        = 0u;
        }
    }

    if (njoints > 0u) {
        d64_rob_joint_t *oj = (d64_rob_joint_t *)(buf + off_joints);
        for (uint32_t j = 0u; j < njoints; ++j) {
            oj[j].sm  = jbuf[j].sm;
            oj[j].pad = 0u;
            oj[j].p   = bes16(jbuf[j].p);
            oj[j].b   = bes16(jbuf[j].b);
            oj[j].h   = bes16(jbuf[j].h);
        }
    }
    free(jbuf);

    printf("cook: DROB v3 table %u/%u real defs, %u joints (%u bytes)\n",
           real_rob, rcount, njoints, total);
    pack_add(D64_FID_ROBOTS, buf, total);
}

/* --- Cook Weapon Definition Table (DWPN: 30 D1 or up to 64 D2 entries x 32 B) --- */
static void cook_weapons(const d64_pig_tables_t *tbl)
{
    uint32_t wcount = (tbl && tbl->nweapons > D64_WPN_COUNT) ? tbl->nweapons : D64_WPN_COUNT;
    if (wcount > D64_WPN_MAX)
        wcount = D64_WPN_MAX;
    uint32_t total = align16((uint32_t)sizeof(d64_wpn_hdr_t) +
                             wcount * (uint32_t)sizeof(d64_wpn_def_t));
    uint8_t *buf = (uint8_t *)calloc(1, total);
    if (!buf) { g_pack_err = 1; return; }

    d64_wpn_hdr_t *wh = (d64_wpn_hdr_t *)buf;
    wh->magic       = be32(D64_WPN_MAGIC);
    wh->version     = be32(D64_PACK_VERSION);
    wh->count       = be16((uint16_t)wcount);
    wh->total_bytes = be32(total);

    d64_wpn_def_t *wd = (d64_wpn_def_t *)(buf + sizeof(*wh));
    unsigned real_wpn = 0u;

    for (unsigned w = 0u; w < wcount; ++w) {
        if (tbl && w < tbl->nweapons &&
            (tbl->weapons[w].strength[0] > 0 || tbl->weapons[w].speed[0] > 0 || tbl->weapons[w].fire_wait > 0)) {
            const d64_pig_weapon_t *src = &tbl->weapons[w];
            int32_t sr = src->damage_radius >> 16;
            if (sr < 0) sr = 0;
            if (sr > 255) sr = 255;
            int32_t eq4 = (int32_t)(((int64_t)src->energy_usage * 16) >> 16);
            if (eq4 < 0) eq4 = 0;
            if (eq4 > 255) eq4 = 255;
            int64_t fw = ((int64_t)src->fire_wait * 30) >> 16;
            if (fw < 2) fw = 2;
            if (fw > 600) fw = 600;
            int64_t lt = ((int64_t)src->lifetime * 30) >> 16;
            if (lt < 10) lt = 10;
            if (lt > 6000) lt = 6000;

            wd[w].render_type     = src->render_type;
            wd[w].model_id        = (src->model_num >= 0 && src->model_num < 255)
                                        ? (uint8_t)src->model_num : 0xffu;
            wd[w].homing          = src->homing_flag;
            wd[w].fire_count      = src->fire_count ? src->fire_count : 1u;
            wd[w].ammo_usage      = src->ammo_usage;
            wd[w].splash_radius   = (uint8_t)sr;
            wd[w].energy_q4       = (uint8_t)eq4;
            wd[w].pad             = 0u;
            wd[w].fire_wait_ticks = be16((uint16_t)fw);
            wd[w].lifetime_ticks  = be16((uint16_t)lt);
            for (int d = 0; d < 5; ++d) {
                int32_t dm = (src->strength[d] > 0) ? ((src->strength[d] + 32768) >> 16) : 0;
                if (dm < 0) dm = 0;
                if (dm > 65535) dm = 65535;
                int32_t sp = src->speed[d] >> 16;
                if (sp < 0) sp = 0;
                if (sp > 65535) sp = 65535;
                wd[w].damage[d] = be16((uint16_t)dm);
                wd[w].speed[d]  = be16((uint16_t)sp);
            }
            real_wpn++;
        } else {
            uint16_t def_dmg = 10u, def_spd = 120u, def_fw = 8u, def_lt = 300u;
            uint8_t def_hom = 0u, def_sr = 0u, def_en = 8u, def_am = 0u;
            if (w == 11u) { def_dmg = 4u; def_spd = 500u; def_fw = 2u; def_en = 0u; def_am = 1u; }
            else if (w == 14u) { def_dmg = 60u; def_spd = 150u; def_fw = 30u; def_sr = 8u; }
            else if (w == 15u) { def_dmg = 40u; def_spd = 90u; def_fw = 15u; def_hom = 1u; def_sr = 20u; def_am = 1u; def_en = 0u; }
            else if (w == 16u) { def_dmg = 30u; def_spd = 0u; def_fw = 15u; def_sr = 40u; def_am = 1u; def_en = 0u; }
            else if (w == 17u) { def_dmg = 25u; def_spd = 85u; def_fw = 15u; def_sr = 20u; def_am = 1u; def_en = 0u; }
            else if (w == 18u) { def_dmg = 199u; def_spd = 85u; def_fw = 15u; def_hom = 1u; def_sr = 80u; def_am = 1u; def_en = 0u; }
            else if (w == 20u) { def_dmg = 10u; def_spd = 200u; def_fw = 6u; }
            wd[w].render_type     = 2u;
            wd[w].model_id        = 0xffu;
            wd[w].homing          = def_hom;
            wd[w].fire_count      = 1u;
            wd[w].ammo_usage      = def_am;
            wd[w].splash_radius   = def_sr;
            wd[w].energy_q4       = def_en;
            wd[w].pad             = 0u;
            wd[w].fire_wait_ticks = be16(def_fw);
            wd[w].lifetime_ticks  = be16(def_lt);
            for (int d = 0; d < 5; ++d) {
                wd[w].damage[d] = be16(def_dmg);
                wd[w].speed[d]  = be16(def_spd);
            }
        }
    }

    printf("cook: DWPN table %u/%u real defs (%u bytes)\n",
           real_wpn, wcount, total);
    pack_add(D64_FID_WEAPONS, buf, total);
}

/* --- Cook UI Backdrops (DUI8) & Pre-Parsed Briefing (DBRF) --- */
static char *decode_txb_alloc(const d64_hog_t *hog, const char *name, size_t *out_len)
{
    size_t tlen = 0;
    if (!hog || !hog->file_data)
        return NULL;
    const uint8_t *txb = d64_hog_find(hog, name, &tlen);
    if (!txb || tlen == 0u)
        return NULL;
    char *txt = (char *)malloc(tlen + 1u);
    if (!txt)
        return NULL;
    d64_txb_decode(txb, tlen, txt);
    if (out_len) *out_len = tlen;
    return txt;
}

/* Map Descent 2 briefing $R<A..Y> letter codes to DESCENT2.HAM robot_id. */
static int map_d2_briefing_robot(char ch)
{
    static const int8_t k_d2_brf_rob[26] = {
        /* A..G */ 24, 25, -1, 26, 27, 28, 29,
        /* H..N */ 30, 51, 33, 36, 49, 38, 37,
        /* O..U */ 50, 39, 63, 40, 43, 42, 44,
        /* V..Z */ -1, 47, 48, 41, -1
    };
    if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z')
        return (int)k_d2_brf_rob[ch - 'A'];
    return -1;
}

/* Expand tabs to spaces (collapsing tab/adjacent-space runs cleanly) for bitmap font output. */
static size_t expand_brf_tabs(const char *src, size_t len, char *dst, size_t cap)
{
    size_t out = 0u;
    size_t i = 0u;
    while (i < len && (src[i] == '\t' || src[i] == ' '))
        i++;
    while (i < len && out + 1u < cap) {
        if (src[i] == '\t') {
            while (i < len && (src[i] == '\t' || src[i] == ' '))
                i++;
            if (out > 0u && dst[out - 1u] != ' ' && i < len)
                dst[out++] = ' ';
        } else {
            dst[out++] = src[i++];
        }
    }
    while (out > 0u && (dst[out - 1u] == ' ' || dst[out - 1u] == '\r'))
        out--;
    dst[out] = '\0';
    return out;
}

static void parse_txb_screen(const char *txt, size_t tlen, uint8_t scr_id,
                             uint8_t backdrop, uint8_t bx, uint8_t by,
                             uint8_t cols, uint8_t maxl, uint8_t category,
                             uint8_t max_pages, d64_brf_page_t *pages, uint32_t *npages)
{
    char mark[12];
    size_t mlen = (size_t)snprintf(mark, sizeof(mark), "$S%u", (unsigned)scr_id);
    const char *txt_end = txt + tlen;
    const char *p = NULL;
    const char *scan = txt;
    while (scan < txt_end) {
        const char *hit = strstr(scan, mark);
        if (!hit || hit >= txt_end)
            break;
        int at_bol = (hit == txt || hit[-1] == '\n' || hit[-1] == '\r');
        const char *after = hit + mlen;
        int at_delim = (after >= txt_end || *after == '\r' || *after == '\n' ||
                        *after == ' ' || *after == '\t');
        if (at_bol && at_delim) {
            p = hit;
            break;
        }
        scan = hit + 1;
    }
    if (!p) return;
    p = strchr(p, '\n');
    if (!p || p >= txt_end) return;
    p++;
    const char *end = txt_end;
    for (const char *s = p; s + 2 <= txt_end; ) {
        const char *hit = strstr(s, "$S");
        if (!hit || hit >= txt_end)
            break;
        if (hit == p || hit[-1] == '\n' || hit[-1] == '\r') {
            end = hit;
            break;
        }
        s = hit + 1;
    }

    uint8_t cur_col = 0u;
    int8_t cur_robot = -1;
    uint8_t emitted = 0u;
    while (p < end && *npages < D64_BRF_MAX_PAGES && emitted < max_pages) {
        d64_brf_page_t *pg = &pages[*npages];
        memset(pg, 0, sizeof(*pg));
        pg->screen_id = scr_id;
        pg->ui_backdrop = backdrop;
        pg->box_x = bx;
        pg->box_y = by;
        pg->category = category;
        pg->robot_id = cur_robot;

        int hit_page_break = 0;
        while (p < end && pg->line_count < maxl) {
            const char *nl = strchr(p, '\n');
            const char *le = (nl && nl < end) ? nl : end;
            size_t len = (size_t)(le - p);
            while (len && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
            if (len >= 2 && p[0] == '$') {
                if (p[1] == 'P') {
                    p = (nl && nl < end) ? nl + 1 : end;
                    cur_robot = -1;
                    hit_page_break = 1;
                    break;
                }
                if (p[1] == 'C' && len >= 3)
                    cur_col = (p[2] == '2') ? 1u : (p[2] == '3' ? 2u : 0u);
                else if (p[1] == 'R' && len >= 3) {
                    if (p[2] >= '0' && p[2] <= '9') {
                        int rid = 0;
                        for (size_t k = 2; k < len && p[k] >= '0' && p[k] <= '9'; ++k)
                            rid = rid * 10 + (p[k] - '0');
                        if (rid >= 0 && rid < (int)D64_ROB_MAX) {
                            cur_robot = (int8_t)rid;
                            pg->robot_id = cur_robot;
                        }
                    } else {
                        int rid = map_d2_briefing_robot(p[2]);
                        if (rid >= 0 && rid < (int)D64_ROB_MAX) {
                            cur_robot = (int8_t)rid;
                            pg->robot_id = cur_robot;
                        }
                    }
                }
                p = (nl && nl < end) ? nl + 1 : end;
                continue;
            }
            char clean[256];
            size_t clen = expand_brf_tabs(p, len, clean, sizeof(clean));
            if (clen == 0u) {
                /* Collapse leading or consecutive blank lines to keep pages compact. */
                if (pg->line_count > 0 && pg->lines[pg->line_count - 1][0] != '\0' && pg->line_count + 1 < maxl) {
                    pg->colors[pg->line_count] = cur_col;
                    pg->lines[pg->line_count][0] = '\0';
                    pg->line_count++;
                }
                p = (nl && nl < end) ? nl + 1 : end;
                continue;
            }
            size_t off = 0u;
            while (off < clen && pg->line_count < maxl) {
                size_t take = clen - off;
                if (take > cols) {
                    take = cols;
                    while (take > 0u && clean[off + take] != ' ') take--;
                    if (take == 0u) take = cols;
                }
                if (take >= D64_BRF_LINE_CHARS) take = D64_BRF_LINE_CHARS - 1u;
                memcpy(pg->lines[pg->line_count], clean + off, take);
                pg->lines[pg->line_count][take] = '\0';
                pg->colors[pg->line_count] = cur_col;
                pg->line_count++;
                off += take;
                while (off < clen && clean[off] == ' ') off++;
            }
            p = (nl && nl < end) ? nl + 1 : end;
        }
        /* Trim trailing blank line. */
        while (pg->line_count > 0 && pg->lines[pg->line_count - 1][0] == '\0')
            pg->line_count--;
        if (pg->line_count > 0) {
            (*npages)++;
            emitted++;
        } else if (!hit_page_break) {
            break;
        }
    }
}

static void parse_txb_subtitles(const char *txt, size_t tlen, uint8_t backdrop,
                                uint8_t bx, uint8_t by, uint8_t cols, uint8_t maxl,
                                uint8_t category, uint8_t max_pages,
                                d64_brf_page_t *pages, uint32_t *npages)
{
    const char *p = txt;
    const char *end = txt + tlen;
    uint8_t emitted = 0u;

    while (p < end && *npages < D64_BRF_MAX_PAGES && emitted < max_pages) {
        d64_brf_page_t *pg = &pages[*npages];
        memset(pg, 0, sizeof(*pg));
        pg->screen_id   = (uint8_t)(emitted + 1u);
        pg->ui_backdrop = backdrop;
        pg->box_x       = bx;
        pg->box_y       = by;
        pg->category    = category;
        pg->robot_id    = -1;

        while (p < end && pg->line_count < maxl) {
            const char *nl = strchr(p, '\n');
            const char *le = (nl && nl < end) ? nl : end;
            const char *s  = p;
            while (s < le && (*s == ' ' || *s == '\t')) s++;
            /* Strip two leading frame-number tokens (<start> <end>) if present. */
            const char *q = s;
            int n_nums = 0;
            while (n_nums < 2 && q < le && *q >= '0' && *q <= '9') {
                while (q < le && *q >= '0' && *q <= '9') q++;
                while (q < le && (*q == ' ' || *q == '\t')) q++;
                n_nums++;
            }
            if (n_nums == 2)
                s = q;
            size_t len = (size_t)(le - s);
            while (len > 0u && (s[len - 1u] == '\r' || s[len - 1u] == ' ' || s[len - 1u] == '\t'))
                len--;
            if (len > 0u && s[0] != ';') {
                uint8_t col = (s[0] == '[') ? 2u : 1u;
                char clean[256];
                size_t clen = expand_brf_tabs(s, len, clean, sizeof(clean));
                size_t off = 0u;
                while (off < clen && pg->line_count < maxl) {
                    size_t take = clen - off;
                    if (take > cols) {
                        take = cols;
                        while (take > 0u && clean[off + take] != ' ') take--;
                        if (take == 0u) take = cols;
                    }
                    if (take >= D64_BRF_LINE_CHARS) take = D64_BRF_LINE_CHARS - 1u;
                    memcpy(pg->lines[pg->line_count], clean + off, take);
                    pg->lines[pg->line_count][take] = '\0';
                    pg->colors[pg->line_count] = col;
                    pg->line_count++;
                    off += take;
                    while (off < clen && clean[off] == ' ') off++;
                }
            }
            p = (nl && nl < end) ? nl + 1 : end;
        }
        if (pg->line_count > 0u) {
            (*npages)++;
            emitted++;
        } else {
            break;
        }
    }
}

static void cook_ui_and_briefing(const d64_hog_t *hog)
{
    static const char *pcx_names[D64_UI_COUNT] = {
        "menu.pcx", "brief01.pcx", "brief02.pcx", "brief03.pcx", "moon01.pcx",
        "descent.pcx", "venus01.pcx", "merc01.pcx", "scores.pcx", "stars.pcx", "end01.pcx"
    };
    /* Descent 2 320x200 PCX fallbacks when D1 briefing/planet PCX lumps are absent. */
    static const char *pcx_fallbacks[D64_UI_COUNT] = {
        "menu.pcx", "end01.pcx", "end01.pcx", "end01.pcx", "end01.pcx",
        "descent.pcx", "end01.pcx", "end01.pcx", "scores.pcx", "stars.pcx", "end01.pcx"
    };
    for (unsigned i = 0; i < D64_UI_COUNT; ++i) {
        size_t rlen = 0;
        uint8_t pix[320 * 200];
        uint8_t pal[768];
        int decoded = 0;
        const uint8_t *raw = (hog && hog->file_data) ? d64_hog_find(hog, pcx_names[i], &rlen) : NULL;
        if ((!raw || rlen == 0u) && hog && hog->file_data && pcx_fallbacks[i])
            raw = d64_hog_find(hog, pcx_fallbacks[i], &rlen);
        if (raw && rlen > 0u) {
            uint16_t pw = 0, ph = 0;
            if (d64_pcx8_decode(raw, rlen, pix, sizeof(pix), &pw, &ph, pal) == 0 &&
                pw == 320 && ph == 200) {
                decoded = 1;
            }
        }
        if (!decoded) {
            make_synth_pal(pal);
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 320; ++x)
                    pix[y * 320 + x] = (uint8_t)((((x >> 4) + (y >> 4) + (int)i) & 7));
        }
        uint8_t tlut[512];
        d64_pal_rgb888_to_tlut5551_be(pal, tlut, 1);
        uint32_t off_tlut = align16((uint32_t)sizeof(d64_ui_hdr_t));
        uint32_t off_pix  = align16(off_tlut + 512u);
        uint32_t total    = align16(off_pix + 320u * 200u);
        uint8_t *buf = (uint8_t *)calloc(1, total);
        d64_ui_hdr_t *h = (d64_ui_hdr_t *)buf;
        h->magic = be32(D64_UI_MAGIC);
        h->version = be32(D64_PACK_VERSION);
        h->width = be16(320u);
        h->height = be16(200u);
        h->tlut_off = be32(off_tlut);
        h->pixel_off = be32(off_pix);
        h->total_bytes = be32(total);
        memcpy(buf + off_tlut, tlut, 512u);
        memcpy(buf + off_pix, pix, 320u * 200u);
        pack_add(D64_FID_UI_BASE + i, buf, total);
    }

    /* Decode & pre-wrap intro, per-level, credits, and ending pages offline. */
    d64_brf_page_t pages[D64_BRF_MAX_PAGES];
    memset(pages, 0, sizeof(pages));
    uint32_t npages = 0;

    size_t tlen = 0;
    char *txt = decode_txb_alloc(hog, "briefing.txb", &tlen);
    if (txt) {
        /* D1 intro briefing screens ($S1, $S2, $S3 robot showcase, $S4). */
        parse_txb_screen(txt, tlen, 1u, D64_UI_BRIEF1, 14u, 152u, 46u, 7u,  D64_BRF_CAT_INTRO, 1u, pages, &npages);
        parse_txb_screen(txt, tlen, 2u, D64_UI_BRIEF2, 16u, 24u,  45u, 15u, D64_BRF_CAT_INTRO, 4u, pages, &npages);
        parse_txb_screen(txt, tlen, 3u, D64_UI_BRIEF3, 16u, 24u,  45u, 15u, D64_BRF_CAT_INTRO, 7u, pages, &npages);
        parse_txb_screen(txt, tlen, 4u, D64_UI_BRIEF2, 16u, 24u,  45u, 15u, D64_BRF_CAT_INTRO, 2u, pages, &npages);
        /* Demo levels 1..7 mission briefings ($S5..$S13, including $S10 & $S13 robot intros). */
        static const struct { uint8_t scr; uint8_t ui; uint8_t lvl; uint8_t maxp; } lvl_brf[9] = {
            { 5u,  D64_UI_MOON1,  1u, 2u },
            { 6u,  D64_UI_MOON1,  2u, 2u },
            { 7u,  D64_UI_MOON1,  3u, 2u },
            { 8u,  D64_UI_VENUS1, 4u, 2u },
            { 9u,  D64_UI_VENUS1, 5u, 2u },
            { 10u, D64_UI_BRIEF3, 6u, 2u },
            { 11u, D64_UI_MERC1,  6u, 2u },
            { 12u, D64_UI_MERC1,  7u, 2u },
            { 13u, D64_UI_BRIEF3, 7u, 4u }
        };
        for (int i = 0; i < 9; ++i) {
            parse_txb_screen(txt, tlen, lvl_brf[i].scr, lvl_brf[i].ui, 16u, 22u, 45u, 15u,
                             lvl_brf[i].lvl, lvl_brf[i].maxp, pages, &npages);
        }
        free(txt);
    } else {
        /* Descent 2 briefings: intro.txb + robot.txb (authentic CRT monitor layout). */
        char *itxt = decode_txb_alloc(hog, "intro.txb", &tlen);
        if (itxt) {
            parse_txb_subtitles(itxt, tlen, D64_UI_BRIEF1, 18u, 26u, 45u, 14u,
                                D64_BRF_CAT_INTRO, 6u, pages, &npages);
            free(itxt);
        }
        char *rtxt = decode_txb_alloc(hog, "robot.txb", &tlen);
        if (rtxt) {
            for (uint8_t lvl = 1u; lvl <= 24u && npages < D64_BRF_MAX_PAGES - 8u; ++lvl) {
                parse_txb_screen(rtxt, tlen, lvl, D64_UI_BRIEF3, 18u, 26u, 29u, 15u,
                                 lvl, 6u, pages, &npages);
            }
            free(rtxt);
        }
    }

    /* Credits (credits.txb on stars.pcx). */
    char *ctxt = decode_txb_alloc(hog, "credits.txb", &tlen);
    if (ctxt && npages < D64_BRF_MAX_PAGES) {
        const char *p = ctxt, *end = ctxt + tlen;
        uint8_t emitted = 0;
        while (p < end && npages < D64_BRF_MAX_PAGES && emitted < 4u) {
            d64_brf_page_t *pg = &pages[npages];
            memset(pg, 0, sizeof(*pg));
            pg->screen_id = (uint8_t)(emitted + 1u);
            pg->ui_backdrop = D64_UI_STARS;
            pg->box_x = 18u;
            pg->box_y = 22u;
            pg->category = D64_BRF_CAT_CREDITS;
            pg->robot_id = -1;
            while (p < end && pg->line_count < 14u) {
                const char *nl = strchr(p, '\n');
                const char *le = nl ? nl : end;
                size_t len = (size_t)(le - p);
                while (len && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
                if (len > 0 && p[0] != ';') {
                    uint8_t col = 1u;
                    const char *s = p;
                    if (s[0] == '*') { col = 2u; s++; len--; }
                    else if (s[0] == '\t') { col = 0u; s++; len--; }
                    char clean[256];
                    size_t clen = expand_brf_tabs(s, len, clean, sizeof(clean));
                    if (clen >= D64_BRF_LINE_CHARS) clen = D64_BRF_LINE_CHARS - 1u;
                    memcpy(pg->lines[pg->line_count], clean, clen);
                    pg->lines[pg->line_count][clen] = '\0';
                    pg->colors[pg->line_count] = col;
                    pg->line_count++;
                }
                p = nl ? nl + 1 : end;
            }
            if (pg->line_count > 0) { npages++; emitted++; }
        }
        free(ctxt);
    }

    /* Ending (D1 ending.txb or D2 end.txb on end01.pcx). */
    char *etxt = decode_txb_alloc(hog, "ending.txb", &tlen);
    if (etxt) {
        parse_txb_screen(etxt, tlen, 1u, D64_UI_END1, 16u, 22u, 45u, 15u, D64_BRF_CAT_ENDING, 4u, pages, &npages);
        free(etxt);
    } else {
        etxt = decode_txb_alloc(hog, "end.txb", &tlen);
        if (etxt) {
            parse_txb_subtitles(etxt, tlen, D64_UI_END1, 18u, 26u, 45u, 14u,
                                D64_BRF_CAT_ENDING, 4u, pages, &npages);
            free(etxt);
        }
    }

    if (npages == 0) {
        d64_brf_page_t *pg = &pages[npages++];
        pg->screen_id = 1; pg->ui_backdrop = D64_UI_MOON1; pg->box_x = 16; pg->box_y = 40;
        pg->category = D64_BRF_CAT_INTRO;
        pg->robot_id = -1;
        pg->line_count = 3;
        pg->colors[0] = 2; snprintf(pg->lines[0], D64_BRF_LINE_CHARS, "DESCENT N64 MISSION BRIEFING");
        pg->colors[1] = 0; snprintf(pg->lines[1], D64_BRF_LINE_CHARS, "INFILTRATE LUNAR MINE SECTOR 1.");
        pg->colors[2] = 1; snprintf(pg->lines[2], D64_BRF_LINE_CHARS, "DESTROY HOSTILE ROBOTS AND REACTOR.");
    }

    uint32_t rob_pages = 0u;
    for (uint32_t i = 0u; i < npages; ++i) {
        if (pages[i].robot_id >= 0)
            rob_pages++;
    }
    printf("cook: briefing pages=%u (intro/levels/credits/ending, robot_previews=%u)\n",
           npages, rob_pages);
    uint32_t total = align16((uint32_t)sizeof(d64_brf_hdr_t) + npages * (uint32_t)sizeof(d64_brf_page_t));
    uint8_t *buf = (uint8_t *)calloc(1, total);
    d64_brf_hdr_t *bh = (d64_brf_hdr_t *)buf;
    bh->magic = be32(D64_BRF_MAGIC);
    bh->version = be32(D64_PACK_VERSION);
    bh->page_count = be32(npages);
    bh->total_bytes = be32(total);
    memcpy(buf + sizeof(*bh), pages, npages * sizeof(d64_brf_page_t));
    pack_add(D64_FID_BRIEFING, buf, total);
}

/* --- Cook SFX Bank (DSFX, 11025 Hz mono 4-bit IMA-ADPCM or synth s8 PCM) --- */
static const int16_t k_cook_ima_step[89] = {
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

static const int8_t k_cook_ima_index[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static void cook_sfx(const d64_pig_t *pig, const d64_pig_tables_t *tbl,
                     const d64_snd_t *snd, int is_s22, uint32_t *out_real_sfx)
{
    static const char *names[D64_SFX_COUNT] = {
        "laser03",  "doorhit",  "shit01",   "missile1",
        "door1o",   "power03",  "explode1", "siren01",
        "laser01",  "vulcan",   "laser05",  "plasma",
        "fusion",   "fusion2a", "flare",    "missile3",
        "dropbomb", "explode2", "ramfast",  "door1c",
        "gothost",  "power04",  "monitor",  "mtrl02",
        "laser04",  "robot01",  "cloakon",  "change1"
    };
    /* Shareware D1 fallback sound names (docs/formats/shareware-d1.md). */
    static const char *fallbacks[D64_SFX_COUNT] = {
        NULL,       NULL,       NULL,       NULL,
        NULL,       NULL,       NULL,       NULL,
        NULL,       NULL,       NULL,       "laser06",
        "laser07",  "laser12",  NULL,       "missile1",
        NULL,       NULL,       NULL,       NULL,
        NULL,       NULL,       NULL,       "mtrl01",
        NULL,       NULL,       NULL,       "beep02"
    };
    /* Descent 2 HAM!.sounds[] logical sound IDs for each D64_SFX_* slot. */
    static const uint8_t d2_ids[D64_SFX_COUNT] = {
        10u,  27u,  71u,  130u,
        144u, 81u,  11u,  32u,
        16u,  115u, 12u,  25u,
        24u,  34u,  23u,  132u,
        26u,  31u,  17u,  141u,
        91u,  62u,  157u, 93u,
        14u,  170u, 160u, 153u
    };
    if (out_real_sfx) *out_real_sfx = 0u;
    uint8_t *payloads[D64_SFX_COUNT] = { NULL };
    uint32_t sample_counts[D64_SFX_COUNT] = { 0 };
    uint32_t byte_lens[D64_SFX_COUNT] = { 0 };
    uint32_t sfx_flags[D64_SFX_COUNT] = { 0 };
    uint8_t *tmp = (uint8_t *)malloc(131072u);
    if (!tmp) {
        g_pack_err = 1;
        return;
    }

    unsigned real_sfx = 0;
    uint32_t total_samples = 0;
    for (unsigned i = 0; i < D64_SFX_COUNT; ++i) {
        size_t got = 0;
        int ok = 0;
        if (snd && tbl) {
            uint8_t lid = d2_ids[i];
            if (lid < tbl->nsounds && tbl->sounds[lid] != 0xffu) {
                uint32_t sidx = (uint32_t)tbl->sounds[lid];
                if (d64_snd_read_pcm(snd, sidx, tmp, 131072u, &got) == 0 && got > 0u)
                    ok = 1;
            }
            if (ok && is_s22) {
                size_t half = got / 2u;
                for (size_t k = 0u; k < half; ++k)
                    tmp[k] = tmp[k * 2u];
                got = half;
            }
            if (got > 65536u)
                got = 65536u;
        } else if (pig) {
            ok = (d64_pig_extract_sfx(pig, names[i], tmp, 65536u, &got) == 0 && got > 0);
            if (!ok && fallbacks[i])
                ok = (d64_pig_extract_sfx(pig, fallbacks[i], tmp, 65536u, &got) == 0 && got > 0);
        }
        if (ok) {
            int64_t sum = 0;
            for (size_t k = 0; k < got; ++k)
                sum += ((int32_t)tmp[k] - 128) * 256;
            int32_t dc_mean = (int32_t)(sum / (int64_t)got);

            uint32_t blen = (uint32_t)((got + 1u) / 2u);
            uint8_t *enc = (uint8_t *)calloc(1u, blen);
            if (!enc) {
                g_pack_err = 1;
                break;
            }
            int32_t pred = 0;
            int32_t idx = 0;
            for (size_t k = 0; k < got; ++k) {
                int32_t s = ((int32_t)tmp[k] - 128) * 256 - dc_mean;
                if (s > 32767)       s = 32767;
                else if (s < -32768) s = -32768;

                int32_t step = k_cook_ima_step[idx];
                int32_t diff = s - pred;
                uint8_t nib = 0u;
                if (diff < 0) {
                    nib = 8u;
                    diff = -diff;
                }
                int32_t vpdiff = step >> 3;
                if (diff >= step) { nib |= 4u; diff -= step; vpdiff += step; }
                step >>= 1;
                if (diff >= step) { nib |= 2u; diff -= step; vpdiff += step; }
                step >>= 1;
                if (diff >= step) { nib |= 1u; vpdiff += step; }

                if (nib & 8u) pred -= vpdiff;
                else          pred += vpdiff;
                if (pred > 32767)       pred = 32767;
                else if (pred < -32768) pred = -32768;

                idx += k_cook_ima_index[nib];
                if (idx < 0)       idx = 0;
                else if (idx > 88) idx = 88;

                if ((k & 1u) == 0u)
                    enc[k >> 1] = (uint8_t)(nib & 0x0fu);
                else
                    enc[k >> 1] |= (uint8_t)((nib & 0x0fu) << 4);
            }
            payloads[i]      = enc;
            sample_counts[i] = (uint32_t)got;
            byte_lens[i]     = blen;
            sfx_flags[i]     = D64_SFX_FLAG_ADPCM;
            total_samples   += (uint32_t)got;
            real_sfx++;
        } else {
            uint32_t n = 1102u; /* 0.10 s @ 11025 Hz synthetic fallback */
            int8_t *pcm = (int8_t *)malloc(n);
            if (!pcm) {
                g_pack_err = 1;
                break;
            }
            for (uint32_t k = 0; k < n; ++k) {
                double t = (double)k / 11025.0;
                double freq = 180.0 + (double)i * 65.0;
                double env = 1.0 - (double)k / (double)n;
                double v = sin(6.2831853 * freq * t) * env * 96.0;
                pcm[k] = (int8_t)v;
            }
            payloads[i]      = (uint8_t *)pcm;
            sample_counts[i] = n;
            byte_lens[i]     = n;
            sfx_flags[i]     = 0u;
            total_samples   += n;
        }
    }
    free(tmp);

    if (g_pack_err) {
        for (unsigned i = 0; i < D64_SFX_COUNT; ++i)
            free(payloads[i]);
        return;
    }

    uint32_t hdr_end = align16((uint32_t)sizeof(d64_sfx_hdr_t) + D64_SFX_COUNT * (uint32_t)sizeof(d64_sfx_entry_t));
    uint32_t cursor = hdr_end;
    uint32_t offs[D64_SFX_COUNT];
    for (unsigned i = 0; i < D64_SFX_COUNT; ++i) {
        offs[i] = cursor;
        cursor = align16(cursor + byte_lens[i]);
    }
    uint8_t *buf = (uint8_t *)calloc(1, cursor);
    if (!buf) {
        for (unsigned i = 0; i < D64_SFX_COUNT; ++i)
            free(payloads[i]);
        g_pack_err = 1;
        return;
    }
    d64_sfx_hdr_t *h = (d64_sfx_hdr_t *)buf;
    h->magic = be32(D64_SFX_MAGIC);
    h->version = be32(D64_PACK_VERSION);
    h->count = be32(D64_SFX_COUNT);
    h->total_bytes = be32(cursor);
    d64_sfx_entry_t *e = (d64_sfx_entry_t *)(buf + sizeof(*h));
    for (unsigned i = 0; i < D64_SFX_COUNT; ++i) {
        e[i].data_off = be32(offs[i]);
        e[i].sample_count = be32(sample_counts[i]);
        e[i].rate_hz = be32(D64_PIG_SFX_RATE);
        e[i].flags = be32(sfx_flags[i]);
        memcpy(buf + offs[i], payloads[i], byte_lens[i]);
        free(payloads[i]);
    }
    printf("cook: sfx bank %u/%u real ADPCM (%u bytes, %u total samples)\n",
           real_sfx, (unsigned)D64_SFX_COUNT, cursor, total_samples);
    if (out_real_sfx) *out_real_sfx = real_sfx;
    pack_add(D64_FID_SFX, buf, cursor);
}

/* ============================================================================
 * Reusable In-Memory Cooker & N64 ROM TOC0 Splicer (docs/formats/gmbk-wasm-patcher.md)
 * ============================================================================ */

int d64_cook_pack_mem(const uint8_t *hog_data, size_t hog_len,
                      const uint8_t *pig_data, size_t pig_len,
                      const uint8_t *gmbk_data, size_t gmbk_len,
                      int synth_mode,
                      uint8_t **out_pack, size_t *out_len,
                      d64_cook_info_t *info)
{
    if (out_pack) *out_pack = NULL;
    if (out_len)  *out_len  = 0u;
    if (info)     memset(info, 0, sizeof(*info));
    if (!out_pack || !out_len)
        return -1;

    pack_reset();

    int use_synth = (synth_mode != 0 || !hog_data || hog_len < 3u || !pig_data || pig_len < 8u);
    uint8_t pal_rgb[768];
    make_synth_pal(pal_rgb);

    d64_hog_t hog;
    d64_pig_t pig;
    memset(&hog, 0, sizeof(hog));
    memset(&pig, 0, sizeof(pig));
    int have_hog = 0, have_pig = 0;
    uint32_t edition = D64_EDITION_SYNTH;

    if (!use_synth) {
        if (d64_hog_open_mem(hog_data, hog_len, &hog) == 0)
            have_hog = 1;
        if (d64_pig_open_mem(pig_data, pig_len, &pig) == 0)
            have_pig = 1;
        if (!have_hog || !have_pig) {
            d64_hog_close(&hog);
            d64_pig_close(&pig);
            use_synth = 1;
            have_hog = 0;
            have_pig = 0;
        }
    }

    d64_pig_tables_t *pig_tbl = NULL;
    if (have_hog && have_pig && !use_synth) {
        if (d64_pal_load_vga6_mem(&hog, pal_rgb) == 0)
            printf("cook: loaded palette.256 (%u HOG members)\n", (unsigned)hog.nentries);

        pig_tbl = (d64_pig_tables_t *)calloc(1, sizeof(*pig_tbl));
        if (pig_tbl) {
            if (pig.data_off >= 0x10000u && d64_pig_parse_tables(&pig, pig_tbl) == 0) {
                edition = D64_EDITION_D1_REG;
                printf("cook: detected Registered D1 v1.4a (ntex=%u bitmaps=%u sounds=%u effects=%u wall_anims=%u robots=%u weapons=%u powerups=%u pofs=%u)\n",
                       (unsigned)pig.ntex, (unsigned)pig.nbitmaps, (unsigned)pig.nsounds,
                       pig_tbl->neffects, pig_tbl->nwall_anims, pig_tbl->nrobots,
                       pig_tbl->nweapons, pig_tbl->npowerups, pig_tbl->npofs);
            } else if (pig.data_off == 0u && d64_pig_parse_shareware_tables(&hog, &pig, pig_tbl) == 0) {
                edition = D64_EDITION_D1_SHAREWARE;
                printf("cook: detected Shareware D1 desc14sw (ntex=%u bitmaps=%u sounds=%u effects=%u wall_anims=%u robots=%u weapons=%u powerups=%u pofs=%u reactor=%d ship=%d exit=%d/%d)\n",
                       (unsigned)pig.ntex, (unsigned)pig.nbitmaps, (unsigned)pig.nsounds,
                       pig_tbl->neffects, pig_tbl->nwall_anims, pig_tbl->nrobots,
                       pig_tbl->nweapons, pig_tbl->npowerups, pig_tbl->npofs,
                       (int)pig_tbl->reactor_modelnum, (int)pig_tbl->player_ship_model,
                       (int)pig_tbl->exit_modelnum, (int)pig_tbl->destroyed_exit_modelnum);
            } else {
                free(pig_tbl);
                pig_tbl = NULL;
            }
        }
    }

    uint32_t level_count = 0u;
    uint32_t main_level_count = 0u;
    uint32_t secret_count = 0u;
    uint8_t secret_entry_lvl[6];
    memset(secret_entry_lvl, 0xff, sizeof(secret_entry_lvl));

    if (!use_synth && have_hog) {
        d64_rdl_mine_t *mine = (d64_rdl_mine_t *)malloc(sizeof(*mine));
        d64_rdl_game_t *game = (d64_rdl_game_t *)malloc(sizeof(*game));
        if (mine && game) {
            for (uint16_t li = 0; li < D64_MAX_LEVELS; ++li) {
                char lname[32];
                size_t llen = 0;
                snprintf(lname, sizeof(lname), "level%02u.rdl", (unsigned)(li + 1u));
                const uint8_t *lvl = d64_hog_find(&hog, lname, &llen);
                if (!lvl) {
                    snprintf(lname, sizeof(lname), "level%02u.sdl", (unsigned)(li + 1u));
                    lvl = d64_hog_find(&hog, lname, &llen);
                }
                if (!lvl || llen == 0u)
                    continue;
                if (d64_rdl_parse_mine(lvl, llen, mine) == 0) {
                    int has_game = (d64_rdl_parse_game(lvl, llen, game) == 0);
                    if (cook_level((uint16_t)level_count, &hog, mine, has_game ? game : NULL,
                                   have_pig ? &pig : NULL, pig_tbl, pal_rgb) == 0) {
                        level_count++;
                    }
                }
            }
            main_level_count = level_count;

            /* Cook Descent 1 Registered secret levels levelS1..S3.rdl (entered from L10, L21, L24). */
            {
                static const char *k_d1_secrets[3] = {
                    "levelS1.rdl", "levelS2.rdl", "levelS3.rdl"
                };
                static const uint8_t k_d1_secret_entries[3] = { 9u, 20u, 23u };
                for (unsigned si = 0u; si < 3u && level_count < D64_MAX_LEVELS; ++si) {
                    size_t llen = 0u;
                    const uint8_t *lvl = d64_hog_find(&hog, k_d1_secrets[si], &llen);
                    if (!lvl || llen == 0u)
                        continue;
                    if (d64_rdl_parse_mine(lvl, llen, mine) == 0) {
                        int has_game = (d64_rdl_parse_game(lvl, llen, game) == 0);
                        if (cook_level((uint16_t)level_count, &hog, mine, has_game ? game : NULL,
                                       have_pig ? &pig : NULL, pig_tbl, pal_rgb) == 0) {
                            secret_entry_lvl[secret_count] = k_d1_secret_entries[si];
                            secret_count++;
                            level_count++;
                        }
                    }
                }
            }
        }
        free(mine);
        free(game);
    }

    if (level_count == 0u) {
        uint8_t *plvl = (uint8_t *)malloc(128u * 1024u);
        size_t plen = 0;
        d64_rdl_mine_t *mine = (d64_rdl_mine_t *)malloc(sizeof(*mine));
        if (!plvl || !mine ||
            d64_rdl_make_synth_corridor_plvl(plvl, 128u * 1024u, &plen, 40, 80, 24) != 0 ||
            d64_rdl_parse_mine(plvl, plen, mine) != 0 ||
            cook_level(0, NULL, mine, NULL, NULL, NULL, pal_rgb) != 0) {
            free(plvl);
            free(mine);
            free(pig_tbl);
            d64_pig_close(&pig);
            d64_hog_close(&hog);
            pack_reset();
            return -1;
        }
        level_count = 1u;
        main_level_count = 1u;
        secret_count = 0u;
        memset(secret_entry_lvl, 0xff, sizeof(secret_entry_lvl));
        free(plvl);
        free(mine);
        free(pig_tbl);
        pig_tbl = NULL;
        use_synth = 1;
        edition = D64_EDITION_SYNTH;
    }

    uint32_t pof_ok = 0u, real_sfx = 0u, song_count = 0u;
    cook_meshes(have_pig && !use_synth ? &pig : NULL, pig_tbl, pal_rgb, 0,
                NULL, NULL, NULL, NULL, NULL, &pof_ok);
    cook_sprites(have_pig && !use_synth ? &pig : NULL, pig_tbl, pal_rgb);
    cook_robots(pig_tbl, 0, NULL);
    cook_weapons(pig_tbl);
    cook_ui_and_briefing(have_hog && !use_synth ? &hog : NULL);
    cook_sfx(have_pig && !use_synth ? &pig : NULL, NULL, NULL, 0, &real_sfx);

    /* Cook MIDI music (MIDD + MIDB) directly via pure C99 cooker! */
    {
        uint8_t *midd = NULL, *midb = NULL;
        size_t midd_len = 0u, midb_len = 0u;
        if (d64_midi_cook_hog(have_hog && !use_synth ? &hog : NULL,
                              gmbk_data, gmbk_len, use_synth,
                              &midd, &midd_len, &midb, &midb_len, &song_count) == 0 &&
            midd && midb && midd_len > 0u && midb_len > 0u) {
            printf("cook: MIDI bank %u songs (MIDD=%uB MIDB=%uB)\n",
                   song_count, (unsigned)midd_len, (unsigned)midb_len);
            pack_add(D64_FID_MIDD, midd, (uint32_t)midd_len);
            pack_add(D64_FID_MIDB, midb, (uint32_t)midb_len);
        } else {
            free(midd);
            free(midb);
        }
    }

    uint32_t tex_count = pig.ntex;
    free(pig_tbl);
    d64_pig_close(&pig);
    d64_hog_close(&hog);

    /* Manifest */
    uint8_t *mbuf = (uint8_t *)calloc(1, sizeof(d64_manifest_hdr_t));
    if (!mbuf) {
        pack_reset();
        return -1;
    }
    d64_manifest_hdr_t *mh = (d64_manifest_hdr_t *)mbuf;
    mh->magic       = be32(D64_FTAB_MAGIC);
    mh->version     = be32(D64_PACK_VERSION);
    mh->level_count = be32(level_count);
    mh->ui_count    = be32(D64_UI_COUNT);
    mh->sfx_count   = be32(D64_SFX_COUNT);
    mh->flags            = be32((use_synth ? 0u : D64_GAME_FLAG_D1) |
                                (song_count > 0u ? D64_GAME_FLAG_MIDI : 0u));
    mh->main_level_count = (uint8_t)main_level_count;
    mh->secret_count     = (uint8_t)secret_count;
    memcpy(mh->secret_entry_lvl, secret_entry_lvl, sizeof(mh->secret_entry_lvl));
    pack_add(D64_FID_MANIFEST, mbuf, (uint32_t)sizeof(d64_manifest_hdr_t));

    if (pack_serialize_mem(out_pack, out_len) != 0)
        return -1;

    if (info) {
        info->edition     = edition;
        info->level_count = level_count;
        info->pof_count   = pof_ok;
        info->tex_count   = tex_count;
        info->sfx_count   = real_sfx;
        info->song_count  = song_count;
        info->pack_bytes  = (uint32_t)(*out_len);
    }
    return 0;
}

int d64_patch_rom_mem(const uint8_t *base_rom, size_t base_len,
                      const uint8_t *pack, size_t pack_len,
                      uint8_t **out_rom, size_t *out_len)
{
    if (out_rom) *out_rom = NULL;
    if (out_len) *out_len = 0u;
    if (!base_rom || base_len < 0x5000u || !pack || pack_len == 0u || !out_rom || !out_len)
        return -1;

    /* Scan base_rom[0x1000..0x5000] at 16-byte steps for libdragon rompak "TOC0". */
    size_t toc_off = 0u;
    for (size_t off = 0x1000u; off + 16u <= 0x5000u && off + 16u <= base_len; off += 16u) {
        if (memcmp(base_rom + off, "TOC0", 4) == 0) {
            toc_off = off;
            break;
        }
    }
    if (toc_off == 0u)
        return -1;

    uint16_t entry_size  = rd_be16_buf(base_rom + toc_off + 12u);
    uint16_t num_entries = rd_be16_buf(base_rom + toc_off + 14u);
    if (entry_size < 16u || num_entries == 0u ||
        toc_off + 16u + (size_t)entry_size * (size_t)num_entries > base_len) {
        return -1;
    }

    size_t pack_ent_off = 0u;
    uint32_t pack_rom_off = 0u;
    for (uint16_t i = 0; i < num_entries; ++i) {
        size_t eo = toc_off + 16u + (size_t)i * (size_t)entry_size;
        const char *ename = (const char *)(base_rom + eo + 8u);
        size_t maxn = (size_t)entry_size - 8u;
        size_t elen = 0;
        while (elen < maxn && ename[elen] != '\0') elen++;
        if (elen >= 5u && memcmp(ename + elen - 5u, ".pack", 5) == 0) {
            pack_ent_off = eo;
            pack_rom_off = rd_be32_buf(base_rom + eo + 0u);
            break;
        }
    }
    if (pack_ent_off == 0u || (size_t)pack_rom_off > base_len)
        return -1;

    const size_t max_rom = 64u * 1024u * 1024u;
    if (pack_len > max_rom - (size_t)pack_rom_off)
        return -1;

    size_t padded = ((size_t)pack_rom_off + pack_len + 255u) & ~255u;
    if (padded > max_rom)
        return -1;

    uint8_t *rom = (uint8_t *)calloc(1, padded);
    if (!rom)
        return -1;
    memcpy(rom, base_rom, (size_t)pack_rom_off);
    memcpy(rom + pack_rom_off, pack, pack_len);
    wr_be32(rom + pack_ent_off + 4u, (uint32_t)pack_len);

    *out_rom = rom;
    *out_len = padded;
    return 0;
}

/* ============================================================================
 * In-Memory Descent 2 Cooker (docs/formats/d2-ham-pig-snd.md, gmbk-wasm-patcher.md §5)
 * ============================================================================ */

static int str_eq_ci_cook(const char *a, const char *b)
{
    while (*a && *b) {
        int ca = (*a >= 'A' && *a <= 'Z') ? (*a + ('a' - 'A')) : *a;
        int cb = (*b >= 'A' && *b <= 'Z') ? (*b + ('a' - 'A')) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static const char *vfile_basename(const char *p)
{
    const char *base = p;
    if (!p)
        return "";
    for (const char *s = p; *s; ++s) {
        if (*s == '/' || *s == '\\')
            base = s + 1;
    }
    return base;
}

static const d64_cook_vfile_t *find_vfile_ci(const d64_cook_vfile_t *files, size_t nfiles,
                                             const char *want_name)
{
    if (!files || !want_name || !want_name[0])
        return NULL;
    for (size_t i = 0u; i < nfiles; ++i) {
        if (!files[i].name || !files[i].data || files[i].len == 0u)
            continue;
        if (str_eq_ci_cook(vfile_basename(files[i].name), want_name))
            return &files[i];
    }
    return NULL;
}

static uint32_t parse_d2_mn2(const d64_hog_t *hog,
                             char names_out[][32], uint32_t max_levels,
                             char sec_names_out[][32], uint8_t sec_entry_out[6],
                             uint32_t *out_nsecrets)
{
    size_t mlen = 0u;
    const uint8_t *raw = hog ? d64_hog_find(hog, "d2.mn2", &mlen) : NULL;
    if (out_nsecrets)
        *out_nsecrets = 0u;
    if (sec_entry_out)
        memset(sec_entry_out, 0xff, 6u);
    if (!raw || mlen == 0u)
        return 0u;

    uint32_t want = 0u, got = 0u;
    uint32_t want_sec = 0u, got_sec = 0u;
    int section = 0; /* 0=header, 1=levels, 2=secrets */
    const char *p = (const char *)raw;
    const char *end = p + mlen;

    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *s = p;
        while (s < le && (*s == ' ' || *s == '\t')) s++;
        size_t len = (size_t)(le - s);
        while (len > 0u && (s[len - 1u] == '\r' || s[len - 1u] == ' ' || s[len - 1u] == '\t'))
            len--;
        p = nl ? nl + 1 : end;

        if (len == 0u || s[0] == ';')
            continue;
        if (len >= 10u && strncmp(s, "num_levels", 10) == 0) {
            const char *eq = (const char *)memchr(s, '=', len);
            if (eq) {
                long v = strtol(eq + 1, NULL, 10);
                if (v > 0) {
                    want = (uint32_t)v;
                    if (want > max_levels) want = max_levels;
                    section = 1;
                }
            }
            continue;
        }
        if (len >= 11u && strncmp(s, "num_secrets", 11) == 0) {
            const char *eq = (const char *)memchr(s, '=', len);
            if (eq) {
                long v = strtol(eq + 1, NULL, 10);
                if (v > 0) {
                    want_sec = (uint32_t)v;
                    if (want_sec > 6u) want_sec = 6u;
                    section = 2;
                }
            }
            continue;
        }

        if (section == 1 && got < want && got < max_levels) {
            size_t flen = len;
            for (size_t k = 0u; k < flen; ++k) {
                if (s[k] == ',' || s[k] == ';' || s[k] == ' ' || s[k] == '\t') {
                    flen = k;
                    break;
                }
            }
            if (flen > 0u && flen < 32u) {
                memcpy(names_out[got], s, flen);
                names_out[got][flen] = '\0';
                got++;
            }
        } else if (section == 2 && got_sec < want_sec && got_sec < 6u) {
            const char *comma = (const char *)memchr(s, ',', len);
            size_t flen = comma ? (size_t)(comma - s) : len;
            while (flen > 0u && (s[flen - 1u] == ' ' || s[flen - 1u] == '\t'))
                flen--;
            if (flen > 0u && flen < 32u) {
                uint8_t entry_idx = 0xffu;
                if (comma) {
                    long ev = strtol(comma + 1, NULL, 10);
                    if (ev >= 1 && ev <= 32)
                        entry_idx = (uint8_t)(ev - 1);
                }
                if (sec_names_out) {
                    memcpy(sec_names_out[got_sec], s, flen);
                    sec_names_out[got_sec][flen] = '\0';
                }
                if (sec_entry_out)
                    sec_entry_out[got_sec] = entry_idx;
                got_sec++;
            }
        }
    }
    if (out_nsecrets)
        *out_nsecrets = got_sec;
    return got;
}

typedef struct {
    char      name[32];
    d64_pig_t pig;
    int       valid;
} d2_pig_cache_entry_t;

static const d64_pig_t *d2_get_planet_pig_mem(const d64_cook_vfile_t *files, size_t nfiles,
                                              const char *pal_name,
                                              const d64_pig_tables_t *tbl,
                                              d2_pig_cache_entry_t cache[8], unsigned *ncache,
                                              const d64_pig_t *fallback_pig)
{
    if (!pal_name || !pal_name[0])
        return fallback_pig;
    char pig_fname[32];
    size_t i = 0u;
    while (pal_name[i] && pal_name[i] != '.' && i + 5u < sizeof(pig_fname)) {
        pig_fname[i] = pal_name[i];
        i++;
    }
    memcpy(pig_fname + i, ".PIG", 5u);

    for (unsigned c = 0u; c < *ncache; ++c) {
        if (str_eq_ci_cook(cache[c].name, pig_fname))
            return cache[c].valid ? &cache[c].pig : fallback_pig;
    }

    if (*ncache < 8u) {
        d2_pig_cache_entry_t *ent = &cache[(*ncache)++];
        memset(ent, 0, sizeof(*ent));
        snprintf(ent->name, sizeof(ent->name), "%s", pig_fname);
        const d64_cook_vfile_t *vf = find_vfile_ci(files, nfiles, pig_fname);
        if (vf &&
            d64_pig_open_mem(vf->data, vf->len, &ent->pig) == 0 &&
            d64_pig_attach_ham_textures(&ent->pig, tbl) == 0) {
            ent->valid = 1;
            printf("cook: loaded D2 planet PIG %s (%u bitmaps)\n", pig_fname, (unsigned)ent->pig.nbitmaps);
            return &ent->pig;
        }
        d64_pig_close(&ent->pig);
    }
    return fallback_pig;
}

int d64_cook_pack_d2_mem(const d64_cook_vfile_t *files, size_t nfiles,
                         const uint8_t *gmbk_data, size_t gmbk_len,
                         uint8_t **out_pack, size_t *out_len,
                         d64_cook_info_t *info)
{
    if (out_pack) *out_pack = NULL;
    if (out_len)  *out_len  = 0u;
    if (info)     memset(info, 0, sizeof(*info));
    if (!out_pack || !out_len || !files || nfiles == 0u)
        return -1;

    pack_reset();

    const d64_cook_vfile_t *vf_hog = find_vfile_ci(files, nfiles, "DESCENT2.HOG");
    const d64_cook_vfile_t *vf_ham = find_vfile_ci(files, nfiles, "DESCENT2.HAM");
    if (!vf_hog || !vf_ham) {
        fprintf(stderr, "cook: missing required DESCENT2.HOG or DESCENT2.HAM\n");
        return -1;
    }

    d64_hog_t hog;
    memset(&hog, 0, sizeof(hog));
    if (d64_hog_open_mem(vf_hog->data, vf_hog->len, &hog) != 0) {
        fprintf(stderr, "cook: failed opening DESCENT2.HOG (%u bytes)\n", (unsigned)vf_hog->len);
        return -1;
    }

    d64_pig_tables_t *tbl = (d64_pig_tables_t *)calloc(1, sizeof(*tbl));
    if (!tbl || d64_ham_parse(vf_ham->data, vf_ham->len, tbl) != 0) {
        fprintf(stderr, "cook: failed parsing HAM! v3 DESCENT2.HAM (%u bytes)\n", (unsigned)vf_ham->len);
        free(tbl);
        d64_hog_close(&hog);
        return -1;
    }

    printf("cook: detected Descent 2 Registered HAM! v3 (tmaps=%u sounds=%u vclips=%u eclips=%u wclips=%u robots=%u weapons=%u powerups=%u pofs=%u objbm=%u reactors=%u ship=%d)\n",
           tbl->ntmaps, tbl->nsounds, tbl->nvclips, tbl->neffects, tbl->nwall_anims,
           tbl->nrobots, tbl->nweapons, tbl->npowerups, tbl->npofs,
           tbl->nobj_bitmaps, tbl->nreactors, (int)tbl->player_ship_model);

    uint8_t base_pal[768];
    make_synth_pal(base_pal);
    if (d64_pal_load_named_mem(&hog, "groupa.256", base_pal) != 0)
        (void)d64_pal_load_named_mem(&hog, "default.256", base_pal);

    d2_pig_cache_entry_t pig_cache[8];
    unsigned npig_cache = 0u;
    memset(pig_cache, 0, sizeof(pig_cache));
    const d64_pig_t *groupa_pig = d2_get_planet_pig_mem(files, nfiles, "GROUPA.256", tbl,
                                                        pig_cache, &npig_cache, NULL);
    if (!groupa_pig) {
        fprintf(stderr, "cook: missing or invalid required GROUPA.PIG for Descent 2\n");
        for (unsigned c = 0u; c < npig_cache; ++c) d64_pig_close(&pig_cache[c].pig);
        free(tbl);
        d64_hog_close(&hog);
        pack_reset();
        return -1;
    }

    d64_snd_t snd;
    memset(&snd, 0, sizeof(snd));
    int have_snd = 0, is_s22 = 0;
    const d64_cook_vfile_t *vf_s11 = find_vfile_ci(files, nfiles, "DESCENT2.S11");
    const d64_cook_vfile_t *vf_s22 = find_vfile_ci(files, nfiles, "DESCENT2.S22");
    if (vf_s11 && d64_snd_open_mem(vf_s11->data, vf_s11->len, &snd) == 0) {
        have_snd = 1;
        printf("cook: opened DESCENT2.S11 (%u DSND samples @ 11025 Hz)\n", (unsigned)snd.nsounds);
    } else if (vf_s22 && d64_snd_open_mem(vf_s22->data, vf_s22->len, &snd) == 0) {
        have_snd = 1;
        is_s22 = 1;
        printf("cook: opened DESCENT2.S22 (%u DSND samples @ 22050 Hz, 2:1 downsample)\n", (unsigned)snd.nsounds);
    }

    char mn2_names[D64_MAX_LEVELS][32];
    char sec_names[6][32];
    uint8_t parsed_sec_entry[6];
    uint32_t n_sec = 0u;
    uint32_t n_mn2 = parse_d2_mn2(&hog, mn2_names, D64_MAX_LEVELS,
                                  sec_names, parsed_sec_entry, &n_sec);
    if (n_mn2 == 0u) {
        /* Fallback canonical 24 main campaign .rl2 filenames */
        static const char k_sets[6] = { 'a', 'b', 'c', 'd', 'e', 'f' };
        for (uint32_t s = 0u; s < 6u && n_mn2 < D64_MAX_LEVELS; ++s) {
            for (uint32_t m = 1u; m <= 4u && n_mn2 < D64_MAX_LEVELS; ++m)
                snprintf(mn2_names[n_mn2++], 32, "d2lev%c-%u.rl2", k_sets[s], m);
        }
    }
    if (n_sec == 0u) {
        static const char k_sets[6] = { 'a', 'b', 'c', 'd', 'e', 'f' };
        static const uint8_t k_def_entry[6] = { 0u, 4u, 8u, 12u, 16u, 20u };
        for (uint32_t s = 0u; s < 6u; ++s) {
            snprintf(sec_names[s], sizeof(sec_names[s]), "d2lev%c-s.rl2", k_sets[s]);
            parsed_sec_entry[s] = k_def_entry[s];
        }
        n_sec = 6u;
    }

    uint8_t used_robots[D64_MAX_ROBOT_TYPES];
    uint8_t used_reactors[D64_MAX_REACTORS];
    memset(used_robots, 0, sizeof(used_robots));
    memset(used_reactors, 0, sizeof(used_reactors));
    used_reactors[0] = 1u;

    uint32_t level_count = 0u;
    uint32_t main_level_count = 0u;
    uint32_t secret_count = 0u;
    uint8_t secret_entry_lvl[6];
    memset(secret_entry_lvl, 0xff, sizeof(secret_entry_lvl));

    d64_rdl_mine_t *mine = (d64_rdl_mine_t *)malloc(sizeof(*mine));
    d64_rdl_game_t *game = (d64_rdl_game_t *)malloc(sizeof(*game));
    if (mine && game) {
        for (uint32_t pass = 0u; pass < 2u; ++pass) {
            uint32_t count_this = (pass == 0u) ? n_mn2 : n_sec;
            if (pass == 1u)
                main_level_count = level_count;
            for (uint32_t li = 0u; li < count_this && level_count < D64_MAX_LEVELS; ++li) {
                const char *fname = (pass == 0u) ? mn2_names[li] : sec_names[li];
                size_t llen = 0u;
                const uint8_t *lvl = d64_hog_find(&hog, fname, &llen);
                if (!lvl || llen == 0u)
                    continue;
                if (d64_rdl_parse_mine(lvl, llen, mine) != 0) {
                    printf("cook: WARNING failed parsing RL2 mine %s\n", fname);
                    continue;
                }
                int has_game = (d64_rdl_parse_game(lvl, llen, game) == 0);
                if (has_game) {
                    for (uint16_t oi = 0u; oi < game->nobjects; ++oi) {
                        const d64_rdl_object_t *o = &game->objects[oi];
                        if (o->type == D64_RDL_OBJ_ROBOT) {
                            if (o->id < D64_MAX_ROBOT_TYPES)
                                used_robots[o->id] = 1u;
                            if (o->contains_type == D64_RDL_OBJ_ROBOT &&
                                o->contains_id < D64_MAX_ROBOT_TYPES)
                                used_robots[o->contains_id] = 1u;
                        } else if (o->type == D64_RDL_OBJ_CNTRLCEN) {
                            if (o->id < D64_MAX_REACTORS)
                                used_reactors[o->id] = 1u;
                        }
                    }
                    for (uint16_t mi = 0u; mi < game->nmatcens; ++mi) {
                        for (unsigned b = 0u; b < 32u; ++b) {
                            if ((game->matcens[mi].robot_flags & (1u << b)) && b < D64_MAX_ROBOT_TYPES)
                                used_robots[b] = 1u;
                            if ((game->matcens[mi].robot_flags_hi & (1u << b)) && (b + 32u) < D64_MAX_ROBOT_TYPES)
                                used_robots[b + 32u] = 1u;
                        }
                    }
                }

                uint8_t lvl_pal[768];
                memcpy(lvl_pal, base_pal, sizeof(lvl_pal));
                if (mine->palette_name[0]) {
                    if (d64_pal_load_named_mem(&hog, mine->palette_name, lvl_pal) != 0)
                        memcpy(lvl_pal, base_pal, sizeof(lvl_pal));
                }
                const d64_pig_t *lvl_pig = d2_get_planet_pig_mem(files, nfiles, mine->palette_name, tbl,
                                                                 pig_cache, &npig_cache, groupa_pig);
                if (cook_level((uint16_t)level_count, &hog, mine, has_game ? game : NULL,
                               lvl_pig, tbl, lvl_pal) == 0) {
                    if (pass == 1u && secret_count < 6u) {
                        secret_entry_lvl[secret_count] = parsed_sec_entry[li];
                        secret_count++;
                    }
                    level_count++;
                }
            }
        }
    }
    free(mine);
    free(game);

    /* Also mark any robot spawned by contains_type == ROBOT on an already-used robot archetype. */
    for (unsigned r = 0u; r < tbl->nrobots && r < D64_MAX_ROBOT_TYPES; ++r) {
        if (used_robots[r] && tbl->robots[r].contains_type == (int8_t)D64_RDL_OBJ_ROBOT &&
            tbl->robots[r].contains_id >= 0 && (uint32_t)tbl->robots[r].contains_id < D64_MAX_ROBOT_TYPES) {
            used_robots[(uint32_t)tbl->robots[r].contains_id] = 1u;
        }
    }

    if (level_count == 0u) {
        fprintf(stderr, "cook: D2 produced 0 levels\n");
        if (have_snd) d64_snd_close(&snd);
        for (unsigned c = 0u; c < npig_cache; ++c) d64_pig_close(&pig_cache[c].pig);
        free(tbl);
        d64_hog_close(&hog);
        pack_reset();
        return -1;
    }

    uint8_t  robot_mesh_slot[D64_ROB_MAX];
    uint8_t  reactor_mesh_slot[D64_MAX_REACTORS];
    uint32_t reactor_mesh_base = 0u;
    uint32_t pof_ok = 0u, real_sfx = 0u, song_count = 0u;

    cook_meshes(groupa_pig, tbl, base_pal, 1, used_robots, used_reactors,
                robot_mesh_slot, reactor_mesh_slot, &reactor_mesh_base, &pof_ok);
    cook_sprites(groupa_pig, tbl, base_pal);
    cook_robots(tbl, 1, robot_mesh_slot);
    cook_weapons(tbl);
    cook_ui_and_briefing(&hog);
    cook_sfx(NULL, tbl, have_snd ? &snd : NULL, is_s22, &real_sfx);

    {
        uint8_t *midd = NULL, *midb = NULL;
        size_t midd_len = 0u, midb_len = 0u;
        if (d64_midi_cook_hog(&hog, gmbk_data, gmbk_len, 0,
                              &midd, &midd_len, &midb, &midb_len, &song_count) == 0 &&
            midd && midb && midd_len > 0u && midb_len > 0u) {
            printf("cook: MIDI bank %u songs (MIDD=%uB MIDB=%uB)\n",
                   song_count, (unsigned)midd_len, (unsigned)midb_len);
            pack_add(D64_FID_MIDD, midd, (uint32_t)midd_len);
            pack_add(D64_FID_MIDB, midb, (uint32_t)midb_len);
        } else {
            free(midd);
            free(midb);
        }
    }

    uint32_t tex_count = tbl->ntmaps;
    if (have_snd) d64_snd_close(&snd);
    for (unsigned c = 0u; c < npig_cache; ++c)
        d64_pig_close(&pig_cache[c].pig);
    free(tbl);
    d64_hog_close(&hog);

    uint8_t *mbuf = (uint8_t *)calloc(1, sizeof(d64_manifest_hdr_t));
    if (!mbuf) {
        pack_reset();
        return -1;
    }
    d64_manifest_hdr_t *mh = (d64_manifest_hdr_t *)mbuf;
    mh->magic             = be32(D64_FTAB_MAGIC);
    mh->version           = be32(D64_PACK_VERSION);
    mh->level_count       = be32(level_count);
    mh->ui_count          = be32(D64_UI_COUNT);
    mh->sfx_count         = be32(D64_SFX_COUNT);
    mh->flags             = be32(D64_GAME_FLAG_D2 | (song_count > 0u ? D64_GAME_FLAG_MIDI : 0u));
    mh->reactor_mesh_base = be32(reactor_mesh_base);
    memcpy(mh->reactor_meshes, reactor_mesh_slot, sizeof(mh->reactor_meshes));
    mh->main_level_count  = (uint8_t)main_level_count;
    mh->secret_count      = (uint8_t)secret_count;
    memcpy(mh->secret_entry_lvl, secret_entry_lvl, sizeof(mh->secret_entry_lvl));
    pack_add(D64_FID_MANIFEST, mbuf, (uint32_t)sizeof(d64_manifest_hdr_t));

    if (pack_serialize_mem(out_pack, out_len) != 0)
        return -1;

    if (info) {
        info->edition     = D64_EDITION_D2_REG;
        info->level_count = level_count;
        info->pof_count   = pof_ok;
        info->tex_count   = tex_count;
        info->sfx_count   = real_sfx;
        info->song_count  = song_count;
        info->pack_bytes  = (uint32_t)(*out_len);
    }
    return 0;
}

#ifndef D64_COOK_NO_MAIN
static int read_entire_file(const char *path, uint8_t **out_buf, size_t *out_len)
{
    *out_buf = NULL;
    *out_len = 0u;
    if (!path || !path[0])
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long fl = ftell(f);
    if (fl <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    size_t sz = (size_t)fl;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, sz, f) != sz) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out_buf = buf;
    *out_len = sz;
    return 0;
}

static int path_ok(const char *p)
{
    if (!p || !p[0]) return 0;
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int find_file_ci(const char *dir, const char *want_name, char out[512])
{
    if (!dir || !dir[0] || !want_name || !want_name[0])
        return 0;
    size_t dlen = strlen(dir);
    size_t n = strlen(want_name);
    if (n >= 120u || dlen + n + 2u >= 512u)
        return 0;

    char cands[4][128];
    memcpy(cands[0], want_name, n + 1u);
    for (size_t i = 0; i <= n; ++i) {
        char c = want_name[i];
        cands[1][i] = (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
        cands[2][i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
        cands[3][i] = (i == 0u && c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A'))
                    : ((i > 0u && c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c);
    }
    for (int k = 0; k < 4; ++k) {
        memcpy(out, dir, dlen);
        out[dlen] = '/';
        memcpy(out + dlen + 1u, cands[k], n + 1u);
        if (path_ok(out))
            return 1;
    }
    out[0] = '\0';
    return 0;
}

static int find_d2_files(const char *dir, char hog_out[512], char ham_out[512])
{
    if (!dir || !dir[0])
        return 0;
    hog_out[0] = ham_out[0] = '\0';
    return find_file_ci(dir, "DESCENT2.HOG", hog_out) &&
           find_file_ci(dir, "DESCENT2.HAM", ham_out);
}

static int find_data_files(const char *dir, char hog_out[512], char pig_out[512])
{
    if (!dir || !dir[0])
        return 0;
    hog_out[0] = pig_out[0] = '\0';
    return find_file_ci(dir, "DESCENT.HOG", hog_out) &&
           find_file_ci(dir, "DESCENT.PIG", pig_out);
}

static int cook_d2_dir(const char *data_dir, const char *hog_path, const char *ham_path,
                       const uint8_t *gmbk_data, size_t gmbk_len,
                       uint8_t **out_pack, size_t *out_len, d64_cook_info_t *info)
{
    d64_cook_vfile_t vfiles[10];
    uint8_t *owned[10];
    size_t nfiles = 0u;
    memset(vfiles, 0, sizeof(vfiles));
    memset(owned, 0, sizeof(owned));

    uint8_t *hog_buf = NULL, *ham_buf = NULL;
    size_t hog_len = 0u, ham_len = 0u;
    if (read_entire_file(hog_path, &hog_buf, &hog_len) != 0) {
        fprintf(stderr, "cook: failed reading %s\n", hog_path);
        return -1;
    }
    owned[nfiles] = hog_buf;
    vfiles[nfiles].name = "DESCENT2.HOG";
    vfiles[nfiles].data = hog_buf;
    vfiles[nfiles].len  = hog_len;
    nfiles++;

    if (read_entire_file(ham_path, &ham_buf, &ham_len) != 0) {
        fprintf(stderr, "cook: failed reading %s\n", ham_path);
        free(hog_buf);
        return -1;
    }
    owned[nfiles] = ham_buf;
    vfiles[nfiles].name = "DESCENT2.HAM";
    vfiles[nfiles].data = ham_buf;
    vfiles[nfiles].len  = ham_len;
    nfiles++;

    char fpath[512];
    if (find_file_ci(data_dir, "DESCENT2.S11", fpath)) {
        uint8_t *sb = NULL;
        size_t sl = 0u;
        if (read_entire_file(fpath, &sb, &sl) == 0) {
            owned[nfiles] = sb;
            vfiles[nfiles].name = "DESCENT2.S11";
            vfiles[nfiles].data = sb;
            vfiles[nfiles].len  = sl;
            nfiles++;
        }
    } else if (find_file_ci(data_dir, "DESCENT2.S22", fpath)) {
        uint8_t *sb = NULL;
        size_t sl = 0u;
        if (read_entire_file(fpath, &sb, &sl) == 0) {
            owned[nfiles] = sb;
            vfiles[nfiles].name = "DESCENT2.S22";
            vfiles[nfiles].data = sb;
            vfiles[nfiles].len  = sl;
            nfiles++;
        }
    }

    static const char *k_planet_pigs[6] = {
        "GROUPA.PIG", "WATER.PIG", "FIRE.PIG", "ICE.PIG", "ALIEN1.PIG", "ALIEN2.PIG"
    };
    for (unsigned p = 0u; p < 6u && nfiles < 10u; ++p) {
        if (find_file_ci(data_dir, k_planet_pigs[p], fpath)) {
            uint8_t *pb = NULL;
            size_t pl = 0u;
            if (read_entire_file(fpath, &pb, &pl) == 0) {
                owned[nfiles] = pb;
                vfiles[nfiles].name = k_planet_pigs[p];
                vfiles[nfiles].data = pb;
                vfiles[nfiles].len  = pl;
                nfiles++;
            }
        }
    }

    int rc = d64_cook_pack_d2_mem(vfiles, nfiles, gmbk_data, gmbk_len, out_pack, out_len, info);
    for (size_t i = 0u; i < nfiles; ++i)
        free(owned[i]);
    return rc;
}

int main(int argc, char **argv)
{
    const char *out_path       = NULL;
    const char *data_dir       = getenv("DESCENT_DATA");
    const char *gmbk_path      = NULL;
    const char *patch_rom_path = NULL;
    const char *out_rom_path   = NULL;
    const char *force_synth    = getenv("DESCENT_BAKE_SYNTH");
    int use_synth = (force_synth && force_synth[0] == '1');

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) {
            data_dir = argv[++i];
        } else if (strcmp(argv[i], "--gmbk") == 0 && i + 1 < argc) {
            gmbk_path = argv[++i];
        } else if (strcmp(argv[i], "--patch-rom") == 0 && i + 1 < argc) {
            patch_rom_path = argv[++i];
        } else if (strcmp(argv[i], "--out-rom") == 0 && i + 1 < argc) {
            out_rom_path = argv[++i];
        } else if (strcmp(argv[i], "--synth") == 0) {
            use_synth = 1;
        } else if (argv[i][0] != '-') {
            out_path = argv[i];
        }
    }
    if (!out_path && !out_rom_path)
        out_path = "descent64.pack";

    uint8_t *gmbk_buf = NULL;
    size_t gmbk_len = 0u;
    if (gmbk_path && read_entire_file(gmbk_path, &gmbk_buf, &gmbk_len) == 0)
        printf("cook: loaded GMBK bank %s (%u bytes)\n", gmbk_path, (unsigned)gmbk_len);

    uint8_t *pack_buf = NULL;
    size_t pack_len = 0u;
    d64_cook_info_t info;
    memset(&info, 0, sizeof(info));
    int rc = -1;

    char d2_hog[512] = { 0 }, d2_ham[512] = { 0 };
    if (!use_synth && data_dir && find_d2_files(data_dir, d2_hog, d2_ham)) {
        rc = cook_d2_dir(data_dir, d2_hog, d2_ham, gmbk_buf, gmbk_len,
                         &pack_buf, &pack_len, &info);
    } else {
        uint8_t *hog_buf = NULL, *pig_buf = NULL;
        size_t hog_len = 0u, pig_len = 0u;

        if (!use_synth) {
            char hog_path[512] = { 0 }, pig_path[512] = { 0 };
            const char *cands[] = { data_dir, "../data/demo", "data/demo", NULL };
            for (int i = 0; i < 3; ++i) {
                if (find_data_files(cands[i], hog_path, pig_path))
                    break;
            }
            if (hog_path[0] && pig_path[0]) {
                if (read_entire_file(hog_path, &hog_buf, &hog_len) != 0 ||
                    read_entire_file(pig_path, &pig_buf, &pig_len) != 0) {
                    free(hog_buf); free(pig_buf);
                    hog_buf = pig_buf = NULL;
                    hog_len = pig_len = 0u;
                    use_synth = 1;
                }
            } else {
                use_synth = 1;
            }
        }

        rc = d64_cook_pack_mem(hog_buf, hog_len, pig_buf, pig_len,
                               gmbk_buf, gmbk_len, use_synth,
                               &pack_buf, &pack_len, &info);
        free(hog_buf);
        free(pig_buf);
    }
    free(gmbk_buf);
    if (rc != 0 || !pack_buf) {
        fprintf(stderr, "cook: failed cooking D64F pack\n");
        return 1;
    }

    if (out_path) {
        FILE *f = fopen(out_path, "wb");
        if (!f) {
            perror(out_path);
            free(pack_buf);
            return 1;
        }
        if (fwrite(pack_buf, 1, pack_len, f) != pack_len) {
            perror(out_path);
            fclose(f);
            free(pack_buf);
            return 1;
        }
        fclose(f);
        printf("cook: wrote %s (edition=%u levels=%u pofs=%u tex=%u sfx=%u songs=%u, %u bytes = %.1f KiB)\n",
               out_path, info.edition, info.level_count, info.pof_count, info.tex_count,
               info.sfx_count, info.song_count, (unsigned)pack_len, (double)pack_len / 1024.0);
    }

    if (patch_rom_path && out_rom_path) {
        uint8_t *base_rom = NULL;
        size_t base_len = 0u;
        if (read_entire_file(patch_rom_path, &base_rom, &base_len) != 0) {
            fprintf(stderr, "cook: failed reading base ROM %s\n", patch_rom_path);
            free(pack_buf);
            return 1;
        }
        uint8_t *patched = NULL;
        size_t patched_len = 0u;
        if (d64_patch_rom_mem(base_rom, base_len, pack_buf, pack_len, &patched, &patched_len) != 0) {
            fprintf(stderr, "cook: failed patching ROM %s\n", patch_rom_path);
            free(base_rom);
            free(pack_buf);
            return 1;
        }
        free(base_rom);
        FILE *rf = fopen(out_rom_path, "wb");
        if (!rf || fwrite(patched, 1, patched_len, rf) != patched_len) {
            perror(out_rom_path);
            if (rf) fclose(rf);
            free(patched);
            free(pack_buf);
            return 1;
        }
        fclose(rf);
        printf("cook: patched ROM %s (%u bytes = %.2f MiB)\n",
               out_rom_path, (unsigned)patched_len, (double)patched_len / 1048576.0);
        free(patched);
    }

    free(pack_buf);
    return 0;
}
#endif /* D64_COOK_NO_MAIN */
