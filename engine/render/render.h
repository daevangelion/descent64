/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_RENDER_H
#define D64_ENGINE_RENDER_H

#include <stdint.h>
#include "d64/game.h"
#include "d64/gpu.h"
#include "d64/res.h"

#define D64_VIS_MAX_SEGS 128u

typedef struct {
    uint16_t seg;
    int16_t  x0, y0, x1, y1; /* screen scissor in viewport coords */
} d64_vis_seg_t;

typedef struct {
    d64_vis_seg_t list[D64_VIS_MAX_SEGS];
    uint16_t      count;
    uint32_t      portals_tested;
    uint32_t      portals_culled;
} d64_vis_set_t;

typedef struct {
    uint32_t vis_segs;
    uint32_t portals_culled;
    d64_gpu_counts_t gpu;
} d64_render_stats_t;

void d64_compute_view_focal(const d64_gpu_viewport_t *vp, int full_w, int full_h,
                            d64_fix *out_fx, d64_fix *out_fy);

void d64_portal_walk(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                     const d64_ship_t *cam, const d64_gpu_viewport_t *vp,
                     d64_vis_set_t *out);

void d64_render_set_interp(uint8_t q8);
void d64_render_set_pip_pass(int is_pip);
int  d64_render_is_pip_pass(void);
void d64_render_set_pip_shot(int shot_idx);

void d64_render_world_ex(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                         const d64_ship_t *cam, const d64_gpu_viewport_t *vp,
                         d64_vis_set_t *vis_out);

void d64_render_view(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                     unsigned player_idx, const d64_gpu_viewport_t *vp,
                     d64_vis_set_t *vis_out);

void d64_render_draw_mesh_submodel(const d64_mesh_bank_t *mb, unsigned mesh_id,
                                   int submodel_filter, const d64_gpu_xform_t *xf,
                                   uint16_t tint5551);

void d64_render_hud_1p(const d64_game_state_t *gs, const d64_render_stats_t *st);
void d64_render_hud_player_strip(const d64_ship_t *sh, int y_top, int height, const char *label);
void d64_render_automap(const d64_level_view_t *lvl, const d64_game_state_t *gs);

void d64_render_frame_1p(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                         d64_render_stats_t *stats);
void d64_render_frame_split(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                            d64_render_stats_t *stats);

/* Shared render handoff for `split` TLB code unit. */
extern const d64_level_view_t *g_split_lvl;
extern const d64_game_state_t *g_split_gs;
extern d64_render_stats_t g_split_stats;

#endif
