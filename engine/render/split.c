/* SPDX-License-Identifier: MIT */
/* TLB code unit `split`: 2-player stacked split-screen multi-viewport renderer.
 * Works on stock 4 MiB (320x120 each) and Expansion Pak 8 MiB (640x200 each at 640x400). */
#include <string.h>
#include "d64/gpu.h"
#include "engine/core/fmt.h"
#include "engine/core/sys.h"
#include "engine/render/render.h"
#include "engine/ui/font.h"

uint32_t d64_unit_split(uint32_t arg)
{
    (void)arg;
    const d64_level_view_t *lvl = g_split_lvl;
    const d64_game_state_t *gs = g_split_gs;
    int16_t sw = (int16_t)sys_display_width();
    int16_t sh = (int16_t)sys_display_height();
    int16_t half_h = (int16_t)(sh / 2);
    d64_gpu_viewport_t vp_top = { 0, 0, sw, half_h };
    d64_gpu_viewport_t vp_bot = { 0, half_h, sw, (int16_t)(sh - half_h) };
    d64_vis_set_t vis0, vis1;

    memset(&g_split_stats, 0, sizeof(g_split_stats));
    memset(&vis0, 0, sizeof(vis0));
    memset(&vis1, 0, sizeof(vis1));

    d64_gpu_frame_begin(0x0841u, 1);
    d64_render_view(lvl, gs, 0u, &vp_top, &vis0);
    d64_render_view(lvl, gs, gs->player_count >= 2u ? 1u : 0u, &vp_bot, &vis1);

    /* Split divider + per-player HUD strips in 2D pass. */
    d64_gpu_2d_begin();
    d64_gpu_2d_fill(0, 119, 320, 2, 0xffffu);
    d64_render_hud_player_strip(&gs->players[0], 0, 119, "P1");
    d64_render_hud_player_strip(&gs->players[gs->player_count >= 2u ? 1u : 0u], 121, 119, "P2");

    char hdr[48];
    d64_snprintf(hdr, sizeof(hdr), "2P SPLIT %ux%u %s",
                 (unsigned)sw, (unsigned)sh,
                 sys_display_modes() > 1u ? "8MB PAK" : "4MB");
    d64_font_draw(6, 4, 1, 0xffe1u, hdr);

    d64_gpu_frame_end(&g_split_stats.gpu);
    g_split_stats.vis_segs = (uint32_t)vis0.count + vis1.count;
    g_split_stats.portals_culled = vis0.portals_culled + vis1.portals_culled;
    return 0u;
}
