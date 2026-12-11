/* SPDX-License-Identifier: MIT */
#ifndef D64_GPU_H
#define D64_GPU_H

#include <stdint.h>
#include "d64/fixed.h"

#define D64_GPU_PART_VERTS 32u
#define D64_GPU_PART_TRIS  84u
#define D64_GPU_DEPTH_FAR  0x7fff0000u

/* Native 16-byte cooked RSP vertex (matches rsp_d3gpu.S big-endian ABI). */
typedef struct {
    int16_t x;
    int16_t y;
    int16_t z;
    int16_t pad;
    int16_t s;     /* 1/1024 of texture repeat */
    int16_t t;     /* 1/1024 of texture repeat */
    uint16_t rg;   /* high byte R, low byte G */
    uint16_t ba;   /* high byte B, low byte A */
} d64_gpu_vtx_t;

/* Native 8-byte cooked RSP mesh part descriptor. */
typedef struct {
    uint16_t vtx_first;
    uint16_t vtx_count;
    uint16_t idx_first;
    uint16_t tri_count;
} d64_gpu_part_t __attribute__((aligned(8)));

enum { D64_GPU_FLAT = 0, D64_GPU_CI8 = 1, D64_GPU_CI4 = 2 };

enum {
    D64_GPU_CLAMP_S     = 1,
    D64_GPU_CLAMP_T     = 2,
    D64_GPU_CUTOUT      = 4,
    D64_GPU_TRANSLUCENT = 8,
    D64_GPU_DECAL       = 16,
    D64_GPU_TWO_SIDED   = 128
};

typedef struct {
    const uint8_t *texels;
    const uint8_t *tlut;
    uint16_t width;
    uint16_t height;
    uint8_t format;
    uint8_t flags;
    uint16_t flat; /* RGBA5551 when format == D64_GPU_FLAT */
} d64_gpu_material_t;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} d64_gpu_viewport_t;

/* Camera space: +X right, +Y up, +Z forward. */
typedef struct {
    d64_fix focal_x;
    d64_fix focal_y;
    d64_fix near;
    d64_fix far;
    uint16_t clear;
    d64_gpu_viewport_t vp;
} d64_gpu_view_t;

typedef struct {
    d64_mat3 rot;
    d64_vec3 pos;
    int32_t shift;
} d64_gpu_xform_t;

typedef struct {
    uint32_t meshes;
    uint32_t parts;
    uint32_t triangles;
    uint32_t vertices;
    uint32_t materials;
    uint32_t texture_uploads;
    uint32_t palette_uploads;
    uint32_t submit_us;
    uint32_t done_us;
} d64_gpu_counts_t;

void d64_gpu_init(void);
void d64_gpu_set_filter(int bilinear);
void d64_gpu_set_dither(unsigned mode);
void d64_gpu_set_aa(int enabled);
void d64_gpu_set_fog(int enabled);
void d64_gpu_set_xlu_alpha(uint8_t alpha);
void d64_gpu_frame_begin(uint16_t clear_rgba5551, int clear_depth);
void d64_gpu_frame_begin_keep(int attach_zbuf);
unsigned d64_gpu_surface_index(void);
void d64_gpu_clear_rect(int x, int y, int w, int h, uint16_t rgba5551,
                        int clear_color, int clear_depth);
void d64_gpu_set_view(const d64_gpu_view_t *view);
void d64_gpu_scissor(int left, int top, int right, int bottom);
void d64_gpu_xform(const d64_gpu_xform_t *xform);
void d64_gpu_material(const d64_gpu_material_t *material);
void d64_gpu_mesh(const d64_gpu_vtx_t *vertices, const d64_gpu_part_t *parts,
                  uint32_t part_count, const uint8_t *indices);
void d64_gpu_flush(void *bytes, uint32_t size);
void d64_gpu_sync(void);

/* 2D overlay helpers (called after 3D pass, before frame_end).
 * Coordinates are in logical 320x240 space; hardware scales to current display mode. */
void d64_gpu_2d_begin(void);
void d64_gpu_2d_fill(int x, int y, int w, int h, uint16_t rgba5551);
void d64_gpu_2d_blit_ci8(const uint8_t *pixels, const uint16_t *tlut,
                         int src_w, int src_h, int dst_x, int dst_y,
                         int dst_w, int dst_h);
void d64_gpu_2d_blit_ci8_sub(const uint8_t *pixels, const uint16_t *tlut,
                             int src_w, int src_h, int dst_x, int dst_y,
                             int dst_w, int dst_h, int clip_x, int clip_y,
                             int clip_w, int clip_h);

void d64_gpu_frame_end(d64_gpu_counts_t *counts);
int d64_gpu_in_frame(void);
void d64_gpu_finish(void);

/* Dynamic scratch vertices in gpu pool (for shots/particles/sprites). */
d64_gpu_vtx_t *d64_gpu_scratch_verts(uint32_t count);
d64_gpu_part_t *d64_gpu_scratch_parts(uint32_t count);
uint8_t *d64_gpu_scratch_indices(uint32_t count);

#endif
