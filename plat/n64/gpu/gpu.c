/* SPDX-License-Identifier: MIT */
/* Native N64 RSP 3D backend (rsp_d3gpu.S) + raw RDP CI4/CI8 texture loads + rdpq 2D pass.
 * Supports 320x240 stock 4 MiB and 640x240 / 640x400 / async triple-buffered 8 MiB Pak. */
#include <libdragon.h>
#include <malloc.h>
#include <rspq_constants.h>
#include <string.h>
#include "d64/gpu.h"
#include "d64/limits.h"
#include "d64/mem.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "plat/n64/gpu/rsp_d3gpu.h"
#include "plat/n64/heap.h"
#include "plat/n64/surfaces.h"

#define DEPTH_CLEAR   0xfffcu
#define MODE_FLAT     0x100
#define MODE_FLAGS    (D64_GPU_CUTOUT | D64_GPU_TRANSLUCENT | D64_GPU_DECAL)
#define D64_ZMODE_XLU ((rdpq_zmode_t)2) /* SOM_ZMODE_TRANSPARENT */
#define SCRATCH_FRAMES 3u
#define SCRATCH_MAX_VERTS   768u
#define SCRATCH_MAX_PARTS   96u
#define SCRATCH_MAX_INDICES 1536u

DEFINE_RSP_UCODE(rsp_d3gpu);
extern void __rdpq_autosync_use(uint32_t resources);
extern void sys_set_last_surface(surface_t *s);

static struct {
    uint32_t overlay;
    surface_t *surface;
    d64_gpu_counts_t count;
    d64_gpu_view_t view;
    d64_gpu_material_t material;
    const uint8_t *texels;
    const uint8_t *tlut;
    uint32_t texture_key;
    uint32_t tile_key;
    uint32_t rsp_material_key;
    uint32_t palette_entries;
    uint64_t start_ticks;
    int clip_shift;
    int mode;
    int tex_filter;
    unsigned dither_mode;
    int aa_on;
    int fog_on;
    uint8_t xlu_alpha;
    int state_stale;
    int initialized;
    int in_frame;
    int in_2d;
    volatile int async_pending;
    /* Dynamic scratch buffers in gpu pool (triple-buffered so RSP never races CPU). */
    d64_gpu_vtx_t *s_verts[SCRATCH_FRAMES];
    d64_gpu_part_t *s_parts[SCRATCH_FRAMES];
    uint8_t *s_indices[SCRATCH_FRAMES];
    uint32_t s_frame;
    uint32_t s_vused;
    uint32_t s_pused;
    uint32_t s_iused;
    /* Stable surface buffer -> slot 0..2 map for multi-buffer delta rendering. */
    void *surf_slots[3];
    uint16_t surf_slot_w;
    uint16_t surf_slot_h;
} gpu;

static color_t color_5551(uint16_t c)
{
    unsigned r = (c >> 11) & 31u;
    unsigned g = (c >> 6) & 31u;
    unsigned b = (c >> 1) & 31u;
    return RGBA32((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), 255);
}

static int64_t div_round(int64_t num, int64_t den)
{
    return num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
}

static int32_t clamp32(int64_t v)
{
    if (v > INT32_MAX) return INT32_MAX;
    if (v < -INT32_MAX) return -INT32_MAX;
    return (int32_t)v;
}

static int32_t to_clip(int64_t v)
{
    int64_t c = gpu.clip_shift >= 0
        ? (v * ((int64_t)1 << gpu.clip_shift))
        : (v >> -gpu.clip_shift);
    return clamp32(c);
}

static void set_vectors(unsigned cmd, unsigned offset, const uint16_t (*half)[4], unsigned count)
{
    rspq_write_t w = rspq_write_begin(gpu.overlay, cmd, (int)(1u + 2u * count));
    rspq_write_arg(&w, offset);
    for (unsigned i = 0; i < count; ++i) {
        rspq_write_arg(&w, ((uint32_t)half[i][0] << 16) | half[i][1]);
        rspq_write_arg(&w, ((uint32_t)half[i][2] << 16) | half[i][3]);
    }
    rspq_write_end(&w);
}

static unsigned log2_u(unsigned v)
{
    unsigned e = 0;
    while ((1u << e) < v)
        ++e;
    return e;
}

static void async_present_cb(void *ctx)
{
    surface_t *s = (surface_t *)ctx;
    sys_set_last_surface(s);
    display_show(s);
    gpu.async_pending = 0;
}

void d64_gpu_init(void)
{
    if (gpu.initialized)
        return;
    sys_heap_boot_pool_begin(D64_MEM_gpu);
    rdpq_init();
    gpu.overlay = rspq_overlay_register(&rsp_d3gpu);
    for (unsigned i = 0; i < SCRATCH_FRAMES; ++i) {
        gpu.s_verts[i]   = (d64_gpu_vtx_t *)memalign(16, SCRATCH_MAX_VERTS * sizeof(d64_gpu_vtx_t));
        gpu.s_parts[i]   = (d64_gpu_part_t *)memalign(16, SCRATCH_MAX_PARTS * sizeof(d64_gpu_part_t));
        gpu.s_indices[i] = (uint8_t *)memalign(16, SCRATCH_MAX_INDICES);
        if (!gpu.s_verts[i] || !gpu.s_parts[i] || !gpu.s_indices[i])
            sys_error("gpu: scratch alloc failed");
    }
    sys_heap_boot_pool_end();
    gpu.tex_filter = 1;
    gpu.dither_mode = 0u;
    gpu.aa_on = 0;
    gpu.fog_on = 0;
    gpu.xlu_alpha = 148u;
    gpu.initialized = 1;
    log_printf("gpu: rsp_d3gpu registered overlay=%lu pak_async=%d\n",
               (unsigned long)gpu.overlay, sys_display_pak);
}

void d64_gpu_set_filter(int bilinear)
{
    gpu.tex_filter = bilinear ? 1 : 0;
    gpu.mode = -1;
}

void d64_gpu_set_dither(unsigned mode)
{
    gpu.dither_mode = (mode <= 2u) ? mode : 0u;
    gpu.mode = -1;
}

void d64_gpu_set_aa(int enabled)
{
    gpu.aa_on = enabled ? 1 : 0;
    gpu.mode = -1;
}

void d64_gpu_set_fog(int enabled)
{
    gpu.fog_on = enabled ? 1 : 0;
    gpu.mode = -1;
    gpu.rsp_material_key = UINT32_MAX;
    gpu.state_stale = 1;
}

void d64_gpu_set_xlu_alpha(uint8_t alpha)
{
    if (gpu.xlu_alpha == alpha)
        return;
    gpu.xlu_alpha = alpha;
    if (gpu.in_frame && gpu.mode >= 0 && (gpu.mode & D64_GPU_TRANSLUCENT))
        rdpq_set_fog_color(RGBA32(0, 0, 0, gpu.xlu_alpha));
}

static void set_3d_mode(int flags, int flat)
{
    int mode = flags | (flat ? MODE_FLAT : 0);
    int changed = gpu.mode ^ mode;
    int need_fog_color_xlu = 0;
    int need_fog_color_fog = 0;

    if (gpu.mode < 0)
        rdpq_set_mode_standard();
    rdpq_mode_begin();
    if (gpu.mode < 0) {
        rdpq_mode_persp(true);
        rdpq_mode_filter(gpu.tex_filter ? FILTER_BILINEAR : FILTER_POINT);
        rdpq_mode_antialias(gpu.aa_on ? AA_REDUCED : AA_NONE);
        rdpq_mode_dithering(gpu.dither_mode == 1u ? DITHER_BAYER_INVBAYER
                            : (gpu.dither_mode == 2u ? DITHER_SQUARE_INVSQUARE : DITHER_NONE_NONE));
        rdpq_mode_zbuf(true, true);
        rdpq_mode_zmode(ZMODE_STANDARD);
        rdpq_mode_blender(0);
        rdpq_mode_fog(0);
        changed = MODE_FLAT | MODE_FLAGS;
    }
    if (changed & MODE_FLAT) {
        rdpq_mode_tlut(flat ? TLUT_NONE : TLUT_RGBA16);
        if (flat)
            rdpq_mode_combiner(RDPQ_COMBINER1((PRIM, 0, SHADE, 0), (0, 0, 0, 1)));
        else
            rdpq_mode_combiner(RDPQ_COMBINER1((TEX0, 0, SHADE, 0), (0, 0, 0, TEX0)));
    }
    if (changed & D64_GPU_CUTOUT)
        rdpq_mode_alphacompare((flags & D64_GPU_CUTOUT) ? 128 : 0);
    if (changed & (D64_GPU_TRANSLUCENT | D64_GPU_DECAL)) {
        if (flags & D64_GPU_TRANSLUCENT) {
            /* 1-cycle constant-alpha blend (NEVER RDPQ_BLENDER_ADDITIVE, which wraps RGB). */
            rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY_CONST);
            rdpq_mode_zbuf(true, false);
            rdpq_mode_zmode((flags & D64_GPU_DECAL) ? ZMODE_DECAL : D64_ZMODE_XLU);
            rdpq_mode_fog(0);
            need_fog_color_xlu = 1;
        } else {
            rdpq_mode_blender(0);
            if (flags & D64_GPU_DECAL) {
                rdpq_mode_zbuf(true, false);
                rdpq_mode_zmode(ZMODE_DECAL);
            } else {
                rdpq_mode_zbuf(true, true);
                rdpq_mode_zmode(ZMODE_STANDARD);
            }
            if (gpu.fog_on) {
                rdpq_mode_fog(RDPQ_FOG_STANDARD);
                need_fog_color_fog = 1;
            } else {
                rdpq_mode_fog(0);
            }
        }
    }
    rdpq_mode_end();
    if (need_fog_color_xlu)
        rdpq_set_fog_color(RGBA32(0, 0, 0, gpu.xlu_alpha));
    else if (need_fog_color_fog)
        rdpq_set_fog_color(RGBA32(4, 6, 10, 255));
    gpu.mode = mode;
}

static void upload_texture(const d64_gpu_material_t *mat)
{
    unsigned ci8 = (mat->format == D64_GPU_CI8);
    unsigned pitch = ci8 ? ((mat->width + 7u) & ~7u)
                         : ((((mat->width + 1u) >> 1) + 7u) & ~7u);
    unsigned bytes = pitch * mat->height;
    unsigned entries = ci8 ? 256u : 16u;
    uint32_t key = ((uint32_t)mat->width << 16) | ((uint32_t)mat->height << 4) | mat->format;
    uint32_t tile = (key << 2) | (mat->flags & (D64_GPU_CLAMP_S | D64_GPU_CLAMP_T));

    if ((mat->format != D64_GPU_CI8 && mat->format != D64_GPU_CI4) ||
        !mat->width || !mat->height || bytes > 2048u || !mat->tlut)
        sys_error("gpu: invalid texture %ux%u fmt=%u", mat->width, mat->height, mat->format);

    if (mat->tlut != gpu.tlut || entries != gpu.palette_entries) {
        uint32_t addr = PhysicalAddr(mat->tlut);
        rdpq_set_texture_image_raw(0, addr & ~7u, FMT_RGBA16, 256 + 4, 1);
        rdpq_set_tile(RDPQ_TILE_INTERNAL, FMT_I4, 0x800, 256 + 8, NULL);
        rdpq_load_tlut_raw(RDPQ_TILE_INTERNAL, (int)((addr & 7u) / 2u), (int)entries);
        gpu.tlut = mat->tlut;
        gpu.palette_entries = entries;
        ++gpu.count.palette_uploads;
    }
    if (mat->texels != gpu.texels || key != gpu.texture_key) {
        rdpq_set_texture_image_raw(0, PhysicalAddr(mat->texels), FMT_RGBA16,
                                   (uint16_t)(pitch / 2u), mat->height);
        rdpq_set_tile(RDPQ_TILE_INTERNAL, FMT_RGBA16, 0, 0, NULL);
        rdpq_load_block(RDPQ_TILE_INTERNAL, 0, 0, (uint16_t)(bytes / 2u), (uint16_t)pitch);
        gpu.texels = mat->texels;
        gpu.texture_key = key;
        ++gpu.count.texture_uploads;
    }
    if (tile != gpu.tile_key) {
        rdpq_tileparms_t parms;
        memset(&parms, 0, sizeof(parms));
        parms.s.clamp = (mat->flags & D64_GPU_CLAMP_S) != 0;
        parms.s.mask = (uint8_t)log2_u(mat->width);
        parms.t.clamp = (mat->flags & D64_GPU_CLAMP_T) != 0;
        parms.t.mask = (uint8_t)log2_u(mat->height);
        rdpq_set_tile(TILE0, ci8 ? FMT_CI8 : FMT_CI4, 0, (uint16_t)pitch, &parms);
        rdpq_set_tile_size(TILE0, 0, 0, mat->width, mat->height);
        gpu.tile_key = tile;
    }
}

static void push_material_rsp_state(void)
{
    const d64_gpu_material_t *mat = &gpu.material;
    uint16_t half[SS2GPU_MATERIAL_VECS][4];
    uint32_t dims = mat->texels ? (((uint32_t)mat->width << 16) | ((uint32_t)mat->height << 2)) : 0u;
    uint32_t key = dims | ((mat->flags & D64_GPU_TWO_SIDED) ? 1u : 0u) | (gpu.fog_on ? 2u : 0u);

    gpu.state_stale = 0;
    if (key == gpu.rsp_material_key)
        return;
    gpu.rsp_material_key = key;
    memset(half, 0, sizeof(half));
    for (unsigned i = 0; i < 4u; ++i)
        half[0][i] = 32767u;
    half[1][3] = gpu.fog_on ? 0u : 0x7f80u;
    if (mat->texels) {
        half[2][0] = (uint16_t)(mat->width < 32u ? mat->width * 2048u : 0u);
        half[2][1] = (uint16_t)(mat->height < 32u ? mat->height * 2048u : 0u);
        half[3][0] = (uint16_t)(mat->width / 32u);
        half[3][1] = (uint16_t)(mat->height / 32u);
    }
    half[4][0] = 0xcf00u; /* Shade + Texture + Z-buffer RDP triangle command */
    half[4][1] = (mat->flags & D64_GPU_TWO_SIDED) ? SS2GPU_CULL_NONE : SS2GPU_CULL_BACK;
    half[4][2] = 0u;
    set_vectors(SS2GPU_CMD_SET_MATERIAL, SS2GPU_ST_TINT, half, SS2GPU_MATERIAL_VECS);
}

static void frame_begin_common(int attach_zbuf)
{
    if (!gpu.initialized || gpu.in_frame)
        sys_error("gpu: frame_begin state error");
    gpu.surface = display_get();
    gpu.start_ticks = get_ticks();
    memset(&gpu.count, 0, sizeof(gpu.count));
    memset(&gpu.material, 0, sizeof(gpu.material));
    gpu.material.flat = 0xffffu;
    gpu.texels = NULL;
    gpu.tlut = NULL;
    gpu.texture_key = 0;
    gpu.tile_key = 0;
    gpu.rsp_material_key = UINT32_MAX;
    gpu.mode = -1;
    gpu.xlu_alpha = 148u;
    gpu.state_stale = 1;
    gpu.in_frame = 1;
    gpu.in_2d = 0;

    gpu.s_frame = (gpu.s_frame + 1u) % SCRATCH_FRAMES;
    gpu.s_vused = 0;
    gpu.s_pused = 0;
    gpu.s_iused = 0;

    rdpq_attach(gpu.surface, attach_zbuf ? display_get_zbuf() : NULL);
    rdpq_set_scissor(0, 0, (int)gpu.surface->width, (int)gpu.surface->height);
}

void d64_gpu_frame_begin(uint16_t clear_rgba5551, int clear_depth)
{
    frame_begin_common(clear_depth);
    rdpq_clear(color_5551(clear_rgba5551));
    if (clear_depth)
        rdpq_clear_z(DEPTH_CLEAR);
    set_3d_mode(0, 1);
    rdpq_set_prim_color(color_5551(0xffffu));
}

void d64_gpu_frame_begin_keep(int attach_zbuf)
{
    frame_begin_common(attach_zbuf);
    set_3d_mode(0, 1);
    rdpq_set_prim_color(color_5551(0xffffu));
}

unsigned d64_gpu_surface_index(void)
{
    if (!gpu.in_frame || !gpu.surface)
        return 0u;
    if (gpu.surface->width != gpu.surf_slot_w || gpu.surface->height != gpu.surf_slot_h) {
        gpu.surf_slots[0] = NULL;
        gpu.surf_slots[1] = NULL;
        gpu.surf_slots[2] = NULL;
        gpu.surf_slot_w = gpu.surface->width;
        gpu.surf_slot_h = gpu.surface->height;
    }
    void *buf = gpu.surface->buffer;
    for (unsigned i = 0u; i < 3u; ++i) {
        if (gpu.surf_slots[i] == buf)
            return i;
        if (gpu.surf_slots[i] == NULL) {
            gpu.surf_slots[i] = buf;
            return i;
        }
    }
    return 0u;
}

void d64_gpu_clear_rect(int x, int y, int w, int h, uint16_t rgba5551,
                        int clear_color, int clear_depth)
{
    if (!gpu.in_frame || w <= 0 || h <= 0 || (!clear_color && !clear_depth))
        return;
    int sw = (int)gpu.surface->width;
    int sh = (int)gpu.surface->height;
    int x0 = (x * sw) / (int)D64_WIDTH;
    int y0 = (y * sh) / (int)D64_HEIGHT;
    int x1 = ((x + w) * sw) / (int)D64_WIDTH;
    int y1 = ((y + h) * sh) / (int)D64_HEIGHT;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sw) x1 = sw;
    if (y1 > sh) y1 = sh;
    if (x1 <= x0 || y1 <= y0)
        return;
    rdpq_set_scissor(x0, y0, x1, y1);
    if (clear_depth)
        rdpq_clear_z(DEPTH_CLEAR);
    if (clear_color)
        rdpq_clear(color_5551(rgba5551));
    rdpq_set_scissor(0, 0, sw, sh);
    gpu.in_2d = 1;
    gpu.mode = -1;
}

void d64_gpu_set_view(const d64_gpu_view_t *view)
{
    uint16_t half[SS2GPU_VIEW_VECS][4];
    uint32_t near_val, far6, depth, nearq, farq;
    int32_t far_clip;
    int16_t vx, vy, vw, vh;
    int16_t scale_x, scale_y, guard_x, guard_y, center_x, center_y;

    if (!gpu.in_frame || !view || view->near <= 0 || view->far <= view->near)
        sys_error("gpu: invalid view");
    gpu.view = *view;

    near_val = (uint32_t)view->near;
    gpu.clip_shift = 0;
    while (near_val >= 2u * 65536u) {
        near_val >>= 1;
        --gpu.clip_shift;
    }
    while (near_val < 65536u) {
        near_val <<= 1;
        ++gpu.clip_shift;
    }
    far_clip = to_clip(view->far);
    far6 = (uint32_t)far_clip >> 6;
    depth = (uint32_t)(((uint64_t)(SS2GPU_Z_FAR / 2u) * near_val) >> 16);
    nearq = near_val >> 2;
    farq = (uint32_t)far_clip >> 2;

    vx = view->vp.w > 0 ? view->vp.x : 0;
    vy = view->vp.h > 0 ? view->vp.y : 0;
    vw = view->vp.w > 0 ? view->vp.w : (int16_t)gpu.surface->width;
    vh = view->vp.h > 0 ? view->vp.h : (int16_t)gpu.surface->height;

    scale_x  = (int16_t)(vw * 8);
    scale_y  = (int16_t)(-(vh * 8));
    guard_x  = (int16_t)((vw * 9) / 4);
    guard_y  = (int16_t)((vh * 9) / 4);
    center_x = (int16_t)((vx * 2 + vw) * 2);
    center_y = (int16_t)((vy * 2 + vh) * 2);

    memset(half, 0, sizeof(half));
    half[0][2] = (uint16_t)(near_val >> 16);
    half[0][3] = (uint16_t)(far6 >> 16);
    half[1][2] = (uint16_t)near_val;
    half[1][3] = (uint16_t)far6;
    half[2][2] = (uint16_t)(depth >> 16);
    half[3][2] = (uint16_t)depth;
    half[4][0] = (uint16_t)(nearq >> 16);
    half[4][1] = (uint16_t)nearq;
    half[4][2] = (uint16_t)(farq >> 16);
    half[4][3] = (uint16_t)farq;

    /* Dynamic SCALE, GUARD, CENTER for 320x240, 640x240, 640x400, and split screen.
     * Unused lane 3 of SCALE holds fog_near (clip-shifted world units) and lane 3 of
     * CENTER holds fog_scale (0 when fog off). CENTER.e2 stays 0 (added to SLOT_Z!). */
    uint16_t fog_near_h = 0u, fog_scale_h = 0u;
    if (gpu.fog_on) {
        int32_t fn = gpu.clip_shift >= 0 ? (40 << gpu.clip_shift) : (40 >> -gpu.clip_shift);
        int32_t fs = gpu.clip_shift >= 0 ? (148 >> gpu.clip_shift) : (148 << -gpu.clip_shift);
        if (fn < 0) fn = 0;
        if (fn > 32767) fn = 32767;
        if (fs < 1) fs = 1;
        if (fs > 32767) fs = 32767;
        fog_near_h  = (uint16_t)fn;
        fog_scale_h = (uint16_t)fs;
    }

    half[5][0] = (uint16_t)scale_x;
    half[5][1] = (uint16_t)scale_y;
    half[5][2] = (uint16_t)(int16_t)-8;
    half[5][3] = fog_near_h;

    half[6][0] = (uint16_t)guard_x;
    half[6][1] = (uint16_t)guard_y;
    half[6][2] = 0x7fffu;
    half[6][3] = 0x7fffu;

    half[7][0] = (uint16_t)center_x;
    half[7][1] = (uint16_t)center_y;
    half[7][2] = 0u;
    half[7][3] = fog_scale_h;

    set_vectors(SS2GPU_CMD_SET_VIEW, SS2GPU_ST_NFI, half, SS2GPU_VIEW_VECS);
    rdpq_set_scissor(vx, vy, vx + vw, vy + vh);
    gpu.in_2d = 0;
}

void d64_gpu_scissor(int left, int top, int right, int bottom)
{
    if (!gpu.in_frame)
        sys_error("gpu: scissor outside frame");
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int)gpu.surface->width) right = (int)gpu.surface->width;
    if (bottom > (int)gpu.surface->height) bottom = (int)gpu.surface->height;
    if (left > right) left = right;
    if (top > bottom) top = bottom;
    rdpq_set_scissor(left, top, right, bottom);
}

void d64_gpu_xform(const d64_gpu_xform_t *xf)
{
    const int64_t num[4] = { gpu.view.focal_x, gpu.view.focal_y, 1, 1 };
    const int64_t den[4] = { 160 * 65536, 120 * 65536, 1, 64 };
    const d64_vec3 *axis[4] = { &xf->rot.r, &xf->rot.u, &xf->rot.f, &xf->rot.f };
    uint16_t half[SS2GPU_XFORM_VECS][4];
    int widest = 0;
    int h, exp_val;

    if (!gpu.in_frame || !xf)
        sys_error("gpu: xform outside frame");
    while ((gpu.view.focal_x > ((int64_t)(160 * 65536) << widest) ||
            gpu.view.focal_y > ((int64_t)(120 * 65536) << widest)) && widest < 16)
        ++widest;
    h = 2 + gpu.clip_shift - (int)xf->shift + widest;
    if (h < 0) h = 0;
    if (h > 14) h = 14;
    exp_val = 16 + gpu.clip_shift - (int)xf->shift - h;

    for (int row = 0; row < 4; ++row) {
        const d64_fix col_vals[3] = { axis[row]->x, axis[row]->y, axis[row]->z };
        for (int col = 0; col < 3; ++col) {
            int64_t val = (int64_t)col_vals[col] * num[row];
            int32_t cell;
            if (exp_val >= 0)
                cell = clamp32(div_round(val * ((int64_t)1 << exp_val), den[row]));
            else
                cell = exp_val < -36 ? 0 : clamp32(div_round(val, den[row] << -exp_val));
            half[2 * col + 0][row] = (uint16_t)((uint32_t)cell >> 16);
            half[2 * col + 1][row] = (uint16_t)cell;
        }
    }

    int32_t tr[4];
    tr[0] = to_clip(div_round((int64_t)xf->pos.x * gpu.view.focal_x, 160 * 65536));
    tr[1] = to_clip(div_round((int64_t)xf->pos.y * gpu.view.focal_y, 120 * 65536));
    tr[2] = to_clip(xf->pos.z);
    tr[3] = to_clip(xf->pos.z >= 0 ? (int32_t)(((uint32_t)xf->pos.z + 32u) >> 6)
                                   : -(int32_t)((32u - (uint32_t)xf->pos.z) >> 6));
    for (int row = 0; row < 4; ++row) {
        half[6][row] = (uint16_t)((uint32_t)tr[row] >> 16);
        half[7][row] = (uint16_t)tr[row];
    }
    half[8][0] = (uint16_t)(1u << h);
    half[8][1] = 0u;
    half[8][2] = (uint16_t)(int16_t)-16384; /* 0xC000: -2^30 in ACC_HI:MD for reciprocal delta */
    half[8][3] = 1u;

    set_vectors(SS2GPU_CMD_SET_XFORM, SS2GPU_ST_M0I, half, SS2GPU_XFORM_VECS);
}

void d64_gpu_material(const d64_gpu_material_t *mat)
{
    int flat, flags;
    if (!gpu.in_frame || !mat)
        sys_error("gpu: material outside frame");
    flat = (mat->format == D64_GPU_FLAT || !mat->texels);
    flags = mat->flags & MODE_FLAGS;
    ++gpu.count.materials;
    if (gpu.in_2d || gpu.mode != (flags | (flat ? MODE_FLAT : 0))) {
        if (gpu.in_2d) {
            gpu.mode = -1;
            gpu.in_2d = 0;
        }
        set_3d_mode(flags, flat);
    }
    if (flat)
        rdpq_set_prim_color(color_5551(mat->flat));
    else
        upload_texture(mat);
    gpu.material = *mat;
    if (flat)
        gpu.material.texels = NULL;
    gpu.state_stale = 1;
}

void d64_gpu_mesh(const d64_gpu_vtx_t *verts, const d64_gpu_part_t *parts,
                  uint32_t part_count, const uint8_t *indices)
{
    if (!gpu.in_frame || !part_count)
        return;
    if (!verts || !parts || !indices)
        sys_error("gpu: NULL mesh buffers");
    if (gpu.in_2d || gpu.mode < 0) {
        int flat = (gpu.material.format == D64_GPU_FLAT || !gpu.material.texels);
        int flags = gpu.material.flags & MODE_FLAGS;
        gpu.in_2d = 0;
        gpu.mode = -1;
        set_3d_mode(flags, flat);
    }
    if (gpu.state_stale)
        push_material_rsp_state();

    ++gpu.count.meshes;
    gpu.count.parts += part_count;
    for (uint32_t i = 0; i < part_count; ++i) {
        gpu.count.triangles += parts[i].tri_count;
        gpu.count.vertices  += parts[i].vtx_count;
    }

    __rdpq_autosync_use(AUTOSYNC_PIPE | AUTOSYNC_TILES | AUTOSYNC_TMEM(0));
    for (uint32_t i = 0; i < part_count; ) {
        uint32_t n = part_count - i;
        if (n > SS2GPU_MESH_PARTS)
            n = SS2GPU_MESH_PARTS;
        rdpq_write(-1, gpu.overlay, SS2GPU_CMD_MESH, n,
                   PhysicalAddr(verts), PhysicalAddr(parts + i), PhysicalAddr(indices));
        i += n;
    }
}

void d64_gpu_flush(void *bytes, uint32_t size)
{
    if (bytes && size)
        data_cache_hit_writeback(bytes, size);
}

void d64_gpu_sync(void)
{
    rspq_wait();
}

void d64_gpu_2d_begin(void)
{
    if (!gpu.in_frame)
        return;
    rdpq_sync_pipe();
    rdpq_set_scissor(0, 0, (int)gpu.surface->width, (int)gpu.surface->height);
    gpu.in_2d = 1;
    gpu.mode = -1;
    gpu.texels = NULL;
    gpu.tlut = NULL;
    gpu.tile_key = 0;
}

void d64_gpu_2d_fill(int x, int y, int w, int h, uint16_t rgba5551)
{
    if (!gpu.in_frame || w <= 0 || h <= 0)
        return;
    int sw = (int)gpu.surface->width;
    int sh = (int)gpu.surface->height;
    int x0 = (x * sw) / (int)D64_WIDTH;
    int y0 = (y * sh) / (int)D64_HEIGHT;
    int x1 = ((x + w) * sw) / (int)D64_WIDTH;
    int y1 = ((y + h) * sh) / (int)D64_HEIGHT;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sw) x1 = sw;
    if (y1 > sh) y1 = sh;
    if (x1 <= x0 || y1 <= y0)
        return;
    rdpq_set_mode_fill(color_5551(rgba5551));
    rdpq_fill_rectangle(x0, y0, x1, y1);
    gpu.in_2d = 1;
    gpu.mode = -1;
}

void d64_gpu_2d_blit_ci8(const uint8_t *pixels, const uint16_t *tlut,
                         int src_w, int src_h, int dst_x, int dst_y,
                         int dst_w, int dst_h)
{
    if (!gpu.in_frame || !pixels || !tlut || src_w <= 0 || src_h <= 0)
        return;
    int sw = (int)gpu.surface->width;
    int sh = (int)gpu.surface->height;
    int x0 = (dst_x * sw) / (int)D64_WIDTH;
    int y0 = (dst_y * sh) / (int)D64_HEIGHT;
    float sx = ((float)dst_w * (float)sw) / ((float)D64_WIDTH * (float)src_w);
    float sy = ((float)dst_h * (float)sh) / ((float)D64_HEIGHT * (float)src_h);
    surface_t surf = surface_make_linear((void *)pixels, FMT_CI8, (uint32_t)src_w, (uint32_t)src_h);
    rdpq_set_mode_standard();
    rdpq_mode_begin();
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(gpu.tex_filter ? FILTER_BILINEAR : FILTER_POINT);
    rdpq_mode_end();
    rdpq_tex_upload_tlut((void *)tlut, 0, 256);
    rdpq_tex_blit(&surf, x0, y0, &(rdpq_blitparms_t){ .scale_x = sx, .scale_y = sy });
    gpu.in_2d = 1;
    gpu.mode = -1;
    gpu.texels = NULL;
    gpu.tlut = NULL;
    gpu.tile_key = 0;
}

void d64_gpu_2d_blit_ci8_sub(const uint8_t *pixels, const uint16_t *tlut,
                             int src_w, int src_h, int dst_x, int dst_y,
                             int dst_w, int dst_h, int clip_x, int clip_y,
                             int clip_w, int clip_h)
{
    if (!gpu.in_frame || !pixels || !tlut || src_w <= 0 || src_h <= 0 ||
        dst_w <= 0 || dst_h <= 0 || clip_w <= 0 || clip_h <= 0)
        return;
    int sw = (int)gpu.surface->width;
    int sh = (int)gpu.surface->height;
    int cx0 = (clip_x * sw) / (int)D64_WIDTH;
    int cy0 = (clip_y * sh) / (int)D64_HEIGHT;
    int cx1 = ((clip_x + clip_w) * sw) / (int)D64_WIDTH;
    int cy1 = ((clip_y + clip_h) * sh) / (int)D64_HEIGHT;
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > sw) cx1 = sw;
    if (cy1 > sh) cy1 = sh;
    if (cx1 <= cx0 || cy1 <= cy0)
        return;

    int x0 = (dst_x * sw) / (int)D64_WIDTH;
    int y0 = (dst_y * sh) / (int)D64_HEIGHT;
    float sx = ((float)dst_w * (float)sw) / ((float)D64_WIDTH * (float)src_w);
    float sy = ((float)dst_h * (float)sh) / ((float)D64_HEIGHT * (float)src_h);
    surface_t surf = surface_make_linear((void *)pixels, FMT_CI8, (uint32_t)src_w, (uint32_t)src_h);
    rdpq_set_scissor(cx0, cy0, cx1, cy1);
    rdpq_set_mode_standard();
    rdpq_mode_begin();
    rdpq_mode_tlut(TLUT_RGBA16);
    rdpq_mode_filter(gpu.tex_filter ? FILTER_BILINEAR : FILTER_POINT);
    rdpq_mode_end();
    rdpq_tex_upload_tlut((void *)tlut, 0, 256);
    rdpq_tex_blit(&surf, x0, y0, &(rdpq_blitparms_t){ .scale_x = sx, .scale_y = sy });
    rdpq_set_scissor(0, 0, sw, sh);
    gpu.in_2d = 1;
    gpu.mode = -1;
    gpu.texels = NULL;
    gpu.tlut = NULL;
    gpu.tile_key = 0;
}

void d64_gpu_frame_end(d64_gpu_counts_t *counts)
{
    if (!gpu.in_frame)
        sys_error("gpu: frame_end outside frame");
    gpu.count.submit_us = (uint32_t)TICKS_TO_US(get_ticks() - gpu.start_ticks);

    if (sys_display_pak) {
        /* Expansion Pak triple-buffered async presentation for speedup. */
        gpu.async_pending = 1;
        rdpq_detach_cb(async_present_cb, gpu.surface);
        rspq_flush();
        gpu.count.done_us = (uint32_t)TICKS_TO_US(get_ticks() - gpu.start_ticks);
    } else {
        rdpq_detach();
        rspq_wait();
        gpu.count.done_us = (uint32_t)TICKS_TO_US(get_ticks() - gpu.start_ticks);
        sys_set_last_surface(gpu.surface);
        display_show(gpu.surface);
    }

    if (counts)
        *counts = gpu.count;
    gpu.in_frame = 0;
}

int d64_gpu_in_frame(void)
{
    return gpu.in_frame;
}

void d64_gpu_finish(void)
{
    rspq_wait();
    while (gpu.async_pending) {
    }
}

d64_gpu_vtx_t *d64_gpu_scratch_verts(uint32_t count)
{
    if (gpu.s_vused + count > SCRATCH_MAX_VERTS)
        return NULL;
    d64_gpu_vtx_t *p = gpu.s_verts[gpu.s_frame] + gpu.s_vused;
    gpu.s_vused += count;
    return p;
}

d64_gpu_part_t *d64_gpu_scratch_parts(uint32_t count)
{
    if (gpu.s_pused + count > SCRATCH_MAX_PARTS)
        return NULL;
    d64_gpu_part_t *p = gpu.s_parts[gpu.s_frame] + gpu.s_pused;
    gpu.s_pused += count;
    return p;
}

uint8_t *d64_gpu_scratch_indices(uint32_t count)
{
    if (gpu.s_iused + count > SCRATCH_MAX_INDICES)
        return NULL;
    uint8_t *p = gpu.s_indices[gpu.s_frame] + gpu.s_iused;
    gpu.s_iused += count;
    return p;
}
