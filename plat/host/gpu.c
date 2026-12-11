/* SPDX-License-Identifier: MIT */
/* Host software reference GPU backend consuming the exact d64_gpu_* stream. */
#include <stdlib.h>
#include <string.h>
#include "d64/gpu.h"
#include "d64/limits.h"
#include "engine/core/sys.h"

extern void host_set_last_fb(const uint16_t *fb, uint16_t w, uint16_t h);

static uint16_t fb_buf[D64_PAK_MAX_W * D64_PAK_MAX_H];
static uint16_t z_buf[D64_PAK_MAX_W * D64_PAK_MAX_H];
static uint16_t cur_w, cur_h;
static int sc_l, sc_t, sc_r, sc_b;
static d64_gpu_view_t cur_view;
static d64_gpu_xform_t cur_xf;
static d64_gpu_material_t cur_mat;
static d64_gpu_counts_t cur_cnt;
static int in_frame;
static int tex_filter = 1;
static unsigned dither_mode = 0u;
static int aa_on = 0;
static int fog_on = 0;
static uint8_t xlu_alpha = 148u;
static const uint8_t *last_tex;
static const uint8_t *last_tlut;

static d64_gpu_vtx_t scratch_v[768];
static d64_gpu_part_t scratch_p[96];
static uint8_t scratch_i[1536];
static uint32_t sv_used, sp_used, si_used;

void d64_gpu_init(void)
{
    tex_filter = 1;
    dither_mode = 0u;
    aa_on = 0;
    fog_on = 0;
    xlu_alpha = 148u;
    (void)tex_filter;
    (void)dither_mode;
    (void)aa_on;
    (void)fog_on;
}

void d64_gpu_set_filter(int bilinear)
{
    tex_filter = bilinear ? 1 : 0;
    (void)tex_filter;
}

void d64_gpu_set_dither(unsigned mode)
{
    dither_mode = (mode <= 2u) ? mode : 0u;
    (void)dither_mode;
}

void d64_gpu_set_aa(int enabled)
{
    aa_on = enabled ? 1 : 0;
    (void)aa_on;
}

void d64_gpu_set_fog(int enabled)
{
    fog_on = enabled ? 1 : 0;
    (void)fog_on;
}

void d64_gpu_set_xlu_alpha(uint8_t alpha)
{
    xlu_alpha = alpha;
}

void d64_gpu_frame_begin(uint16_t clear_rgba5551, int clear_depth)
{
    cur_w = sys_display_width();
    cur_h = sys_display_height();
    sc_l = 0; sc_t = 0; sc_r = cur_w; sc_b = cur_h;
    memset(&cur_cnt, 0, sizeof(cur_cnt));
    last_tex = NULL;
    last_tlut = NULL;
    xlu_alpha = 148u;
    sv_used = sp_used = si_used = 0;
    in_frame = 1;
    uint32_t n = (uint32_t)cur_w * cur_h;
    for (uint32_t i = 0; i < n; ++i)
        fb_buf[i] = clear_rgba5551;
    if (clear_depth) {
        for (uint32_t i = 0; i < n; ++i)
            z_buf[i] = 0xffffu;
    }
}

void d64_gpu_frame_begin_keep(int attach_zbuf)
{
    (void)attach_zbuf;
    cur_w = sys_display_width();
    cur_h = sys_display_height();
    sc_l = 0; sc_t = 0; sc_r = cur_w; sc_b = cur_h;
    memset(&cur_cnt, 0, sizeof(cur_cnt));
    last_tex = NULL;
    last_tlut = NULL;
    xlu_alpha = 148u;
    sv_used = sp_used = si_used = 0;
    in_frame = 1;
}

unsigned d64_gpu_surface_index(void)
{
    return 0u;
}

void d64_gpu_clear_rect(int x, int y, int w, int h, uint16_t rgba5551,
                        int clear_color, int clear_depth)
{
    if (!in_frame || w <= 0 || h <= 0 || (!clear_color && !clear_depth))
        return;
    int x0 = (x * (int)cur_w) / (int)D64_WIDTH;
    int y0 = (y * (int)cur_h) / (int)D64_HEIGHT;
    int x1 = ((x + w) * (int)cur_w) / (int)D64_WIDTH;
    int y1 = ((y + h) * (int)cur_h) / (int)D64_HEIGHT;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)cur_w) x1 = (int)cur_w;
    if (y1 > (int)cur_h) y1 = (int)cur_h;
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            uint32_t idx = (uint32_t)py * cur_w + (uint32_t)px;
            if (clear_color)
                fb_buf[idx] = rgba5551;
            if (clear_depth)
                z_buf[idx] = 0xffffu;
        }
    }
}

void d64_gpu_set_view(const d64_gpu_view_t *view)
{
    cur_view = *view;
    if (cur_view.vp.w <= 0) {
        cur_view.vp.x = 0; cur_view.vp.y = 0;
        cur_view.vp.w = (int16_t)cur_w; cur_view.vp.h = (int16_t)cur_h;
    }
    d64_gpu_scissor(cur_view.vp.x, cur_view.vp.y,
                    cur_view.vp.x + cur_view.vp.w, cur_view.vp.y + cur_view.vp.h);
}

void d64_gpu_scissor(int l, int t, int r, int b)
{
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (int)cur_w) r = (int)cur_w;
    if (b > (int)cur_h) b = (int)cur_h;
    sc_l = l; sc_t = t; sc_r = r; sc_b = b;
}

void d64_gpu_xform(const d64_gpu_xform_t *xf) { cur_xf = *xf; }

void d64_gpu_material(const d64_gpu_material_t *mat)
{
    cur_mat = *mat;
    cur_cnt.materials++;
    if (mat->texels && mat->texels != last_tex) {
        last_tex = mat->texels;
        cur_cnt.texture_uploads++;
    }
    if (mat->tlut && mat->tlut != last_tlut) {
        last_tlut = mat->tlut;
        cur_cnt.palette_uploads++;
    }
}

static uint16_t shade_5551(uint16_t base, uint8_t r, uint8_t g, uint8_t b)
{
    unsigned br = ((base >> 11) & 31u) * r / 255u;
    unsigned bg = ((base >> 6) & 31u) * g / 255u;
    unsigned bb = ((base >> 1) & 31u) * b / 255u;
    return (uint16_t)((br << 11) | (bg << 6) | (bb << 1) | 1u);
}

void d64_gpu_mesh(const d64_gpu_vtx_t *verts, const d64_gpu_part_t *parts,
                  uint32_t part_count, const uint8_t *indices)
{
    cur_cnt.meshes++;
    cur_cnt.parts += part_count;
    int half_w = cur_view.vp.w / 2;
    int half_h = cur_view.vp.h / 2;
    int mid_x = cur_view.vp.x + half_w;
    int mid_y = cur_view.vp.y + half_h;

    for (uint32_t p = 0; p < part_count; ++p) {
        const d64_gpu_part_t *pt = &parts[p];
        cur_cnt.vertices += pt->vtx_count;
        cur_cnt.triangles += pt->tri_count;

        int sx[32], sy[32], sz[32], valid[32];
        int32_t sh = cur_xf.shift;
        for (uint32_t i = 0; i < pt->vtx_count && i < 32u; ++i) {
            const d64_gpu_vtx_t *v = &verts[pt->vtx_first + i];
            d64_vec3 wp;
            if (sh >= 0) {
                wp.x = (d64_fix)(((int64_t)v->x << 16) >> sh);
                wp.y = (d64_fix)(((int64_t)v->y << 16) >> sh);
                wp.z = (d64_fix)(((int64_t)v->z << 16) >> sh);
            } else {
                wp.x = (d64_fix)((int64_t)v->x << (16 - sh));
                wp.y = (d64_fix)((int64_t)v->y << (16 - sh));
                wp.z = (d64_fix)((int64_t)v->z << (16 - sh));
            }
            int32_t cx = d64_vec3_dot(cur_xf.rot.r, wp) + cur_xf.pos.x;
            int32_t cy = d64_vec3_dot(cur_xf.rot.u, wp) + cur_xf.pos.y;
            int32_t cz = d64_vec3_dot(cur_xf.rot.f, wp) + cur_xf.pos.z;
            if (cz < cur_view.near) {
                valid[i] = 0;
            } else {
                int64_t fx = cur_view.focal_x > 0 ? (int64_t)cur_view.focal_x : (int64_t)(160 * D64_FIX_ONE);
                int64_t fy = cur_view.focal_y > 0 ? (int64_t)cur_view.focal_y : (int64_t)(160 * D64_FIX_ONE);
                int64_t sx_num = ((int64_t)cx * (fx >> 8)) / 160;
                int64_t sy_num = ((int64_t)cy * (fy >> 8)) / 120;
                valid[i] = 1;
                sx[i] = mid_x + (int)((sx_num * half_w) / ((int64_t)cz << 8));
                sy[i] = mid_y - (int)((sy_num * half_h) / ((int64_t)cz << 8));
                int32_t depth = (int32_t)(((int64_t)cz * 65535) / cur_view.far);
                sz[i] = depth < 0 ? 0 : (depth > 65535 ? 65535 : depth);
            }
        }

        uint16_t base_col = cur_mat.flat ? cur_mat.flat : 0x7befu;
        for (uint32_t t = 0; t < pt->tri_count; ++t) {
            uint8_t i0 = indices[pt->idx_first + t * 3 + 0];
            uint8_t i1 = indices[pt->idx_first + t * 3 + 1];
            uint8_t i2 = indices[pt->idx_first + t * 3 + 2];
            if (!valid[i0] || !valid[i1] || !valid[i2])
                continue;
            int x0 = sx[i0], y0 = sy[i0];
            int x1 = sx[i1], y1 = sy[i1];
            int x2 = sx[i2], y2 = sy[i2];
            int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
            if (!(cur_mat.flags & D64_GPU_TWO_SIDED) && area >= 0)
                continue;
            if (area == 0) continue;

            int minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
            int maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
            int miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
            int maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
            if (minx < sc_l) minx = sc_l;
            if (miny < sc_t) miny = sc_t;
            if (maxx >= sc_r) maxx = sc_r - 1;
            if (maxy >= sc_b) maxy = sc_b - 1;

            const d64_gpu_vtx_t *v0 = &verts[pt->vtx_first + i0];
            uint16_t col = shade_5551(base_col, (uint8_t)(v0->rg >> 8), (uint8_t)(v0->rg & 0xff), (uint8_t)(v0->ba >> 8));
            int zavg = (sz[i0] + sz[i1] + sz[i2]) / 3;

            for (int y = miny; y <= maxy; ++y) {
                for (int x = minx; x <= maxx; ++x) {
                    int w0 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
                    int w1 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
                    int w2 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
                    if ((area < 0 && w0 <= 0 && w1 <= 0 && w2 <= 0) ||
                        (area > 0 && w0 >= 0 && w1 >= 0 && w2 >= 0)) {
                        uint32_t idx = (uint32_t)y * cur_w + (uint32_t)x;
                        if ((uint16_t)zavg <= z_buf[idx]) {
                            if (cur_mat.flags & D64_GPU_TRANSLUCENT) {
                                uint16_t dst = fb_buf[idx];
                                unsigned a = (unsigned)xlu_alpha;
                                unsigned ia = 255u - a;
                                unsigned r = (((col >> 11) & 31u) * a + ((dst >> 11) & 31u) * ia) / 255u;
                                unsigned g = (((col >> 6) & 31u) * a + ((dst >> 6) & 31u) * ia) / 255u;
                                unsigned b = (((col >> 1) & 31u) * a + ((dst >> 1) & 31u) * ia) / 255u;
                                fb_buf[idx] = (uint16_t)((r << 11) | (g << 6) | (b << 1) | 1u);
                            } else {
                                z_buf[idx] = (uint16_t)zavg;
                                fb_buf[idx] = col;
                            }
                        }
                    }
                }
            }
        }
    }
}

void d64_gpu_flush(void *b, uint32_t sz) { (void)b; (void)sz; }
void d64_gpu_sync(void) { }
void d64_gpu_2d_begin(void) { }

void d64_gpu_2d_fill(int x, int y, int w, int h, uint16_t rgba5551)
{
    int x0 = (x * (int)cur_w) / (int)D64_WIDTH;
    int y0 = (y * (int)cur_h) / (int)D64_HEIGHT;
    int x1 = ((x + w) * (int)cur_w) / (int)D64_WIDTH;
    int y1 = ((y + h) * (int)cur_h) / (int)D64_HEIGHT;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)cur_w) x1 = (int)cur_w;
    if (y1 > (int)cur_h) y1 = (int)cur_h;
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
            fb_buf[(uint32_t)py * cur_w + (uint32_t)px] = rgba5551;
}

void d64_gpu_2d_blit_ci8(const uint8_t *pixels, const uint16_t *tlut,
                         int src_w, int src_h, int dst_x, int dst_y,
                         int dst_w, int dst_h)
{
    if (!pixels || !tlut) return;
    int x0 = (dst_x * (int)cur_w) / (int)D64_WIDTH;
    int y0 = (dst_y * (int)cur_h) / (int)D64_HEIGHT;
    int x1 = ((dst_x + dst_w) * (int)cur_w) / (int)D64_WIDTH;
    int y1 = ((dst_y + dst_h) * (int)cur_h) / (int)D64_HEIGHT;
    if (x1 <= x0 || y1 <= y0) return;
    for (int py = y0; py < y1; ++py) {
        int sy = ((py - y0) * src_h) / (y1 - y0);
        for (int px = x0; px < x1; ++px) {
            int sx = ((px - x0) * src_w) / (x1 - x0);
            uint16_t be = tlut[pixels[sy * src_w + sx]];
            /* tlut entries are big-endian RGBA5551 in DUI8. */
            fb_buf[(uint32_t)py * cur_w + (uint32_t)px] = (uint16_t)((be >> 8) | (be << 8));
        }
    }
}

void d64_gpu_2d_blit_ci8_sub(const uint8_t *pixels, const uint16_t *tlut,
                             int src_w, int src_h, int dst_x, int dst_y,
                             int dst_w, int dst_h, int clip_x, int clip_y,
                             int clip_w, int clip_h)
{
    if (!pixels || !tlut || src_w <= 0 || src_h <= 0 ||
        dst_w <= 0 || dst_h <= 0 || clip_w <= 0 || clip_h <= 0)
        return;
    int x0 = (dst_x * (int)cur_w) / (int)D64_WIDTH;
    int y0 = (dst_y * (int)cur_h) / (int)D64_HEIGHT;
    int x1 = ((dst_x + dst_w) * (int)cur_w) / (int)D64_WIDTH;
    int y1 = ((dst_y + dst_h) * (int)cur_h) / (int)D64_HEIGHT;
    int cx0 = (clip_x * (int)cur_w) / (int)D64_WIDTH;
    int cy0 = (clip_y * (int)cur_h) / (int)D64_HEIGHT;
    int cx1 = ((clip_x + clip_w) * (int)cur_w) / (int)D64_WIDTH;
    int cy1 = ((clip_y + clip_h) * (int)cur_h) / (int)D64_HEIGHT;
    if (x1 <= x0 || y1 <= y0) return;
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > (int)cur_w) cx1 = (int)cur_w;
    if (cy1 > (int)cur_h) cy1 = (int)cur_h;
    int py0 = y0 > cy0 ? y0 : cy0;
    int py1 = y1 < cy1 ? y1 : cy1;
    int px0 = x0 > cx0 ? x0 : cx0;
    int px1 = x1 < cx1 ? x1 : cx1;
    for (int py = py0; py < py1; ++py) {
        int sy = ((py - y0) * src_h) / (y1 - y0);
        for (int px = px0; px < px1; ++px) {
            int sx = ((px - x0) * src_w) / (x1 - x0);
            uint16_t be = tlut[pixels[sy * src_w + sx]];
            fb_buf[(uint32_t)py * cur_w + (uint32_t)px] = (uint16_t)((be >> 8) | (be << 8));
        }
    }
}

void d64_gpu_frame_end(d64_gpu_counts_t *counts)
{
    if (counts)
        *counts = cur_cnt;
    host_set_last_fb(fb_buf, cur_w, cur_h);
    in_frame = 0;
}

int d64_gpu_in_frame(void) { return in_frame; }
void d64_gpu_finish(void) { }

d64_gpu_vtx_t *d64_gpu_scratch_verts(uint32_t n)
{
    if (sv_used + n > 768u) return NULL;
    d64_gpu_vtx_t *p = scratch_v + sv_used; sv_used += n; return p;
}
d64_gpu_part_t *d64_gpu_scratch_parts(uint32_t n)
{
    if (sp_used + n > 96u) return NULL;
    d64_gpu_part_t *p = scratch_p + sp_used; sp_used += n; return p;
}
uint8_t *d64_gpu_scratch_indices(uint32_t n)
{
    if (si_used + n > 1536u) return NULL;
    uint8_t *p = scratch_i + si_used; si_used += n; return p;
}
