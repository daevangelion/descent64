/* SPDX-License-Identifier: MIT */
/* Shared application boot, TLB unit lifecycle, interactive campaign + pause + music loop,
 * and deterministic selftest (including full Demo Levels 1..7 completion check). */
#include <string.h>
#include "d64/code.h"
#include "d64/game.h"
#include "d64/gpu.h"
#include "d64/io.h"
#include "d64/limits.h"
#include "d64/mem.h"
#include "d64/res.h"
#include "d64/save.h"
#include "engine/core/app.h"
#include "engine/core/fmt.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/render/render.h"
#include "engine/snd/music.h"
#include "engine/snd/sd_wav.h"
#include "engine/ui/font.h"
#include "engine/ui/front.h"
#include "n64midi/mix.h"

static void pump_sfx_events(const d64_game_state_t *gs)
{
    if (gs && g_d64_opts.sfx_on) {
        uint8_t n = gs->sfx_qcount;
        if (n > D64_MAX_SFX_EVENTS)
            n = (uint8_t)D64_MAX_SFX_EVENTS;
        for (uint8_t i = 0u; i < n; ++i) {
            const d64_sfx_ev_t *ev = &gs->sfx_queue[i];
            sys_snd_play_3d(ev->id, ev->vol, ev->pan);
        }
    }
    sys_snd_frame();
}

static void play_level_music(uint8_t lvl_idx)
{
    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
    if (!d64_music_available())
        return;
    (void)d64_music_play_level(lvl_idx);
}

static void draw_pause_overlay(uint8_t cursor, uint8_t sub_mode, uint8_t slot_cursor,
                               const char *status_msg, uint16_t status_col)
{
    char buf[48];
    d64_gpu_2d_begin();
    if (sub_mode == 1u || sub_mode == 2u) {
        d64_gpu_2d_fill(34, 46, 252, 148, 0x1085u);
        d64_gpu_2d_fill(34, 46, 252, 2, 0x5295u);
        d64_gpu_2d_fill(34, 192, 252, 2, 0x0001u);
        d64_gpu_2d_fill(34, 46, 2, 148, 0x5295u);
        d64_gpu_2d_fill(284, 46, 2, 148, 0x0001u);
        d64_font_draw_centered(160, 54, 1, 0xffe1u,
                               (sub_mode == 1u) ? "SAVE GAME - SELECT SLOT" : "LOAD GAME - SELECT SLOT");
        for (uint8_t i = 0u; i < D64_SAVE_MAX_SLOTS; ++i) {
            const d64_save_slot_info_t *si = d64_save_slot_info(i);
            uint16_t col = (i == slot_cursor) ? 0xffe1u : 0xdedbu;
            int y = 74 + (int)i * 18;
            if (si && si->valid) {
                d64_snprintf(buf, sizeof(buf), "%s S%u: %-8s L%u SCR:%lu",
                             (i == slot_cursor) ? ">" : " ",
                             (unsigned)(i + 1u), si->pilot_name,
                             (unsigned)(si->level_index + 1u),
                             (unsigned long)si->summary_score);
            } else {
                d64_snprintf(buf, sizeof(buf), "%s S%u: -- EMPTY --",
                             (i == slot_cursor) ? ">" : " ", (unsigned)(i + 1u));
            }
            d64_font_draw(46, y, 1, col, buf);
        }
        if (status_msg && status_msg[0])
            d64_font_draw_centered(160, 166, 1, status_col, status_msg);
        d64_font_draw_centered(160, 180, 1, 0x8c71u,
                               (sub_mode == 1u) ? "A: SAVE   B: BACK" : "A: LOAD   B: BACK");
        return;
    }

    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    const d64_game_state_t *pgs = d64_game_state();
    int box_y = is_d2 ? 20 : 28;
    int box_h = is_d2 ? 198 : 182;
    int step  = is_d2 ? 14 : 15;
    int y0    = is_d2 ? 42 : 52;
    uint8_t abort_idx = is_d2 ? 10u : 8u;

    d64_gpu_2d_fill(68, box_y, 184, box_h, 0x1085u);
    d64_gpu_2d_fill(68, box_y, 184, 2, 0x5295u);
    d64_gpu_2d_fill(68, box_y + box_h - 2, 184, 2, 0x0001u);
    d64_gpu_2d_fill(68, box_y, 2, box_h, 0x5295u);
    d64_gpu_2d_fill(250, box_y, 2, box_h, 0x0001u);
    d64_font_draw_centered(160, box_y + 8, 1, 0xffe1u, "PAUSED");

    d64_font_draw(84, y0 + 0 * step, 1, cursor == 0 ? 0xffe1u : 0xdedbu, cursor == 0 ? "> RESUME GAME" : "  RESUME GAME");
    d64_font_draw(84, y0 + 1 * step, 1, cursor == 1 ? 0x2fe9u : 0xdedbu, cursor == 1 ? "> AUTOMAP" : "  AUTOMAP");
    d64_font_draw(84, y0 + 2 * step, 1, cursor == 2 ? 0x2fe9u : 0xdedbu, cursor == 2 ? "> SAVE GAME" : "  SAVE GAME");
    d64_font_draw(84, y0 + 3 * step, 1, cursor == 3 ? 0x07ffu : 0xdedbu, cursor == 3 ? "> LOAD GAME" : "  LOAD GAME");
    d64_font_draw(84, y0 + 4 * step, 1, cursor == 4 ? 0xffe1u : 0xdedbu, cursor == 4 ? "> RESTART LEVEL" : "  RESTART LEVEL");
    {
        const char *mus_lbl = !g_d64_opts.music_on
                                  ? "OFF"
                                  : (g_d64_opts.music_source == D64_MUSIC_SRC_MIDI
                                         ? "MIDI ONLY"
                                         : (d64_music_sd_active() ? "SD WAV" : "AUTO (SD)"));
        d64_snprintf(buf, sizeof(buf), "%s MUSIC: %s", cursor == 5 ? ">" : " ", mus_lbl);
        d64_font_draw(84, y0 + 5 * step, 1, cursor == 5 ? 0xffe1u : 0xdedbu, buf);
    }
    d64_snprintf(buf, sizeof(buf), "%s SOUND FX: %s", cursor == 6 ? ">" : " ", g_d64_opts.sfx_on ? "ON" : "OFF");
    d64_font_draw(84, y0 + 6 * step, 1, cursor == 6 ? 0xffe1u : 0xdedbu, buf);
    d64_snprintf(buf, sizeof(buf), "%s INVERT PITCH: %s", cursor == 7 ? ">" : " ", g_d64_opts.invert_pitch ? "YES" : "NO");
    d64_font_draw(84, y0 + 7 * step, 1, cursor == 7 ? 0xffe1u : 0xdedbu, buf);
    if (is_d2) {
        const d64_ship_t *p0 = pgs ? &pgs->players[0] : NULL;
        const char *hl_st = (p0 && (p0->d2_flags & D64_D2_HEADLIGHT))
                                ? ((p0->d2_flags & D64_D2_HEADLIGHT_ON) ? "ON" : "OFF")
                                : "--";
        d64_snprintf(buf, sizeof(buf), "%s HEADLIGHT: %s", cursor == 8 ? ">" : " ", hl_st);
        d64_font_draw(84, y0 + 8 * step, 1, cursor == 8 ? 0xffe1u : 0xdedbu, buf);
        d64_font_draw(84, y0 + 9 * step, 1, cursor == 9 ? 0x07ffu : 0xdedbu,
                      cursor == 9 ? "> CONVERT EN->SH" : "  CONVERT EN->SH");
    }
    d64_font_draw(84, y0 + (int)abort_idx * step, 1, cursor == abort_idx ? 0xf801u : 0xdedbu,
                  cursor == abort_idx ? "> ABORT TO MENU" : "  ABORT TO MENU");

    if (status_msg && status_msg[0])
        d64_font_draw_centered(160, box_y + box_h - 14, 1, status_col, status_msg);
}

/* Verify every demo level (1..7) loads inside 4 MiB pools, unlocks exit on reactor/boss kill,
 * and completes cleanly upon entering the exit trigger. */
static int verify_demo_levels_completable(void)
{
    uint32_t total = d64_res_manifest()->level_count;
    uint32_t ncheck = total >= 7u ? 7u : total;
    int all_ok = 1;
    if (!(d64_res_manifest()->flags & (D64_GAME_FLAG_D1 | D64_GAME_FLAG_D2)))
        return 1; /* synth single-corridor mode */

    for (uint32_t li = 0u; li < ncheck; ++li) {
        if (d64_res_load_level(li) != 0) {
            log_printf("selftest-demo: FAIL load level %lu\n", (unsigned long)(li + 1u));
            return 0;
        }
        const d64_level_view_t *lvl = d64_res_level();
        d64_game_start(lvl, 1u, 1u, 0u);
        d64_game_state_t *mut = d64_game_state_mut();

        /* Locate level reactor (or boss on L7) and exit trigger. */
        int target_idx = -1, exit_idx = -1;
        for (uint16_t r = 0u; r < mut->nrobots; ++r) {
            if (mut->robots[r].is_boss || mut->robots[r].ent_type == D64_ENT_REACTOR) {
                target_idx = (int)r;
                if (mut->robots[r].is_boss) break;
            }
        }
        for (uint16_t d = 0u; d < mut->ndoors; ++d) {
            if (mut->doors[d].trig_kind == D64_TRIG_EXIT) {
                exit_idx = (int)d;
                break;
            }
        }
        if (target_idx < 0 || exit_idx < 0) {
            log_printf("selftest-demo: L%lu missing reactor(%d) or exit(%d)\n",
                       (unsigned long)(li + 1u), target_idx, exit_idx);
            all_ok = 0;
            continue;
        }

        /* Place player facing the reactor/boss with Fusion weapon and fire until destroyed! */
        d64_robot_t *tgt = &mut->robots[target_idx];
        d64_ship_t *pl = &mut->players[0];
        uint16_t boss_start_seg = tgt->seg;
        int boss_teleported = 0;
        static const int8_t k_aim_dirs[6][3] = {
            { 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }
        };
        pl->invuln_ticks = 2400u;
        pl->energy = 200;
        pl->primary_mask |= (uint8_t)(1u << D64_WP_FUSION);
        pl->weapon = D64_WP_FUSION;

        d64_pad_t fire_pad;
        memset(&fire_pad, 0, sizeof(fire_pad));
        for (uint32_t t = 0u; t < 2400u && !mut->reactor_destroyed; ++t) {
            if (tgt->is_boss && tgt->seg != boss_start_seg)
                boss_teleported = 1;
            /* Track target cleanly across boss arena teleports without clipping walls. */
            d64_vec3 vantage = { tgt->pos.x, tgt->pos.y, tgt->pos.z - D64_I2F(14) };
            for (int dir_i = 0; dir_i < 6; ++dir_i) {
                d64_vec3 cand = {
                    tgt->pos.x + D64_I2F((int32_t)k_aim_dirs[dir_i][0] * 14),
                    tgt->pos.y + D64_I2F((int32_t)k_aim_dirs[dir_i][1] * 14),
                    tgt->pos.z + D64_I2F((int32_t)k_aim_dirs[dir_i][2] * 14)
                };
                if (d64_los_clear(lvl, mut, tgt->seg, cand, tgt->seg, tgt->pos)) {
                    vantage = cand;
                    break;
                }
            }
            pl->pos = vantage;
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->seg = tgt->seg;
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){
                tgt->pos.x - pl->pos.x, tgt->pos.y - pl->pos.y, tgt->pos.z - pl->pos.z
            });
            pl->energy = 200;
            /* Hold Z to charge Fusion, release once charged to fire! */
            fire_pad.buttons = (pl->fusion_charge >= 25u) ? 0u : D64_BTN_Z;
            d64_game_tick(lvl, &fire_pad, NULL);
        }

        /* Once reactor/boss destroyed and countdown running, wait for exit door to open,
         * fly through the open exit trigger portal, verify all 4 exit stages & exterior blast, and complete! */
        int saw_exit_seq = 0;
        uint8_t chain_len = 0u;
        uint8_t stage_mask = 0u;
        int saw_mine_destroyed = 0;
        int shot_exterior = 0;
        if (mut->reactor_destroyed) {
            const d64_door_t *ex = &mut->doors[exit_idx];
            d64_pad_t idle;
            memset(&idle, 0, sizeof(idle));
            for (uint32_t w = 0u; w < 35u && d64_door_blocks(mut, (uint8_t)exit_idx); ++w)
                d64_game_tick(lvl, &idle, NULL);

            /* Locate the exit trigger face (src_seg, src_side) and fly straight across its portal! */
            uint16_t ex_src_seg = ex->seg0;
            uint8_t  ex_src_side = ex->side0;
            if (lvl->triggers && lvl->hdr->ntriggers > 0u) {
                for (uint16_t ti = 0u; ti < lvl->hdr->ntriggers; ++ti) {
                    if (lvl->triggers[ti].action == D64_TACT_EXIT) {
                        ex_src_seg  = lvl->triggers[ti].src_seg;
                        ex_src_side = lvl->triggers[ti].src_side;
                        break;
                    }
                }
            }
            const d64_portal_t *ex_pt = NULL;
            if (ex_src_seg < lvl->hdr->nsegs) {
                const d64_seg_t *es = &lvl->segs[ex_src_seg];
                for (uint16_t pi = 0u; pi < es->portal_count; ++pi) {
                    const d64_portal_t *pt = &lvl->portals[es->portal_first + pi];
                    if (pt->side == ex_src_side) {
                        ex_pt = pt;
                        break;
                    }
                }
            }
            if (ex_pt) {
                d64_vec3 ctr = {
                    D64_I2F((int32_t)(ex_pt->verts[0][0] + ex_pt->verts[1][0] +
                                      ex_pt->verts[2][0] + ex_pt->verts[3][0]) / 4),
                    D64_I2F((int32_t)(ex_pt->verts[0][1] + ex_pt->verts[1][1] +
                                      ex_pt->verts[2][1] + ex_pt->verts[3][1]) / 4),
                    D64_I2F((int32_t)(ex_pt->verts[0][2] + ex_pt->verts[1][2] +
                                      ex_pt->verts[2][2] + ex_pt->verts[3][2]) / 4)
                };
                d64_vec3 n_in = {
                    (d64_fix)ex_pt->plane_n[0] << 2,
                    (d64_fix)ex_pt->plane_n[1] << 2,
                    (d64_fix)ex_pt->plane_n[2] << 2
                };
                if (ex_pt->door_idx < mut->ndoors) {
                    for (uint32_t w = 0u; w < 35u && d64_door_blocks(mut, ex_pt->door_idx); ++w)
                        d64_game_tick(lvl, &idle, NULL);
                }
                pl->seg = ex_src_seg;
                pl->pos = (d64_vec3){
                    ctr.x + d64_fix_mul(n_in.x, D64_I2F(2)),
                    ctr.y + d64_fix_mul(n_in.y, D64_I2F(2)),
                    ctr.z + d64_fix_mul(n_in.z, D64_I2F(2))
                };
                pl->vel = (d64_vec3){
                    -d64_fix_mul(n_in.x, D64_I2F(55)),
                    -d64_fix_mul(n_in.y, D64_I2F(55)),
                    -d64_fix_mul(n_in.z, D64_I2F(55))
                };
                d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -n_in.x, -n_in.y, -n_in.z });
                d64_pad_t thrust_pad;
                memset(&thrust_pad, 0, sizeof(thrust_pad));
                thrust_pad.buttons = D64_BTN_A;
                for (uint32_t w = 0u; w < 45u && !mut->exit_seq_active; ++w)
                    d64_game_tick(lvl, &thrust_pad, NULL);
            } else {
                pl->seg = (ex->seg1 < lvl->hdr->nsegs) ? ex->seg1 : ex->seg0;
                pl->pos = (d64_vec3){ D64_I2F(ex->center[0]), D64_I2F(ex->center[1]), D64_I2F(ex->center[2]) };
                d64_game_tick(lvl, &idle, NULL);
            }

            if (mut->exit_seq_active) {
                saw_exit_seq = 1;
                chain_len = mut->exit_chain_len;
                stage_mask |= (uint8_t)(1u << mut->exit_stage);
            }
            for (uint32_t et = 0u; et < 600u && !mut->level_complete; ++et) {
                d64_game_tick(lvl, &idle, NULL);
                if (mut->exit_seq_active) {
                    if (!saw_exit_seq) {
                        saw_exit_seq = 1;
                        chain_len = mut->exit_chain_len;
                    }
                    if (mut->exit_stage <= 4u)
                        stage_mask |= (uint8_t)(1u << mut->exit_stage);
                }
                if (mut->exit_mine_destroyed)
                    saw_mine_destroyed = 1;
                if (li == 0u && !shot_exterior && mut->exit_stage == D64_EXIT_OUTSIDE &&
                    mut->exit_stage_ticks == 35u) {
                    d64_render_frame_1p(lvl, mut, NULL);
                    d64_gpu_finish();
                    sys_shot("exit_exterior");
                    shot_exterior = 1;
                }
            }
        }

        int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
        int ok = (mut->reactor_destroyed && mut->countdown_ticks > 0u &&
                  saw_exit_seq && chain_len >= (is_d2 ? 1u : 4u) &&
                  (stage_mask & 0x1eu) == 0x1eu && saw_mine_destroyed &&
                  mut->level_complete &&
                  (is_d2 || !tgt->is_boss || boss_teleported));
        log_printf("selftest-demo: L%lu %s (segs=%u bots=%u doors=%u reactor=%u exit_seq=%d chain=%u stages=%02x dest=%d done=%u tp=%d cd=%lu)\n",
                   (unsigned long)(li + 1u), ok ? "PASS" : "FAIL",
                   (unsigned)lvl->hdr->nsegs, (unsigned)mut->nrobots, (unsigned)mut->ndoors,
                   (unsigned)mut->reactor_destroyed, saw_exit_seq, (unsigned)chain_len,
                   (unsigned)stage_mask, saw_mine_destroyed,
                   (unsigned)mut->level_complete, boss_teleported, (unsigned long)mut->countdown_ticks);
        if (!ok) all_ok = 0;
    }
    return all_ok;
}

/* Verify Level 1 animated see-through fan (fan01), grills/grates (metl127), and Energy Center curtains. */
static int verify_l1_fans_and_grills(const d64_level_view_t *lvl)
{
    int fan_ok = 0;
    unsigned see_through_solid = 0u;
    unsigned illusion_anim = 0u;
    uint16_t d;

    if (!(d64_res_manifest()->flags & D64_GAME_FLAG_D1))
        return 1; /* synth mode */

    d64_game_start(lvl, 1u, 1u, 0u);
    const d64_game_state_t *gs = d64_game_state();

    for (d = 0u; d < gs->ndoors; ++d) {
        const d64_door_t *dr = &gs->doors[d];
        uint8_t ac = (lvl->tex_hdr && lvl->tex_entries && dr->material_id < lvl->tex_hdr->count)
                         ? lvl->tex_entries[dr->material_id].anim_count : 1u;
        int vis_blk = d64_door_blocks_vis(gs, (uint8_t)d);
        int col_blk = d64_door_blocks(gs, (uint8_t)d);

        if (((dr->seg0 == 135u && dr->seg1 == 142u) || (dr->seg0 == 142u && dr->seg1 == 135u)) &&
            dr->see_through == 1u && ac > 1u && vis_blk == 0 && col_blk == 1) {
            fan_ok = 1;
        }
        if ((dr->wall_type == D64_WALL_CLOSED || dr->wall_type == D64_WALL_BLASTABLE) &&
            dr->see_through == 1u && vis_blk == 0 && col_blk == 1) {
            see_through_solid++;
        }
        if (dr->wall_type == D64_WALL_ILLUSION && dr->see_through == 1u &&
            dr->part_idx != 0xffffu && ac > 1u && vis_blk == 0 && col_blk == 0) {
            illusion_anim++;
        }
    }

    int ok = fan_ok && (see_through_solid >= 2u) && (illusion_anim >= 1u);
    log_printf("selftest-l1-walls: %s (fan01=%d see_through_solid=%u illusion_anim=%u)\n",
               ok ? "PASS" : "FAIL", fan_ok, see_through_solid, illusion_anim);
    return ok;
}

/* Deterministic Pass 2 parity check: Portal LOS across closed/open doors & timed auto-door cycle. */
static int verify_pass2_parity(const d64_level_view_t *lvl)
{
    int los_closed_ok = 0, los_open_ok = 0, door_cycle_ok = 0;
    int auto_idx = -1;
    uint16_t d, p_i;
    d64_vec3 pos_a = { 0, 0, 0 }, pos_b = { 0, 0, 0 };

    d64_game_start(lvl, 1u, 1u, 0u);
    d64_game_state_t *mut = d64_game_state_mut();

    /* Locate an unlocked closed AUTO door connecting two valid segments. */
    for (d = 0u; d < mut->ndoors; ++d) {
        const d64_door_t *dr = &mut->doors[d];
        if (dr->wall_type == D64_WALL_DOOR && dr->state == 0u &&
            (dr->key_flags & D64_DOOR_FLAG_AUTO) &&
            !(dr->key_flags & (D64_DOOR_FLAG_LOCKED | D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED | D64_DOOR_FLAG_REACTOR)) &&
            dr->unlock_mask == 0u &&
            dr->seg0 < lvl->hdr->nsegs && dr->seg1 < lvl->hdr->nsegs) {
            const d64_seg_t *s0 = &lvl->segs[dr->seg0];
            for (p_i = 0u; p_i < s0->portal_count; ++p_i) {
                const d64_portal_t *pt = &lvl->portals[s0->portal_first + p_i];
                if (pt->door_idx == d && pt->neighbor_seg == dr->seg1) {
                    d64_vec3 n_fix = {
                        (d64_fix)pt->plane_n[0] << 2,
                        (d64_fix)pt->plane_n[1] << 2,
                        (d64_fix)pt->plane_n[2] << 2
                    };
                    d64_vec3 ctr = {
                        D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2])
                    };
                    pos_a = (d64_vec3){
                        ctr.x + d64_fix_mul(n_fix.x, D64_I2F(6)),
                        ctr.y + d64_fix_mul(n_fix.y, D64_I2F(6)),
                        ctr.z + d64_fix_mul(n_fix.z, D64_I2F(6))
                    };
                    pos_b = (d64_vec3){
                        ctr.x - d64_fix_mul(n_fix.x, D64_I2F(6)),
                        ctr.y - d64_fix_mul(n_fix.y, D64_I2F(6)),
                        ctr.z - d64_fix_mul(n_fix.z, D64_I2F(6))
                    };
                    auto_idx = (int)d;
                    break;
                }
            }
            if (auto_idx >= 0) break;
        }
    }

    if (auto_idx >= 0) {
        d64_door_t *dr = &mut->doors[auto_idx];
        d64_ship_t *pl = &mut->players[0];
        d64_pad_t idle;
        int saw_opening = 0, saw_open = 0, saw_closed_again = 0;
        uint32_t t;
        memset(&idle, 0, sizeof(idle));

        /* Clear any nearby robots so auto-close isn't obstructed by a random guard. */
        for (uint16_t r = 0u; r < mut->nrobots; ++r)
            mut->robots[r].active = 0u;

        /* 1. Portal LOS MUST be blocked (0) while door is closed. */
        los_closed_ok = (d64_los_clear(lvl, mut, dr->seg0, pos_a, dr->seg1, pos_b) == 0);

        /* 2. Approach door -> transitions 0 -> 1 (opening), then move player clear. */
        pl->seg = dr->seg0;
        pl->pos = pos_a;
        pl->vel = (d64_vec3){ 0, 0, 0 };
        d64_game_tick(lvl, &idle, NULL);
        saw_opening = (dr->state == 1u && dr->open_frac > 0u && dr->open_frac < 15u);

        /* Move player away so door opens fully and auto-closes cleanly. */
        pl->seg = lvl->hdr->spawn_seg;
        pl->pos = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
        pl->vel = (d64_vec3){ 0, 0, 0 };

        for (t = 0u; t < 35u; ++t) {
            d64_game_tick(lvl, &idle, NULL);
            if (!los_open_ok && dr->open_frac >= 15u)
                los_open_ok = (d64_los_clear(lvl, mut, dr->seg0, pos_a, dr->seg1, pos_b) == 1);
            if (dr->state == 2u && dr->close_timer > 0u)
                saw_open = 1;
        }
        for (t = 0u; t < 200u; ++t) {
            d64_game_tick(lvl, &idle, NULL);
            if (dr->state == 0u) {
                saw_closed_again = (d64_los_clear(lvl, mut, dr->seg0, pos_a, dr->seg1, pos_b) == 0);
                break;
            }
        }
        door_cycle_ok = (saw_opening && saw_open && saw_closed_again);
    } else {
        /* Synth corridor fallback (no auto-doors): verify open-portal LOS & 240u fast-reject. */
        const d64_seg_t *s0 = &lvl->segs[0];
        los_closed_ok = (d64_los_clear(lvl, mut, 0u, (d64_vec3){ 0, 0, 0 }, 0u,
                                       (d64_vec3){ D64_I2F(300), 0, 0 }) == 0);
        if (s0->portal_count > 0u) {
            uint16_t nseg = lvl->portals[s0->portal_first].neighbor_seg;
            pos_a = (d64_vec3){ D64_I2F(s0->sphere_center[0]), D64_I2F(s0->sphere_center[1]), D64_I2F(s0->sphere_center[2]) };
            pos_b = (d64_vec3){ D64_I2F(lvl->segs[nseg].sphere_center[0]), D64_I2F(lvl->segs[nseg].sphere_center[1]), D64_I2F(lvl->segs[nseg].sphere_center[2]) };
            los_open_ok = (d64_los_clear(lvl, mut, 0u, pos_a, nseg, pos_b) == 1);
        } else {
            los_open_ok = 1;
        }
        door_cycle_ok = 1;
    }

    int ok = los_closed_ok && los_open_ok && door_cycle_ok;
    log_printf("selftest-parity: %s (auto_door=%d los_closed=%d los_open=%d door_cycle=%d)\n",
               ok ? "PASS" : "FAIL", auto_idx, los_closed_ok, los_open_ok, door_cycle_ok);
    return ok;
}

/* Deterministic Pass 3 parity check: Fusion charge/overload, Smart Missile 6 homing children,
 * Proximity Bomb 2.0s arming delay, and alternating H/V Spreadfire phase. */
static int verify_pass3_parity(const d64_level_view_t *lvl)
{
    int16_t fusion_dmg = 0;
    int overload_ok = 0, prox_delay_ok = 0, prox_det_ok = 0, spread_ok = 0;
    unsigned max_smart_plasma = 0u;
    d64_pad_t idle, z_pad, r_pad;
    uint32_t t;
    unsigned i;

    memset(&idle, 0, sizeof(idle));
    memset(&z_pad, 0, sizeof(z_pad));
    memset(&r_pad, 0, sizeof(r_pad));
    z_pad.buttons = D64_BTN_Z;
    r_pad.buttons = D64_BTN_R;

    d64_game_start(lvl, 1u, 1u, 0u);
    d64_game_state_t *mut = d64_game_state_mut();
    d64_ship_t *pl = &mut->players[0];

    /* Disable stray robots so only controlled test entities participate. */
    for (uint16_t r = 0u; r < mut->nrobots; ++r)
        mut->robots[r].active = 0u;

    /* 1. Fusion hold-to-charge (45 ticks -> damage > 120) & overload (> 60 ticks -> self-damage). */
    pl->primary_mask |= (uint8_t)(1u << D64_WP_FUSION);
    pl->weapon = D64_WP_FUSION;
    pl->energy = 200;
    pl->shields = 100;
    pl->invuln_ticks = 0u;
    pl->fire_cd = 0u;
    pl->fusion_charge = 0u;
    for (t = 0u; t < 45u; ++t) {
        pl->energy = 200;
        d64_game_tick(lvl, &z_pad, NULL);
    }
    d64_game_tick(lvl, &idle, NULL);
    for (i = 0u; i < D64_MAX_SHOTS; ++i) {
        if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_FUSION) {
            fusion_dmg = mut->shots[i].damage;
            break;
        }
    }

    pl->fire_cd = 0u;
    pl->fusion_charge = 0u;
    pl->shields = 100;
    pl->energy = 200;
    pl->invuln_ticks = 0u;
    for (t = 0u; t < 70u; ++t) {
        pl->energy = 200;
        d64_game_tick(lvl, &z_pad, NULL);
    }
    overload_ok = (pl->shields < 100);

    /* 2. Smart Missile detonation spawns >= 4 homing D64_SHOT_SMART_PLASMA children. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->weapon = D64_WP_LASER;
    pl->fusion_charge = 0u;
    pl->sec_weapon = D64_SEC_SMART;
    pl->sec_ammo[D64_SEC_SMART] = 2u;
    pl->sec_cd = 0u;
    pl->invuln_ticks = 600u;
    pl->vel = (d64_vec3){ 0, 0, 0 };
    if (mut->nrobots == 0u)
        mut->nrobots = 1u;
    {
        d64_robot_t *tgt = &mut->robots[0];
        memset(tgt, 0, sizeof(*tgt));
        tgt->active = 1u;
        tgt->ent_type = D64_ENT_ROBOT;
        tgt->seg = pl->seg;
        tgt->hp = 500;
        tgt->max_hp = 500;
        tgt->radius = 8u;
        tgt->fire_cd = 200u;
        tgt->pos = (d64_vec3){
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(12)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(12)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(12))
        };
        tgt->fwd = (d64_vec3){ -pl->orient.f.x, -pl->orient.f.y, -pl->orient.f.z };
    }
    d64_game_tick(lvl, &r_pad, NULL);
    for (t = 0u; t < 20u; ++t) {
        unsigned cnt = 0u;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active &&
                mut->shots[i].kind == D64_SHOT_SMART_PLASMA &&
                mut->shots[i].homing == 1u)
                cnt++;
        }
        if (cnt > max_smart_plasma)
            max_smart_plasma = cnt;
        if (max_smart_plasma >= 6u)
            break;
        d64_game_tick(lvl, &idle, NULL);
    }

    /* 3. Proximity Bomb stays armed-delayed while arm_ticks > 0, detonates once arm_ticks == 0 near robot. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->sec_weapon = D64_SEC_PROX;
    pl->sec_ammo[D64_SEC_PROX] = 2u;
    pl->sec_cd = 0u;
    pl->vel = (d64_vec3){ 0, 0, 0 };
    d64_game_tick(lvl, &r_pad, NULL);
    {
        int prox_idx = -1;
        d64_vec3 bomb_pos = pl->pos;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_PROX) {
                prox_idx = (int)i;
                bomb_pos = mut->shots[i].pos;
                break;
            }
        }
        if (prox_idx >= 0) {
            d64_robot_t *tgt = &mut->robots[0];
            d64_vec3 near_pos = {
                bomb_pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(8)),
                bomb_pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(8)),
                bomb_pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(8))
            };
            memset(tgt, 0, sizeof(*tgt));
            tgt->active = 1u;
            tgt->ent_type = D64_ENT_ROBOT;
            tgt->seg = pl->seg;
            tgt->hp = 200;
            tgt->max_hp = 200;
            tgt->radius = 6u;
            tgt->fire_cd = 200u;
            tgt->pos = near_pos;
            tgt->fwd = pl->orient.f;

            for (t = 0u; t < 30u; ++t) {
                tgt->pos = near_pos;
                tgt->vel = (d64_vec3){ 0, 0, 0 };
                tgt->fire_cd = 200u;
                d64_game_tick(lvl, &idle, NULL);
            }
            prox_delay_ok = (mut->shots[prox_idx].active == 1u && mut->shots[prox_idx].arm_ticks > 0u);

            for (t = 0u; t < 35u && mut->shots[prox_idx].active; ++t) {
                tgt->pos = near_pos;
                tgt->vel = (d64_vec3){ 0, 0, 0 };
                tgt->fire_cd = 200u;
                d64_game_tick(lvl, &idle, NULL);
            }
            prox_det_ok = (!mut->shots[prox_idx].active && tgt->hp < 200);
        }
    }

    /* 4. Spreadfire alternates spread_phase H/V cleanly. */
    memset(mut->shots, 0, sizeof(mut->shots));
    mut->robots[0].active = 0u;
    pl->primary_mask |= (uint8_t)(1u << D64_WP_SPREADFIRE);
    pl->weapon = D64_WP_SPREADFIRE;
    pl->fire_cd = 0u;
    pl->energy = 200;
    pl->spread_phase = 0u;
    {
        uint8_t p0 = pl->spread_phase;
        d64_game_tick(lvl, &z_pad, NULL);
        uint8_t p1 = pl->spread_phase;
        pl->fire_cd = 0u;
        d64_game_tick(lvl, &z_pad, NULL);
        uint8_t p2 = pl->spread_phase;
        spread_ok = (p0 == 0u && p1 == 1u && p2 == 0u);
    }

    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    int ok = (fusion_dmg > (is_d2 ? 45 : 90) && fusion_dmg <= (is_d2 ? 60 : 120)) &&
             overload_ok && (max_smart_plasma >= 4u) &&
             prox_delay_ok && prox_det_ok && spread_ok;
    log_printf("selftest-pass3: %s (fusion_dmg=%d overload=%d smart_plasma=%u prox_delay=%d prox_det=%d spread_hv=%d)\n",
               ok ? "PASS" : "FAIL", (int)fusion_dmg, overload_ok, max_smart_plasma,
               prox_delay_ok, prox_det_ok, spread_ok);
    return ok;
}

/* Deterministic Pass B check: 3D exploding robot debris & dropped powerup scatter/bounce. */
static int verify_passb_debris_and_drops(const d64_level_view_t *lvl)
{
    unsigned debris_count = 0u;
    int debris_moved = 0, debris_rot = 0, drop_vel_ok = 0, drop_moved = 0;
    int d_idx = -1, it_idx = -1;
    d64_vec3 d_pos0 = { 0, 0, 0 }, d_fwd0 = { 0, 0, 0 }, it_pos0 = { 0, 0, 0 };
    d64_pad_t idle, z_pad;
    uint32_t t;
    unsigned i;

    memset(&idle, 0, sizeof(idle));
    memset(&z_pad, 0, sizeof(z_pad));
    z_pad.buttons = D64_BTN_Z;

    d64_game_start(lvl, 1u, 1u, 0u);
    d64_game_state_t *mut = d64_game_state_mut();
    d64_ship_t *pl = &mut->players[0];

    for (uint16_t r = 0u; r < mut->nrobots; ++r)
        mut->robots[r].active = 0u;
    for (uint16_t k = 0u; k < mut->nitems; ++k)
        mut->items[k].active = 0u;
    mut->nitems = 0u;
    if (mut->nrobots == 0u)
        mut->nrobots = 1u;

    pl->invuln_ticks = 600u;
    pl->energy = 200;
    pl->weapon = D64_WP_LASER;
    pl->fire_cd = 0u;
    pl->vel = (d64_vec3){ 0, 0, 0 };

    {
        d64_robot_t *tgt = &mut->robots[0];
        memset(tgt, 0, sizeof(*tgt));
        tgt->active         = 1u;
        tgt->type           = 0u;
        tgt->ent_type       = D64_ENT_ROBOT;
        tgt->seg            = pl->seg;
        tgt->hp             = 5;
        tgt->max_hp         = 5;
        tgt->radius         = 8u;
        tgt->fire_cd        = 200u;
        tgt->contains_type  = D64_ENT_POWERUP;
        tgt->contains_id    = 2u; /* Shield Boost */
        tgt->contains_count = 1u;
        tgt->contains_prob  = 16u; /* guaranteed drop */
        tgt->pos = (d64_vec3){
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(12)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(12)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(12))
        };
        tgt->fwd = (d64_vec3){ -pl->orient.f.x, -pl->orient.f.y, -pl->orient.f.z };
    }

    d64_game_tick(lvl, &z_pad, NULL);
    for (t = 0u; t < 15u && mut->robots[0].active; ++t)
        d64_game_tick(lvl, &idle, NULL);

    if (!mut->robots[0].active) {
        for (i = 0u; i < D64_MAX_DEBRIS; ++i) {
            if (mut->debris[i].active) {
                if (d_idx < 0) {
                    d_idx  = (int)i;
                    d_pos0 = mut->debris[i].pos;
                    d_fwd0 = mut->debris[i].orient.f;
                }
                debris_count++;
            }
        }
        for (uint16_t k = 0u; k < mut->nitems; ++k) {
            if (mut->items[k].active) {
                it_idx  = (int)k;
                it_pos0 = mut->items[k].pos;
                drop_vel_ok = (mut->items[k].vel.x != 0 || mut->items[k].vel.y != 0 || mut->items[k].vel.z != 0);
                break;
            }
        }

        /* Keep player out of pickup range while debris & powerup move/bounce over 10 ticks. */
        pl->alive = 0u;
        pl->respawn_ticks = 200u;
        for (t = 0u; t < 10u; ++t)
            d64_game_tick(lvl, &idle, NULL);

        if (d_idx >= 0) {
            const d64_debris_t *db = &mut->debris[d_idx];
            debris_moved = (db->pos.x != d_pos0.x || db->pos.y != d_pos0.y || db->pos.z != d_pos0.z);
            debris_rot   = (db->orient.f.x != d_fwd0.x || db->orient.f.y != d_fwd0.y || db->orient.f.z != d_fwd0.z);
        }
        if (it_idx >= 0) {
            const d64_item_t *it = &mut->items[it_idx];
            drop_moved = it->active && (it->seg < lvl->hdr->nsegs) &&
                         (it->pos.x != it_pos0.x || it->pos.y != it_pos0.y || it->pos.z != it_pos0.z);
        }
    }

    int ok = (debris_count >= 1u) && debris_moved && debris_rot && drop_vel_ok && drop_moved;
    log_printf("selftest-passb: %s (debris=%u moved=%d rot=%d drop_vel=%d drop_moved=%d)\n",
               ok ? "PASS" : "FAIL", debris_count, debris_moved, debris_rot, drop_vel_ok, drop_moved);
    return ok;
}

/* Verify DMSH(38) & DSPR(37) counts, Fusion dual-bolt piercing through 2 robots,
 * non-splash Laser wall impact spark (D64_SPR_SPARK_1), and shootable Proximity Bomb. */
static int verify_weapons_and_fx(const d64_level_view_t *lvl)
{
    const d64_mesh_bank_t *mb = d64_res_meshes();
    const d64_sprite_bank_t *sb = d64_res_sprites();
    uint16_t dmsh_cnt = (mb && mb->loaded && mb->hdr) ? mb->hdr->count : 0u;
    uint16_t dspr_cnt = (sb && sb->loaded && sb->hdr) ? sb->hdr->count : 0u;
    unsigned fus_bolts = 0u;
    int pierce_ok = 0, spark_ok = 0, prox_shoot_ok = 0;
    d64_pad_t idle, z_pad, r_pad;
    uint32_t t;
    unsigned i;

    memset(&idle, 0, sizeof(idle));
    memset(&z_pad, 0, sizeof(z_pad));
    memset(&r_pad, 0, sizeof(r_pad));
    z_pad.buttons = D64_BTN_Z;
    r_pad.buttons = D64_BTN_R;

    d64_game_start(lvl, 1u, 1u, 0u);
    d64_game_state_t *mut = d64_game_state_mut();
    d64_ship_t *pl = &mut->players[0];

    for (uint16_t r = 0u; r < mut->nrobots; ++r)
        mut->robots[r].active = 0u;
    if (mut->nrobots < 2u)
        mut->nrobots = 2u;

    /* 1. Fusion dual wingtip bolts + piercing through 2 lined-up robots in one volley. */
    pl->invuln_ticks = 600u;
    pl->energy = 200;
    pl->primary_mask |= (uint8_t)(1u << D64_WP_FUSION);
    pl->weapon = D64_WP_FUSION;
    pl->fire_cd = 0u;
    pl->fusion_charge = 0u;
    pl->vel = (d64_vec3){ 0, 0, 0 };
    {
        d64_vec3 p0 = {
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(9)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(9)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(9))
        };
        d64_vec3 p1 = {
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(18)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(18)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(18))
        };
        d64_vec3 ship_pos0 = pl->pos;
        d64_mat3 ship_rot0 = pl->orient;
        for (int k = 0; k < 2; ++k) {
            d64_robot_t *rb = &mut->robots[k];
            memset(rb, 0, sizeof(*rb));
            rb->active   = 1u;
            rb->ent_type = D64_ENT_ROBOT;
            rb->seg      = pl->seg;
            rb->hp       = 400;
            rb->max_hp   = 400;
            rb->radius   = 6u;
            rb->fire_cd  = 200u;
            rb->pos      = (k == 0) ? p0 : p1;
            rb->fwd      = (d64_vec3){ -pl->orient.f.x, -pl->orient.f.y, -pl->orient.f.z };
        }
        for (t = 0u; t < 10u; ++t) {
            pl->pos = ship_pos0; pl->orient = ship_rot0; pl->vel = (d64_vec3){ 0, 0, 0 };
            mut->robots[0].pos = p0; mut->robots[0].vel = (d64_vec3){ 0, 0, 0 }; mut->robots[0].fire_cd = 200u;
            mut->robots[1].pos = p1; mut->robots[1].vel = (d64_vec3){ 0, 0, 0 }; mut->robots[1].fire_cd = 200u;
            d64_game_tick(lvl, &z_pad, NULL);
        }
        pl->pos = ship_pos0; pl->orient = ship_rot0; pl->vel = (d64_vec3){ 0, 0, 0 };
        mut->robots[0].pos = p0; mut->robots[0].vel = (d64_vec3){ 0, 0, 0 };
        mut->robots[1].pos = p1; mut->robots[1].vel = (d64_vec3){ 0, 0, 0 };
        d64_game_tick(lvl, &idle, NULL);

        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_FUSION &&
                mut->shots[i].wp_id == 14u && mut->shots[i].persistent == 1u)
                fus_bolts++;
        }
        for (t = 0u; t < 15u; ++t) {
            mut->robots[0].pos = p0; mut->robots[0].vel = (d64_vec3){ 0, 0, 0 }; mut->robots[0].fire_cd = 200u;
            mut->robots[1].pos = p1; mut->robots[1].vel = (d64_vec3){ 0, 0, 0 }; mut->robots[1].fire_cd = 200u;
            d64_game_tick(lvl, &idle, NULL);
            if (mut->robots[0].hp < 400 && mut->robots[1].hp < 400) {
                pierce_ok = 1;
                break;
            }
        }
    }

    /* 2. Laser wall impact spawns non-splash translucent D64_SPR_SPARK_1 FX. */
    memset(mut->shots, 0, sizeof(mut->shots));
    memset(mut->fx, 0, sizeof(mut->fx));
    mut->robots[0].active = 0u;
    mut->robots[1].active = 0u;
    pl->seg = lvl->hdr->spawn_seg;
    pl->pos = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->weapon = D64_WP_LASER;
    pl->laser_level = 1u;
    pl->fire_cd = 0u;
    pl->energy = 200;
    {
        const d64_seg_t *s = &lvl->segs[pl->seg];
        if (s->coll_count > 0u) {
            const d64_coll_tri_t *ct = &lvl->coll[s->coll_first];
            d64_vec3 wpt = {
                D64_I2F((int32_t)(ct->v0[0] + ct->v1[0] + ct->v2[0]) / 3),
                D64_I2F((int32_t)(ct->v0[1] + ct->v1[1] + ct->v2[1]) / 3),
                D64_I2F((int32_t)(ct->v0[2] + ct->v1[2] + ct->v2[2]) / 3)
            };
            d64_vec3 aim = { wpt.x - pl->pos.x, wpt.y - pl->pos.y, wpt.z - pl->pos.z };
            if (aim.x != 0 || aim.y != 0 || aim.z != 0)
                d64_mat3_from_fwd(&pl->orient, aim);
        }
    }
    d64_game_tick(lvl, &z_pad, NULL);
    for (t = 0u; t < 25u && !spark_ok; ++t) {
        d64_game_tick(lvl, &idle, NULL);
        for (i = 0u; i < D64_MAX_FX; ++i) {
            if (mut->fx[i].active && mut->fx[i].spr_slot == D64_SPR_SPARK_1 &&
                (mut->fx[i].flags & D64_FX_TRANSLUCENT) != 0u) {
                spark_ok = 1;
                break;
            }
        }
    }

    /* 3. Shooting an active Proximity Bomb detonates it! */
    memset(mut->shots, 0, sizeof(mut->shots));
    memset(mut->fx, 0, sizeof(mut->fx));
    pl->seg      = lvl->hdr->spawn_seg;
    pl->pos      = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
    pl->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
    pl->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
    d64_mat3_orthonormalize(&pl->orient);
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->sec_weapon = D64_SEC_PROX;
    pl->sec_ammo[D64_SEC_PROX] = 2u;
    pl->sec_cd = 0u;
    pl->weapon = D64_WP_LASER;
    pl->fire_cd = 0u;
    pl->energy = 200;
    d64_game_tick(lvl, &r_pad, NULL);
    {
        int prox_idx = -1;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_PROX) {
                prox_idx = (int)i;
                break;
            }
        }
        if (prox_idx >= 0) {
            int saw_big_fx = 0;
            d64_vec3 bpos = {
                pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(12)),
                pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(12)),
                pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(12))
            };
            if (!d64_los_clear(lvl, mut, pl->seg, pl->pos, pl->seg, bpos)) {
                const d64_seg_t *sp = &lvl->segs[pl->seg];
                pl->pos = (d64_vec3){
                    D64_I2F(sp->sphere_center[0]) - d64_fix_mul(pl->orient.f.x, D64_I2F(4)),
                    D64_I2F(sp->sphere_center[1]) - d64_fix_mul(pl->orient.f.y, D64_I2F(4)),
                    D64_I2F(sp->sphere_center[2]) - d64_fix_mul(pl->orient.f.z, D64_I2F(4))
                };
                bpos = (d64_vec3){
                    D64_I2F(sp->sphere_center[0]) + d64_fix_mul(pl->orient.f.x, D64_I2F(4)),
                    D64_I2F(sp->sphere_center[1]) + d64_fix_mul(pl->orient.f.y, D64_I2F(4)),
                    D64_I2F(sp->sphere_center[2]) + d64_fix_mul(pl->orient.f.z, D64_I2F(4))
                };
            }
            mut->shots[prox_idx].pos = bpos;
            mut->shots[prox_idx].seg = pl->seg;
            mut->shots[prox_idx].vel = (d64_vec3){ 0, 0, 0 };
            mut->shots[prox_idx].arm_ticks = 40u;
            d64_game_tick(lvl, &z_pad, NULL);
            for (t = 0u; t < 15u; ++t) {
                d64_game_tick(lvl, &idle, NULL);
                for (i = 0u; i < D64_MAX_FX; ++i) {
                    if (mut->fx[i].active && mut->fx[i].spr_slot == D64_SPR_EXP_BIG)
                        saw_big_fx = 1;
                }
                if (!mut->shots[prox_idx].active && saw_big_fx) {
                    prox_shoot_ok = 1;
                    break;
                }
            }
        }
    }

    int ok = (dmsh_cnt >= D64_MESH_COUNT && dmsh_cnt <= D64_MESH_MAX) &&
             (dspr_cnt == D64_SPR_COUNT) &&
             (fus_bolts == 2u) && pierce_ok && spark_ok && prox_shoot_ok;
    log_printf("selftest-weapons: %s (dmsh=%u dspr=%u fus_bolts=%u pierce=%d spark=%d prox_shoot=%d)\n",
               ok ? "PASS" : "FAIL", (unsigned)dmsh_cnt, (unsigned)dspr_cnt,
               fus_bolts, pierce_ok, spark_ok, prox_shoot_ok);
    return ok;
}

/* Verify destructible wall displays/monitors & Trainee starting Concussion missiles (7). */
static int verify_panels_and_difficulty(const d64_level_view_t *lvl)
{
    int is_d1 = (d64_res_manifest()->flags & D64_GAME_FLAG_D1) != 0u;
    int trainee_conc_ok = 0;
    int panel_ok = 0;
    unsigned still_guards = 0u;
    uint32_t broken_mask = 0u;

    d64_game_start(lvl, 0u, 1u, 0u); /* Trainee (diff=0) */
    d64_game_state_t *mut = d64_game_state_mut();
    trainee_conc_ok = (mut->players[0].sec_ammo[D64_SEC_CONCUSSION] == 7u);

    for (uint16_t r = 0u; r < mut->nrobots; ++r) {
        if (mut->robots[r].still_guard)
            still_guards++;
        mut->robots[r].active = 0u;
    }

    if (!is_d1) {
        panel_ok = 1;
    } else if (lvl->hdr->npanels > 0u && lvl->panels) {
        const d64_panel_t *pn = &lvl->panels[0];
        d64_ship_t *pl = &mut->players[0];
        d64_pad_t z_pad, idle;
        memset(&z_pad, 0, sizeof(z_pad));
        memset(&idle, 0, sizeof(idle));
        z_pad.buttons = D64_BTN_Z;

        if (pn->seg < lvl->hdr->nsegs) {
            const d64_seg_t *s = &lvl->segs[pn->seg];
            d64_vec3 ctr = {
                D64_I2F(s->sphere_center[0]),
                D64_I2F(s->sphere_center[1]),
                D64_I2F(s->sphere_center[2])
            };
            d64_vec3 target = {
                D64_I2F(pn->center[0]),
                D64_I2F(pn->center[1]),
                D64_I2F(pn->center[2])
            };
            d64_vec3 aim = { target.x - ctr.x, target.y - ctr.y, target.z - ctr.z };
            pl->seg = pn->seg;
            pl->pos = ctr;
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->invuln_ticks = 600u;
            pl->energy = 200;
            pl->weapon = D64_WP_LASER;
            pl->fire_cd = 0u;
            if (aim.x != 0 || aim.y != 0 || aim.z != 0)
                d64_mat3_from_fwd(&pl->orient, aim);
            d64_game_tick(lvl, &z_pad, NULL);
            for (uint32_t t = 0u; t < 20u && !d64_panel_is_broken(mut, 0u); ++t)
                d64_game_tick(lvl, &idle, NULL);
            broken_mask = mut->panel_broken[0];
            panel_ok = d64_panel_is_broken(mut, 0u);
        }
    }

    int ok = trainee_conc_ok && panel_ok;
    log_printf("selftest-panels: %s (npanels=%u broken_mask=%08lx trainee_conc=%u still_guards=%u)\n",
               ok ? "PASS" : "FAIL", (unsigned)lvl->hdr->npanels,
               (unsigned long)broken_mask, (unsigned)mut->players[0].sec_ammo[D64_SEC_CONCUSSION],
               still_guards);
    return ok;
}

/* Verify 32 KiB SRAM detection, double-buffered Pilot Roster progression & CRC32 power-loss
 * failover, options persistence, and compact mid-level delta save/load round-trip. */
static int verify_save_and_roster(const d64_level_view_t *lvl)
{
    static uint8_t s_corrupt[16] __attribute__((aligned(16)));
    int sram_ok = 0, roster_ok = 0, failover_ok = 0, rt_ok = 0;
    uint32_t slot_bytes = 0u;
    const d64_pilot_t *p;

    /* 1. Confirm 32 KiB SRAM ready. */
    sram_ok = (d64_save_available() == 1);

    /* 2. Create pilot "VIPER" in slot 1, record Level 0 clear -> verify unlocks & bests. */
    g_d64_opts.music_on     = 1u;
    g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
    g_d64_opts.sfx_on       = 1u;
    g_d64_opts.invert_pitch = 0u;
    (void)d64_save_delete_pilot(1u);
    d64_save_sync_options(0u);
    (void)d64_save_create_or_rename_pilot(1u, "VIPER");

    d64_game_start(lvl, 1u, 1u, 0u);
    (void)d64_save_record_level_clear(0u, 12500u, 15u, 2u, 1800u,
                                      &d64_game_state()->players[0], 7u);
    p = d64_save_active_pilot();
    roster_ok = (p != NULL &&
                 strcmp(p->name, "VIPER") == 0 &&
                 p->unlocked_mask == 0x03u &&
                 p->cleared_mask == 0x01u &&
                 p->best_score_x100[0] == 125u &&
                 p->best_time_sec[0] == 60u);

    /* 3. Toggle invert_pitch=1 & music_source=MIDI, sync, corrupt newest ping-pong copy CRC32 -> verify failover. */
    g_d64_opts.invert_pitch = 1u;
    g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
    d64_save_sync_options(0u);
    {
        uint32_t newest_off = d64_save_last_roster_offset();
        if (sys_save_read(s_corrupt, newest_off + D64_SAVE_ROSTER_SIZE - 4u, 4u) == 0) {
            s_corrupt[3] ^= 0xffu;
            (void)sys_save_write(s_corrupt, newest_off + D64_SAVE_ROSTER_SIZE - 4u, 4u);
        }
    }
    d64_save_init();
    p = d64_save_active_pilot();
    int recovered = (p != NULL &&
                     strcmp(p->name, "VIPER") == 0 &&
                     p->unlocked_mask == 0x03u &&
                     g_d64_opts.invert_pitch == 0u &&
                     g_d64_opts.music_source == D64_MUSIC_SRC_AUTO);

    /* 4. Restore clean "VIPER" + invert_pitch=1 + music_source=MIDI -> reload via d64_save_init() -> verify bit-for-bit. */
    g_d64_opts.invert_pitch = 1u;
    g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
    d64_save_sync_options(0u);
    d64_save_init();
    p = d64_save_active_pilot();
    int persisted = (p != NULL &&
                     strcmp(p->name, "VIPER") == 0 &&
                     p->unlocked_mask == 0x03u &&
                     g_d64_opts.invert_pitch == 1u &&
                     g_d64_opts.music_source == D64_MUSIC_SRC_MIDI);
    failover_ok = recovered && persisted;

    /* 5. Mid-level save/load round-trip on Level 1. */
    d64_game_start(lvl, 1u, 1u, 0u);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        d64_vec3 exp_pos;
        uint16_t orig_bots = 0u, orig_items = 0u;
        int had_door0 = (mut->ndoors > 0u);
        int had_bot0  = (mut->nrobots > 0u && mut->robots[0].active);
        int had_bot1  = (mut->nrobots > 1u && mut->robots[1].active);
        int had_item0 = (mut->nitems > 0u && mut->items[0].active);

        for (uint16_t r = 0u; r < mut->nrobots; ++r)
            if (mut->robots[r].active) orig_bots++;
        for (uint16_t it = 0u; it < mut->nitems; ++it)
            if (mut->items[it].active) orig_items++;

        mut->players[0].pos.x += D64_I2F(3);
        mut->players[0].pos.y -= D64_I2F(1);
        exp_pos = mut->players[0].pos;
        mut->players[0].shields      = 73;
        mut->players[0].energy       = 142;
        mut->players[0].keys         = D64_KEY_BLUE;
        mut->players[0].primary_mask = (uint8_t)((1u << D64_WP_LASER) | (1u << D64_WP_PLASMA));
        mut->players[0].weapon       = D64_WP_PLASMA;
        mut->players[0].score        = 9876u;
        d64_panel_set_broken(mut, 0u);
        mut->trig_disabled[3]        = 1u;
        if (had_door0) {
            mut->doors[0].state     = 2u;
            mut->doors[0].open_frac = 30u;
        }
        if (had_bot0)
            mut->robots[0].hp = 7;
        if (had_bot1)
            mut->robots[1].active = 0u;
        if (had_item0)
            mut->items[0].active = 0u;

        int wr = d64_save_write_slot(0u, lvl, mut);
        const d64_save_slot_info_t *si = d64_save_slot_info(0u);
        slot_bytes = (wr == 0 && si && si->valid) ? (uint32_t)si->payload_bytes : 0u;

        d64_game_start(lvl, 1u, 1u, 0u);
        int rd = d64_save_load_slot(0u, lvl);

        if (wr == 0 && rd == 0 && slot_bytes > 64u && slot_bytes <= D64_SAVE_SLOT_SIZE - 4u) {
            const d64_game_state_t *gs = d64_game_state();
            uint16_t got_bots = 0u, got_items = 0u;
            for (uint16_t r = 0u; r < gs->nrobots; ++r)
                if (gs->robots[r].active) got_bots++;
            for (uint16_t it = 0u; it < gs->nitems; ++it)
                if (gs->items[it].active) got_items++;

            int door_ok = !had_door0 || (gs->doors[0].state == 2u && gs->doors[0].open_frac == 30u);
            int bot_ok  = (!had_bot0 || (gs->nrobots > 0u && gs->robots[0].hp == 7)) &&
                          (!had_bot1 || got_bots == orig_bots - 1u);
            int item_ok = !had_item0 || got_items == orig_items - 1u;

            rt_ok = (gs->players[0].pos.x == exp_pos.x &&
                     gs->players[0].pos.y == exp_pos.y &&
                     gs->players[0].pos.z == exp_pos.z &&
                     gs->players[0].shields == 73 &&
                     gs->players[0].energy == 142 &&
                     gs->players[0].keys == D64_KEY_BLUE &&
                     gs->players[0].primary_mask == (uint8_t)((1u << D64_WP_LASER) | (1u << D64_WP_PLASMA)) &&
                     gs->players[0].weapon == D64_WP_PLASMA &&
                     gs->players[0].score == 9876u &&
                     d64_panel_is_broken(gs, 0u) &&
                     gs->trig_disabled[3] == 1u &&
                     door_ok && bot_ok && item_ok);
        }
    }

    /* 6. Reset options & active pilot back to clean defaults for subsequent selftest runs. */
    g_d64_opts.music_on     = 1u;
    g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
    g_d64_opts.sfx_on       = 1u;
    g_d64_opts.invert_pitch = 0u;
    (void)d64_save_select_pilot(0u);
    d64_save_sync_options(0u);

    int ok = sram_ok && roster_ok && failover_ok && rt_ok;
    log_printf("selftest-save: %s (sram=%d roster=%d failover=%d slot_bytes=%lu roundtrip=%d)\n",
               ok ? "PASS" : "FAIL", sram_ok, roster_ok, failover_ok,
               (unsigned long)slot_bytes, rt_ok);
    return ok;
}

/* Deterministic portal visibility check: close-proximity doorway (0.5u, 0.0u, oblique 2.0u)
 * and multi-portal aperture expansion re-queueing. */
static int vis_has_seg(const d64_vis_set_t *v, uint16_t seg)
{
    for (uint16_t i = 0u; i < v->count; ++i) {
        if (v->list[i].seg == seg)
            return 1;
    }
    return 0;
}

static int verify_portal_close_vis(const d64_level_view_t *lvl)
{
    int close_05_ok = 0, plane_00_ok = 0, oblique_20_ok = 0, multi_ok = 0;
    uint16_t seg_a = 0xffffu, seg_b = 0xffffu;
    const d64_portal_t *open_pt = NULL;
    d64_gpu_viewport_t vp = { 0, 0, 320, 240 };
    d64_vis_set_t vis;

    d64_game_start(lvl, 1u, 1u, 0u);
    const d64_game_state_t *gs = d64_game_state();

    /* Locate an open portal starting from spawn_seg (or any valid segment). */
    for (uint32_t pass = 0u; pass < 2u && !open_pt; ++pass) {
        uint16_t start = (pass == 0u && lvl->hdr->spawn_seg < lvl->hdr->nsegs) ? lvl->hdr->spawn_seg : 0u;
        uint16_t end   = (pass == 0u && lvl->hdr->spawn_seg < lvl->hdr->nsegs) ? (uint16_t)(start + 1u) : lvl->hdr->nsegs;
        for (uint16_t s = start; s < end && !open_pt; ++s) {
            const d64_seg_t *seg = &lvl->segs[s];
            for (uint16_t i = 0u; i < seg->portal_count; ++i) {
                const d64_portal_t *pt = &lvl->portals[seg->portal_first + i];
                if (pt->neighbor_seg < lvl->hdr->nsegs &&
                    pt->neighbor_seg != s &&
                    !d64_door_blocks_vis(gs, pt->door_idx)) {
                    seg_a = s;
                    seg_b = pt->neighbor_seg;
                    open_pt = pt;
                    break;
                }
            }
        }
    }

    if (open_pt) {
        d64_ship_t cam;
        d64_vec3 ctr = {
            D64_I2F((int32_t)(open_pt->verts[0][0] + open_pt->verts[1][0] +
                              open_pt->verts[2][0] + open_pt->verts[3][0]) / 4),
            D64_I2F((int32_t)(open_pt->verts[0][1] + open_pt->verts[1][1] +
                              open_pt->verts[2][1] + open_pt->verts[3][1]) / 4),
            D64_I2F((int32_t)(open_pt->verts[0][2] + open_pt->verts[1][2] +
                              open_pt->verts[2][2] + open_pt->verts[3][2]) / 4)
        };
        d64_vec3 n_in = {
            (d64_fix)open_pt->plane_n[0] << 2,
            (d64_fix)open_pt->plane_n[1] << 2,
            (d64_fix)open_pt->plane_n[2] << 2
        };
        d64_vec3 fwd = { -n_in.x, -n_in.y, -n_in.z };

        memset(&cam, 0, sizeof(cam));
        cam.seg = seg_a;

        /* 1. Directly in front of portal at 0.5 u (inside old 1.0 u cull zone). */
        cam.pos.x = ctr.x + (n_in.x >> 1);
        cam.pos.y = ctr.y + (n_in.y >> 1);
        cam.pos.z = ctr.z + (n_in.z >> 1);
        d64_mat3_from_fwd(&cam.orient, fwd);
        d64_portal_walk(lvl, gs, &cam, &vp, &vis);
        close_05_ok = vis_has_seg(&vis, seg_a) && vis_has_seg(&vis, seg_b);

        /* 2. Right on the doorway plane (0.0 u). */
        cam.pos = ctr;
        d64_mat3_from_fwd(&cam.orient, fwd);
        d64_portal_walk(lvl, gs, &cam, &vp, &vis);
        plane_00_ok = vis_has_seg(&vis, seg_a) && vis_has_seg(&vis, seg_b);

        /* 3. Oblique pitch/yaw/roll at 2.0 u in front of doorway. */
        cam.pos.x = ctr.x + (n_in.x << 1);
        cam.pos.y = ctr.y + (n_in.y << 1);
        cam.pos.z = ctr.z + (n_in.z << 1);
        d64_mat3_from_fwd(&cam.orient, fwd);
        d64_mat3_rotate_local(&cam.orient, 4096, 5461, 2048);
        d64_portal_walk(lvl, gs, &cam, &vp, &vis);
        oblique_20_ok = vis_has_seg(&vis, seg_a) && vis_has_seg(&vis, seg_b);
    }

    /* 4. Multi-portal aperture expansion: S0 -> S1 (narrow left sliver) -> S2 -> S3 (right-of-center)
     *    and S0 -> S4 (wide central door) -> S2. S3 is only reachable when S2 re-queues on expansion. */
    {
        d64_lvl_hdr_t mh;
        d64_seg_t msegs[5];
        d64_portal_t mpts[5];
        d64_level_view_t mlvl;
        d64_ship_t mcam;

        memset(&mh, 0, sizeof(mh));
        memset(msegs, 0, sizeof(msegs));
        memset(mpts, 0, sizeof(mpts));
        memset(&mlvl, 0, sizeof(mlvl));
        memset(&mcam, 0, sizeof(mcam));

        mh.nsegs = 5u;
        mh.nportals = 5u;
        msegs[0].portal_first = 0u; msegs[0].portal_count = 2u; /* -> 1 (narrow), -> 4 (wide) */
        msegs[1].portal_first = 2u; msegs[1].portal_count = 1u; /* -> 2 */
        msegs[2].portal_first = 4u; msegs[2].portal_count = 1u; /* -> 3 (disjoint from narrow) */
        msegs[3].portal_first = 0u; msegs[3].portal_count = 0u;
        msegs[4].portal_first = 3u; msegs[4].portal_count = 1u; /* -> 2 */

        /* Portal 0: S0 -> S1 narrow left sliver (x in [-6,-5], z=10 -> sx ~ [29,58]). */
        mpts[0].neighbor_seg = 1u; mpts[0].door_idx = 0xffu;
        mpts[0].verts[0][0] = -6; mpts[0].verts[0][1] = -5; mpts[0].verts[0][2] = 10;
        mpts[0].verts[1][0] = -5; mpts[0].verts[1][1] = -5; mpts[0].verts[1][2] = 10;
        mpts[0].verts[2][0] = -5; mpts[0].verts[2][1] =  5; mpts[0].verts[2][2] = 10;
        mpts[0].verts[3][0] = -6; mpts[0].verts[3][1] =  5; mpts[0].verts[3][2] = 10;

        /* Portal 1: S0 -> S4 wide central door (x in [-5,6], z=10 -> sx ~ [50,291]). */
        mpts[1].neighbor_seg = 4u; mpts[1].door_idx = 0xffu;
        mpts[1].verts[0][0] = -5; mpts[1].verts[0][1] = -6; mpts[1].verts[0][2] = 10;
        mpts[1].verts[1][0] =  6; mpts[1].verts[1][1] = -6; mpts[1].verts[1][2] = 10;
        mpts[1].verts[2][0] =  6; mpts[1].verts[2][1] =  6; mpts[1].verts[2][2] = 10;
        mpts[1].verts[3][0] = -5; mpts[1].verts[3][1] =  6; mpts[1].verts[3][2] = 10;

        /* Portal 2: S1 -> S2 wide opening at z=20. */
        mpts[2].neighbor_seg = 2u; mpts[2].door_idx = 0xffu;
        mpts[2].verts[0][0] = -12; mpts[2].verts[0][1] = -12; mpts[2].verts[0][2] = 20;
        mpts[2].verts[1][0] =  12; mpts[2].verts[1][1] = -12; mpts[2].verts[1][2] = 20;
        mpts[2].verts[2][0] =  12; mpts[2].verts[2][1] =  12; mpts[2].verts[2][2] = 20;
        mpts[2].verts[3][0] = -12; mpts[2].verts[3][1] =  12; mpts[2].verts[3][2] = 20;

        /* Portal 3: S4 -> S2 wide opening at z=20. */
        mpts[3] = mpts[2];

        /* Portal 4: S2 -> S3 right-of-center doorway (x in [2,5], z=30 -> sx ~ [170,199]). */
        mpts[4].neighbor_seg = 3u; mpts[4].door_idx = 0xffu;
        mpts[4].verts[0][0] = 2; mpts[4].verts[0][1] = -4; mpts[4].verts[0][2] = 30;
        mpts[4].verts[1][0] = 5; mpts[4].verts[1][1] = -4; mpts[4].verts[1][2] = 30;
        mpts[4].verts[2][0] = 5; mpts[4].verts[2][1] =  4; mpts[4].verts[2][2] = 30;
        mpts[4].verts[3][0] = 2; mpts[4].verts[3][1] =  4; mpts[4].verts[3][2] = 30;

        mlvl.loaded = 1;
        mlvl.hdr = &mh;
        mlvl.segs = msegs;
        mlvl.portals = mpts;

        mcam.seg = 0u;
        d64_mat3_identity(&mcam.orient);
        d64_portal_walk(&mlvl, NULL, &mcam, &vp, &vis);
        multi_ok = vis_has_seg(&vis, 0u) && vis_has_seg(&vis, 2u) && vis_has_seg(&vis, 3u);
    }

    /* 5. Aspect-preserving splitscreen & viewport focal invariant:
     *    fx * vp.w * full_h == fy * vp.h * full_w (exact 1:1 physical aspect ratio). */
    int focal_ok = 0;
    {
        d64_gpu_viewport_t vp_1p    = { 0, 0, 320, 240 };
        d64_gpu_viewport_t vp_2p    = { 0, 0, 320, 120 };
        d64_gpu_viewport_t vp_2p_hi = { 0, 0, 640, 200 };
        d64_gpu_viewport_t vp_4p    = { 0, 0, 320, 200 };
        d64_gpu_viewport_t vp_brf   = { 196, 62, 108, 108 };
        d64_fix fx, fy;
        int ok1, ok2, ok2h, ok4, okb;

        d64_compute_view_focal(&vp_1p, 320, 240, &fx, &fy);
        ok1 = (fx == 213 * D64_FIX_ONE && fy == 213 * D64_FIX_ONE);

        d64_compute_view_focal(&vp_2p, 320, 240, &fx, &fy);
        ok2 = (fx == 160 * D64_FIX_ONE && fy == 320 * D64_FIX_ONE &&
               (int64_t)fx * vp_2p.w * 240 == (int64_t)fy * vp_2p.h * 320);

        d64_compute_view_focal(&vp_2p_hi, 640, 400, &fx, &fy);
        ok2h = (fx == 160 * D64_FIX_ONE && fy == 320 * D64_FIX_ONE &&
                (int64_t)fx * vp_2p_hi.w * 400 == (int64_t)fy * vp_2p_hi.h * 640);

        d64_compute_view_focal(&vp_4p, 640, 400, &fx, &fy);
        ok4 = (fx == 213 * D64_FIX_ONE && fy == 213 * D64_FIX_ONE);

        d64_compute_view_focal(&vp_brf, 320, 240, &fx, &fy);
        okb = (fy == 213 * D64_FIX_ONE &&
               (int64_t)fx * vp_brf.w * 240 == (int64_t)fy * vp_brf.h * 320);

        focal_ok = ok1 && ok2 && ok2h && ok4 && okb;
    }

    int ok = close_05_ok && plane_00_ok && oblique_20_ok && multi_ok && focal_ok;
    log_printf("selftest-portal: %s (seg=%u->%u d05=%d d00=%d obl20=%d multi_expand=%d focal=%d)\n",
               ok ? "PASS" : "FAIL", (unsigned)seg_a, (unsigned)seg_b,
               close_05_ok, plane_00_ok, oblique_20_ok, multi_ok, focal_ok);
    return ok;
}

/* Verify authentic Red/Gold key mapping, 6-DOF robot orientation (fwd + up),
 * and AIB_STILL guard orientation preservation when alerted without LOS. */
static int verify_flare_and_joints(const d64_level_view_t *lvl)
{
    const d64_mesh_bank_t *mb = d64_res_meshes();
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    const d64_manifest_hdr_t *mf = d64_res_manifest();
    int rigs_ok = 1, flare_ok = 1, anim_ok = 1;
    unsigned nonzero_j = 0u, rig_meshes = 0u;

    if (rb && rb->loaded && rb->hdr && rb->joints) {
        for (uint32_t j = 0u; j < rb->hdr->njoints; ++j) {
            if (rb->joints[j].p || rb->joints[j].b || rb->joints[j].h)
                nonzero_j++;
        }
    }
    if (mb && mb->loaded && mb->hdr) {
        for (uint32_t i = 0u; i < mb->hdr->count; ++i) {
            if (mb->entries[i].rig_idx != 0xffu && mb->rigs && mb->entries[i].rig_idx < mb->hdr->nrigs)
                rig_meshes++;
        }
    }
    if (mf && mf->level_count > 10u && (mf->flags & (D64_GAME_FLAG_D1 | D64_GAME_FLAG_D2))) {
        if (nonzero_j == 0u || rig_meshes == 0u)
            rigs_ok = 0;
    }

    /* Verify flare point-light render path (full brightness + 30-tick fade) and robot anim FSM. */
    d64_game_start(lvl, 1u, 1u, 0u);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        d64_ship_t *p0 = &mut->players[0];
        d64_render_stats_t st_f;
        uint32_t i_hi = 224u + ((mut->tick * 17u) & 31u);
        uint32_t i_lo = (i_hi * 10u) / 30u;
        int w_hi = ((72 - 16) * (int)i_hi) >> 8;
        int w_lo = ((72 - 16) * (int)i_lo) >> 8;
        if (!(i_hi > i_lo && w_hi > w_lo && ((w_hi * 150) >> 6) > 0))
            flare_ok = 0;

        /* Place active stuck flare ahead of camera and render full + fading frames. */
        memset(&mut->shots[0], 0, sizeof(mut->shots[0]));
        mut->shots[0].active = 1u;
        mut->shots[0].kind   = D64_SHOT_FLARE;
        mut->shots[0].wp_id  = 9u;
        mut->shots[0].stuck  = 1u;
        mut->shots[0].ttl    = 120u;
        mut->shots[0].seg    = p0->seg;
        mut->shots[0].pos.x  = p0->pos.x + d64_fix_mul(p0->orient.f.x, D64_I2F(16));
        mut->shots[0].pos.y  = p0->pos.y + d64_fix_mul(p0->orient.f.y, D64_I2F(16));
        mut->shots[0].pos.z  = p0->pos.z + d64_fix_mul(p0->orient.f.z, D64_I2F(16));
        d64_render_frame_1p(lvl, mut, &st_f);
        if (st_f.gpu.triangles < 4u)
            flare_ok = 0;
        mut->shots[0].ttl = 10u;
        d64_render_frame_1p(lvl, mut, &st_f);
        mut->shots[0].active = 0u;

        /* Exercise robot articulated joint animation transitions (melee swing + damage flinch). */
        if (mut->nrobots > 0u) {
            d64_robot_t *r = &mut->robots[0];
            int saw_swing = 0, saw_flinch = 0;
            if (r->anim_state != D64_AS_REST || r->anim_t != 255u)
                anim_ok = 0;
            r->ent_type    = D64_ENT_ROBOT;
            r->active      = 1u;
            r->hp          = 100;
            r->attack_type = 1u;
            r->still_guard = 0u;
            r->awareness   = 2u;
            r->aware_decay = 300u;
            r->seg         = p0->seg;
            r->pos.x       = p0->pos.x + d64_fix_mul(p0->orient.f.x, D64_I2F(22));
            r->pos.y       = p0->pos.y + d64_fix_mul(p0->orient.f.y, D64_I2F(22));
            r->pos.z       = p0->pos.z + d64_fix_mul(p0->orient.f.z, D64_I2F(22));
            for (unsigned t = 0u; t < 16u; ++t) {
                d64_game_tick(lvl, NULL, NULL);
                if (r->anim_state == D64_AS_FIRE || r->anim_state == D64_AS_RECOIL)
                    saw_swing = 1;
            }
            d64_render_frame_1p(lvl, mut, &st_f);
            /* Hit robot with a player laser right on its nose to trigger AS_FLINCH. */
            memset(&mut->shots[1], 0, sizeof(mut->shots[1]));
            mut->shots[1].active = 1u;
            mut->shots[1].owner  = 0u;
            mut->shots[1].kind   = D64_SHOT_LASER;
            mut->shots[1].damage = 10;
            mut->shots[1].ttl    = 20u;
            mut->shots[1].seg    = r->seg;
            mut->shots[1].pos    = r->pos;
            mut->shots[1].vel    = (d64_vec3){ 0, 0, D64_I2F(10) };
            d64_game_tick(lvl, NULL, NULL);
            if (r->anim_state == D64_AS_FLINCH)
                saw_flinch = 1;
            d64_render_frame_1p(lvl, mut, &st_f);
            if (!saw_swing || !saw_flinch)
                anim_ok = 0;
        }
    }

    int ok = rigs_ok && flare_ok && anim_ok;
    log_printf("selftest-flare-joints: %s (rigs=%u nz_joints=%u flare=%d anim=%d)\n",
               ok ? "PASS" : "FAIL", rig_meshes, nonzero_j, flare_ok, anim_ok);
    return ok;
}

static int verify_keys_and_robot_orient(const d64_level_view_t *lvl)
{
    uint32_t mflags = d64_res_manifest()->flags;
    int is_d1 = (mflags & D64_GAME_FLAG_D1) != 0u;
    int is_d2 = (mflags & D64_GAME_FLAG_D2) != 0u;
    int red_key_ok = 0, door_key_ok = 0, gold_key_ok = 0;
    int spawn_orient_ok = 0, mat_up_ok = 0, guard_hold_ok = 0;
    d64_pad_t idle;
    memset(&idle, 0, sizeof(idle));

    /* 1. Key ID & locked-door verification. */
    d64_game_start(lvl, 1u, 1u, 0u);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        d64_ship_t *pl = &mut->players[0];
        int key_idx = -1;
        unsigned key_doors = 0u;
        int all_key_doors_red = 1;

        for (uint16_t r = 0u; r < mut->nrobots; ++r)
            mut->robots[r].active = 0u;
        pl->invuln_ticks = 600u;

        for (uint16_t i = 0u; i < mut->nitems; ++i) {
            if (mut->items[i].active && mut->items[i].ent_type == D64_ENT_POWERUP &&
                (mut->items[i].id == 4u || mut->items[i].id == 5u || mut->items[i].id == 6u)) {
                key_idx = (int)i;
                break;
            }
        }
        for (uint16_t d = 0u; d < mut->ndoors; ++d) {
            uint8_t kbits = mut->doors[d].key_flags & (D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED);
            if (kbits != 0u) {
                key_doors++;
                if (kbits != D64_KEY_RED)
                    all_key_doors_red = 0;
            }
        }
        door_key_ok = is_d1 ? (key_doors > 0u && all_key_doors_red)
                            : (is_d2 ? (key_doors > 0u) : 1);

        /* Test key pickup (Level 1 real key on D1/D2, or synthetic id==5 in synth mode). */
        if (is_d1) {
            if (key_idx >= 0 && mut->items[key_idx].id == 5u) {
                for (uint16_t i = 0u; i < mut->nitems; ++i)
                    if ((int)i != key_idx) mut->items[i].active = 0u;
                pl->seg = mut->items[key_idx].seg;
                pl->pos = mut->items[key_idx].pos;
                pl->vel = (d64_vec3){ 0, 0, 0 };
                pl->keys = 0u;
                d64_game_tick(lvl, &idle, NULL);
                red_key_ok = (pl->keys == D64_KEY_RED);
            }
        } else if (is_d2 && key_idx >= 0) {
            uint8_t kid = mut->items[key_idx].id;
            uint8_t want_bit = (kid == 4u) ? D64_KEY_BLUE : ((kid == 5u) ? D64_KEY_RED : D64_KEY_GOLD);
            for (uint16_t i = 0u; i < mut->nitems; ++i)
                if ((int)i != key_idx) mut->items[i].active = 0u;
            pl->seg = mut->items[key_idx].seg;
            pl->pos = mut->items[key_idx].pos;
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->keys = 0u;
            d64_game_tick(lvl, &idle, NULL);
            red_key_ok = (pl->keys == want_bit);
        } else {
            for (uint16_t i = 0u; i < mut->nitems; ++i)
                mut->items[i].active = 0u;
            if (mut->nitems == 0u) mut->nitems = 1u;
            mut->items[0].active   = 1u;
            mut->items[0].ent_type = D64_ENT_POWERUP;
            mut->items[0].id       = 5u;
            mut->items[0].seg      = pl->seg;
            mut->items[0].pos      = pl->pos;
            mut->items[0].vel      = (d64_vec3){ 0, 0, 0 };
            pl->keys = 0u;
            d64_game_tick(lvl, &idle, NULL);
            red_key_ok = (pl->keys == D64_KEY_RED);
        }

        /* Synthetic Gold Key pickup test (id == 6 grants D64_KEY_GOLD). */
        for (uint16_t i = 0u; i < mut->nitems; ++i)
            mut->items[i].active = 0u;
        if (mut->nitems == 0u) mut->nitems = 1u;
        mut->items[0].active   = 1u;
        mut->items[0].ent_type = D64_ENT_POWERUP;
        mut->items[0].id       = 6u;
        mut->items[0].seg      = pl->seg;
        mut->items[0].pos      = pl->pos;
        mut->items[0].vel      = (d64_vec3){ 0, 0, 0 };
        pl->keys = 0u;
        d64_game_tick(lvl, &idle, NULL);
        gold_key_ok = (pl->keys == D64_KEY_GOLD);
    }

    /* 2. Spawned robot 6-DOF orientation, tilted/inverted d64_mat3_from_fwd_up, & guard facing. */
    d64_game_start(lvl, 1u, 1u, 0u);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        int all_match = (mut->nrobots > 0u);
        int guard_idx = -1;

        for (uint16_t i = 0u; i < mut->nrobots && i < lvl->hdr->nrobots; ++i) {
            const d64_entity_spawn_t *e = &lvl->robots[i];
            d64_vec3 efwd = { (d64_fix)e->fwd[0] << 2, (d64_fix)e->fwd[1] << 2, (d64_fix)e->fwd[2] << 2 };
            d64_vec3 eup  = { (d64_fix)e->up[0] << 2,  (d64_fix)e->up[1] << 2,  (d64_fix)e->up[2] << 2 };
            d64_mat3 em;
            if (eup.x == 0 && eup.y == 0 && eup.z == 0)
                eup = (d64_vec3){ 0, D64_FIX_ONE, 0 };
            d64_mat3_from_fwd_up(&em, efwd, eup);
            if (d64_vec3_dot(mut->robots[i].fwd, em.f) <= 62259 ||
                d64_vec3_dot(mut->robots[i].up, em.u) <= 62259) {
                all_match = 0;
            }
            if (guard_idx < 0 && mut->robots[i].active &&
                mut->robots[i].ent_type == D64_ENT_ROBOT && mut->robots[i].still_guard) {
                guard_idx = (int)i;
            }
        }
        spawn_orient_ok = all_match;

        /* Verify d64_mat3_from_fwd_up preserves inverted & tilted up vectors (> 0.95). */
        {
            d64_vec3 f0   = { 0, 0, D64_FIX_ONE };
            d64_vec3 u_inv  = { 0, -D64_FIX_ONE, 0 };
            d64_vec3 u_tilt = d64_vec3_norm((d64_vec3){ D64_FIX_ONE, -D64_FIX_ONE, 0 });
            d64_mat3 m_inv, m_tilt;
            d64_mat3_from_fwd_up(&m_inv, f0, u_inv);
            d64_mat3_from_fwd_up(&m_tilt, f0, u_tilt);
            mat_up_ok = (d64_vec3_dot(m_inv.u, u_inv) > 62259) &&
                        (d64_vec3_dot(m_tilt.u, u_tilt) > 62259);
        }

        /* Verify AIB_STILL guard alerted without LOS holds its starting fwd unchanged. */
        if (guard_idx < 0 && !is_d1 && mut->nrobots > 0u) {
            guard_idx = 0;
            mut->robots[0].still_guard = 1u;
        }
        if (guard_idx >= 0) {
            d64_robot_t *g = &mut->robots[guard_idx];
            d64_vec3 orig_fwd = g->fwd;
            uint16_t target_seg = lvl->hdr->spawn_seg;
            if (g->seg < lvl->hdr->nsegs && lvl->segs[g->seg].portal_count > 0u) {
                const d64_portal_t *pt = &lvl->portals[lvl->segs[g->seg].portal_first];
                if (pt->neighbor_seg < lvl->hdr->nsegs)
                    target_seg = pt->neighbor_seg;
            }
            for (uint16_t r = 0u; r < mut->nrobots; ++r)
                if ((int)r != guard_idx) mut->robots[r].active = 0u;
            mut->players[0].cloak_ticks = 300u; /* guarantees no visual LOS */
            g->awareness     = 1u;
            g->aware_decay   = 300u;
            g->last_seen_seg = target_seg;
            g->path_cd       = 0u;
            for (uint32_t t = 0u; t < 10u; ++t)
                d64_game_tick(lvl, &idle, NULL);
            guard_hold_ok = (g->fwd.x == orig_fwd.x &&
                             g->fwd.y == orig_fwd.y &&
                             g->fwd.z == orig_fwd.z);
        }
    }

    int ok = red_key_ok && door_key_ok && gold_key_ok && spawn_orient_ok && mat_up_ok && guard_hold_ok;
    log_printf("selftest-keys-orient: %s (red_key=%d door_red=%d gold_key=%d spawn_orient=%d mat_up=%d guard_hold=%d)\n",
               ok ? "PASS" : "FAIL", red_key_ok, door_key_ok, gold_key_ok,
               spawn_orient_ok, mat_up_ok, guard_hold_ok);
    return ok;
}

/* Self-contained deterministic SD WAV decoder selftest (in-memory reader):
 * verifies RIFF chunk skipping, 16-bit stereo PCM + 4-bit stereo MS IMA-ADPCM,
 * Q16.16 22050->11025 Hz resampling, seamless looping, stereo separation, and volume scaling. */
typedef struct {
    const uint8_t *data;
    uint32_t size;
    uint32_t pos;
} mem_wav_reader_t;

static int mem_wav_read(void *user, void *dst, uint32_t bytes)
{
    mem_wav_reader_t *m = (mem_wav_reader_t *)user;
    uint32_t avail;
    if (!m || !dst)
        return -1;
    if (m->pos >= m->size)
        return 0;
    avail = m->size - m->pos;
    if (bytes > avail)
        bytes = avail;
    memcpy(dst, m->data + m->pos, bytes);
    m->pos += bytes;
    return (int)bytes;
}

static int mem_wav_seek(void *user, uint32_t offset)
{
    mem_wav_reader_t *m = (mem_wav_reader_t *)user;
    if (!m || offset > m->size)
        return -1;
    m->pos = offset;
    return 0;
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static int verify_sd_wav(void)
{
    uint8_t wav_img[512];
    uint8_t stream_buf[512];
    int16_t pcm_out[64 * 2];
    d64_sd_wav_t wav;
    mem_wav_reader_t mr;
    d64_sd_reader_t rdr;
    int pcm_l_peak = 0, pcm_r_peak = 0, pcm_stereo_diff = 0, pcm_loop_ok = 0, mute_ok = 1;
    int ima_l_peak = 0, ima_r_peak = 0, ima_stereo_diff = 0, ima_loop_ok = 0;

    rdr.user = &mr;
    rdr.read = mem_wav_read;
    rdr.seek = mem_wav_seek;

    /* 1. Synthesized 22050 Hz 16-bit stereo PCM WAV with JUNK + fact chunks (64 frames = 256 B). */
    {
        uint32_t pos = 0u;
        memset(wav_img, 0, sizeof(wav_img));
        memcpy(wav_img + pos, "RIFF", 4u); pos += 4u;
        pos += 4u; /* riff_size patched below */
        memcpy(wav_img + pos, "WAVE", 4u); pos += 4u;

        /* JUNK chunk (4 B payload) to verify unknown-chunk skipping. */
        memcpy(wav_img + pos, "JUNK", 4u); pos += 4u;
        put_le32(wav_img + pos, 4u); pos += 4u;
        pos += 4u;

        /* fmt  chunk (16 B): PCM, 2ch, 22050 Hz, 16-bit LE. */
        memcpy(wav_img + pos, "fmt ", 4u); pos += 4u;
        put_le32(wav_img + pos, 16u); pos += 4u;
        put_le16(wav_img + pos + 0u, (uint16_t)D64_WAV_FMT_PCM);
        put_le16(wav_img + pos + 2u, 2u);
        put_le32(wav_img + pos + 4u, 22050u);
        put_le32(wav_img + pos + 8u, 22050u * 4u);
        put_le16(wav_img + pos + 12u, 4u);
        put_le16(wav_img + pos + 14u, 16u);
        pos += 16u;

        /* fact chunk (4 B) to verify chunk skipping before data. */
        memcpy(wav_img + pos, "fact", 4u); pos += 4u;
        put_le32(wav_img + pos, 4u); pos += 4u;
        put_le32(wav_img + pos, 64u); pos += 4u;

        /* data chunk: 64 stereo frames (256 B). */
        memcpy(wav_img + pos, "data", 4u); pos += 4u;
        put_le32(wav_img + pos, 64u * 4u); pos += 4u;
        for (uint32_t i = 0u; i < 64u; ++i) {
            int16_t sl = ((i & 8u) == 0u) ? 14000 : -14000;
            int16_t sr = (((i + 4u) & 8u) == 0u) ? -9000 : 9000;
            put_le16(wav_img + pos, (uint16_t)sl); pos += 2u;
            put_le16(wav_img + pos, (uint16_t)sr); pos += 2u;
        }
        put_le32(wav_img + 4u, pos - 8u);

        mr.data = wav_img;
        mr.size = pos;
        mr.pos  = 0u;
        if (d64_sd_wav_open(&wav, &rdr, stream_buf, sizeof(stream_buf), 11025u, 1) == 0) {
            /* Decode 3 chunks x 64 frames = 192 output frames = 384 input frames (6 full loops!). */
            for (int c = 0; c < 3; ++c) {
                uint32_t got = d64_sd_wav_decode(&wav, pcm_out, 64u, 200u);
                if (got == 64u) {
                    int chunk_peak = 0;
                    for (uint32_t i = 0u; i < 64u; ++i) {
                        int al = pcm_out[i * 2u + 0u] < 0 ? -pcm_out[i * 2u + 0u] : pcm_out[i * 2u + 0u];
                        int ar = pcm_out[i * 2u + 1u] < 0 ? -pcm_out[i * 2u + 1u] : pcm_out[i * 2u + 1u];
                        if (al > pcm_l_peak) pcm_l_peak = al;
                        if (ar > pcm_r_peak) pcm_r_peak = ar;
                        if (al > chunk_peak) chunk_peak = al;
                        if (pcm_out[i * 2u + 0u] != pcm_out[i * 2u + 1u]) pcm_stereo_diff = 1;
                    }
                    if (c == 2 && chunk_peak > 0)
                        pcm_loop_ok = 1;
                }
            }
            /* Verify vol=0 produces exact silence. */
            if (d64_sd_wav_decode(&wav, pcm_out, 64u, 0u) == 64u) {
                for (uint32_t i = 0u; i < 64u * 2u; ++i) {
                    if (pcm_out[i] != 0)
                        mute_ok = 0;
                }
            } else {
                mute_ok = 0;
            }
            d64_sd_wav_close(&wav);
        }
    }

    /* 2. Synthesized 22050 Hz 4-bit stereo MS IMA-ADPCM WAV (1 block = 256 B = 249 stereo samples). */
    {
        uint32_t pos = 0u;
        const uint16_t blk_align = 256u;
        memset(wav_img, 0, sizeof(wav_img));
        memcpy(wav_img + pos, "RIFF", 4u); pos += 4u;
        pos += 4u;
        memcpy(wav_img + pos, "WAVE", 4u); pos += 4u;

        /* fmt  chunk (20 B): MS IMA-ADPCM (0x0011), 2ch, 22050 Hz, 4-bit, block_align=256. */
        memcpy(wav_img + pos, "fmt ", 4u); pos += 4u;
        put_le32(wav_img + pos, 20u); pos += 4u;
        put_le16(wav_img + pos + 0u, (uint16_t)D64_WAV_FMT_IMA_ADPCM);
        put_le16(wav_img + pos + 2u, 2u);
        put_le32(wav_img + pos + 4u, 22050u);
        put_le32(wav_img + pos + 8u, 22670u);
        put_le16(wav_img + pos + 12u, blk_align);
        put_le16(wav_img + pos + 14u, 4u);
        put_le16(wav_img + pos + 16u, 2u);
        put_le16(wav_img + pos + 18u, 249u);
        pos += 20u;

        /* data chunk: 1 MS IMA-ADPCM stereo block (256 B). */
        memcpy(wav_img + pos, "data", 4u); pos += 4u;
        put_le32(wav_img + pos, blk_align); pos += 4u;
        /* Left channel 4-byte block header: pred=+6000, step_idx=35. */
        put_le16(wav_img + pos + 0u, (uint16_t)(int16_t)6000);
        wav_img[pos + 2u] = 35u;
        wav_img[pos + 3u] = 0u;
        /* Right channel 4-byte block header: pred=-5000, step_idx=30. */
        put_le16(wav_img + pos + 4u, (uint16_t)(int16_t)(-5000));
        wav_img[pos + 6u] = 30u;
        wav_img[pos + 7u] = 0u;
        /* 31 interleaved 8-byte chunks: 4 B Left nibbles, 4 B Right nibbles. */
        for (uint32_t c = 0u; c < 31u; ++c) {
            uint8_t *ch = wav_img + pos + 8u + c * 8u;
            uint8_t lpat = (c & 1u) ? 0xbbu : 0x33u; /* alternating -/+ steps */
            uint8_t rpat = (c & 1u) ? 0x22u : 0xaau; /* opposite phase on Right */
            ch[0] = lpat; ch[1] = lpat; ch[2] = lpat; ch[3] = lpat;
            ch[4] = rpat; ch[5] = rpat; ch[6] = rpat; ch[7] = rpat;
        }
        pos += blk_align;
        put_le32(wav_img + 4u, pos - 8u);

        mr.data = wav_img;
        mr.size = pos;
        mr.pos  = 0u;
        if (d64_sd_wav_open(&wav, &rdr, stream_buf, sizeof(stream_buf), 11025u, 1) == 0) {
            /* Decode 5 chunks x 64 frames = 320 output frames = 640 input frames (>2.5 loops!). */
            for (int c = 0; c < 5; ++c) {
                uint32_t got = d64_sd_wav_decode(&wav, pcm_out, 64u, 220u);
                if (got == 64u) {
                    int chunk_peak = 0;
                    for (uint32_t i = 0u; i < 64u; ++i) {
                        int al = pcm_out[i * 2u + 0u] < 0 ? -pcm_out[i * 2u + 0u] : pcm_out[i * 2u + 0u];
                        int ar = pcm_out[i * 2u + 1u] < 0 ? -pcm_out[i * 2u + 1u] : pcm_out[i * 2u + 1u];
                        if (al > ima_l_peak) ima_l_peak = al;
                        if (ar > ima_r_peak) ima_r_peak = ar;
                        if (al > chunk_peak) chunk_peak = al;
                        if (pcm_out[i * 2u + 0u] != pcm_out[i * 2u + 1u]) ima_stereo_diff = 1;
                    }
                    if (c == 4 && chunk_peak > 0)
                        ima_loop_ok = 1;
                }
            }
            d64_sd_wav_close(&wav);
        }
    }

    /* 3. Verify D64_MUSIC_SRC_MIDI forces GM MIDI and suppresses SD streaming cleanly. */
    int midi_override_ok = 0;
    {
        d64_options_t saved_opts = g_d64_opts;
        g_d64_opts.music_on     = 1u;
        g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
        d64_music_apply_options();
        (void)d64_music_play("DESCENT", 1, 1);
        midi_override_ok = (d64_music_sd_active() == 0);
        g_d64_opts = saved_opts;
        d64_music_apply_options();
    }

    int ok = (pcm_l_peak > 0 && pcm_r_peak > 0 && pcm_stereo_diff && pcm_loop_ok && mute_ok &&
              ima_l_peak > 0 && ima_r_peak > 0 && ima_stereo_diff && ima_loop_ok && midi_override_ok);
    log_printf("selftest-sd-wav: %s (pcm_l=%d pcm_r=%d pcm_loop=%d ima_l=%d ima_r=%d ima_loop=%d mute=%d midi_ovr=%d)\n",
               ok ? "PASS" : "FAIL", pcm_l_peak, pcm_r_peak, pcm_loop_ok,
               ima_l_peak, ima_r_peak, ima_loop_ok, mute_ok, midi_override_ok);
    return ok;
}

/* Verify secret level metadata, loadability of all cooked secret levels, and
 * D64_TRIG_SECRET_EXIT runtime trigger behavior (immediate on D2, post-reactor on D1). */
static int verify_secret_levels(void)
{
    const d64_manifest_hdr_t *mf = d64_res_manifest();
    uint32_t main_cnt = mf->main_level_count ? (uint32_t)mf->main_level_count : mf->level_count;
    uint32_t sec_cnt = (uint32_t)mf->secret_count;
    uint32_t loaded_ok = 0u;
    int meta_ok = (main_cnt + sec_cnt == mf->level_count);
    int trig_ok = 0;

    for (uint32_t s = 0u; s < sec_cnt; ++s) {
        uint32_t li = main_cnt + s;
        if (li < mf->level_count && d64_res_load_level(li) == 0 &&
            d64_res_level() != NULL && d64_res_level()->hdr->nsegs >= 16u) {
            loaded_ok++;
        }
    }

    if (d64_res_load_level(0u) == 0) {
        const d64_level_view_t *lvl = d64_res_level();
        d64_game_start(lvl, 1u, 1u, 0u);
        d64_game_state_t *mut = d64_game_state_mut();
        d64_ship_t *pl = &mut->players[0];
        d64_pad_t idle;
        memset(&idle, 0, sizeof(idle));

        /* Attach a synthetic D64_TACT_SECRET_EXIT trigger to an open portal and fly across it. */
        {
            const d64_portal_t *open_pt = NULL;
            uint16_t src_seg = pl->seg;
            for (uint16_t s = 0u; s < lvl->hdr->nsegs && !open_pt; ++s) {
                uint16_t cand = (s == 0u && pl->seg < lvl->hdr->nsegs) ? pl->seg : s;
                const d64_seg_t *sg = &lvl->segs[cand];
                for (uint16_t pi = 0u; pi < sg->portal_count; ++pi) {
                    const d64_portal_t *pt = &lvl->portals[sg->portal_first + pi];
                    if (pt->neighbor_seg < lvl->hdr->nsegs && pt->neighbor_seg != cand &&
                        !d64_door_blocks(mut, pt->door_idx)) {
                        src_seg = cand;
                        open_pt = pt;
                        break;
                    }
                }
            }
            if (open_pt) {
                d64_level_view_t test_lvl = *lvl;
                d64_lvl_hdr_t test_hdr = *lvl->hdr;
                d64_trig_spawn_t test_tr;
                d64_vec3 ctr = {
                    D64_I2F((int32_t)(open_pt->verts[0][0] + open_pt->verts[1][0] +
                                      open_pt->verts[2][0] + open_pt->verts[3][0]) / 4),
                    D64_I2F((int32_t)(open_pt->verts[0][1] + open_pt->verts[1][1] +
                                      open_pt->verts[2][1] + open_pt->verts[3][1]) / 4),
                    D64_I2F((int32_t)(open_pt->verts[0][2] + open_pt->verts[1][2] +
                                      open_pt->verts[2][2] + open_pt->verts[3][2]) / 4)
                };
                d64_vec3 n_in = {
                    (d64_fix)open_pt->plane_n[0] << 2,
                    (d64_fix)open_pt->plane_n[1] << 2,
                    (d64_fix)open_pt->plane_n[2] << 2
                };
                memset(&test_tr, 0, sizeof(test_tr));
                test_tr.src_seg       = src_seg;
                test_tr.src_side      = open_pt->side;
                test_tr.action        = D64_TACT_SECRET_EXIT;
                test_tr.src_door_idx  = 0xffffu;
                test_tr.src_panel_idx = 0xffffu;
                test_tr.dest_mat      = 0xffffu;
                test_hdr.ntriggers    = 1u;
                test_lvl.hdr          = &test_hdr;
                test_lvl.triggers     = &test_tr;

                if ((mf->flags & D64_GAME_FLAG_D2) != 0u) {
                    mut->reactor_destroyed = 0u;
                    mut->has_reactor = 1u;
                } else {
                    mut->reactor_destroyed = 1u;
                    mut->countdown_ticks = 900u;
                }
                pl->seg = src_seg;
                pl->pos = (d64_vec3){
                    ctr.x + d64_fix_mul(n_in.x, D64_I2F(2)),
                    ctr.y + d64_fix_mul(n_in.y, D64_I2F(2)),
                    ctr.z + d64_fix_mul(n_in.z, D64_I2F(2))
                };
                pl->vel = (d64_vec3){
                    -d64_fix_mul(n_in.x, D64_I2F(55)),
                    -d64_fix_mul(n_in.y, D64_I2F(55)),
                    -d64_fix_mul(n_in.z, D64_I2F(55))
                };
                d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -n_in.x, -n_in.y, -n_in.z });
                for (uint32_t w = 0u; w < 15u && !mut->level_complete; ++w)
                    d64_game_tick(&test_lvl, &idle, NULL);
                trig_ok = (mut->secret_exit_taken == 1u && mut->level_complete == 1u);
            }
        }
    }

    int ok = meta_ok && (loaded_ok == sec_cnt) && trig_ok;
    log_printf("selftest-secrets: %s (main=%lu secrets=%lu loaded=%lu trig=%d)\n",
               ok ? "PASS" : "FAIL", (unsigned long)main_cnt,
               (unsigned long)sec_cnt, (unsigned long)loaded_ok, trig_ok);
    return ok;
}

/* Deterministic Descent 2 gameplay parity check (selftest-d2):
 * Phoenix wall bounce, Helix 5-bolt fan, Flash robot blinding, Afterburner speed & charge drain,
 * Guide-Bot friendliness & BFS target, Thief-Bot steal & drop-on-death, Forcefield switch disable. */
static int verify_d2_gameplay(const d64_level_view_t *lvl)
{
    int phoenix_ok = 0, helix_ok = 0, flash_ok = 0, ab_ok = 0;
    int guide_ok = 0, thief_ok = 0, ff_ok = 0;
    int spread_w12_ok = 0, fus_cap_ok = 0, esmart_w29_ok = 0, splash_los_ok = 0, quad_075_ok = 0;
    int trig_ok = 0, fly_ok = 0, omega_sw_ok = 0, ttl_det_ok = 0;
    d64_pad_t idle, z_pad, r_pad, a_pad, al_pad;
    uint32_t t;
    unsigned i;

    if (!(d64_res_manifest()->flags & D64_GAME_FLAG_D2))
        return 1; /* D1 / synth pack: skip D2-only suite */

    memset(&idle, 0, sizeof(idle));
    memset(&z_pad, 0, sizeof(z_pad));
    memset(&r_pad, 0, sizeof(r_pad));
    memset(&a_pad, 0, sizeof(a_pad));
    memset(&al_pad, 0, sizeof(al_pad));
    z_pad.buttons  = D64_BTN_Z;
    r_pad.buttons  = D64_BTN_R;
    a_pad.buttons  = D64_BTN_A;
    al_pad.buttons = (uint16_t)(D64_BTN_A | D64_BTN_L);

    d64_game_start(lvl, 1u, 1u, 0u);
    d64_game_state_t *mut = d64_game_state_mut();
    d64_ship_t *pl = &mut->players[0];

    for (uint16_t r = 0u; r < mut->nrobots; ++r)
        mut->robots[r].active = 0u;
    for (uint16_t it = 0u; it < mut->nitems; ++it)
        mut->items[it].active = 0u;
    mut->nitems = 0u;
    if (mut->nrobots < 2u)
        mut->nrobots = 2u;

    /* 1. Phoenix wall bounce: bounces_left decrements 2 -> 1 and velocity reflects off wall normal. */
    for (uint16_t d = 0u; d < mut->ndoors; ++d) {
        if (mut->doors[d].seg0 == pl->seg || mut->doors[d].seg1 == pl->seg) {
            mut->doors[d].state = 2u;
            mut->doors[d].open_frac = 30u;
        }
    }
    pl->invuln_ticks = 2400u;
    pl->energy = 200;
    pl->primary_mask |= (uint16_t)(1u << D64_WP_PHOENIX);
    pl->weapon = D64_WP_PHOENIX;
    pl->fire_cd = 0u;
    pl->vel = (d64_vec3){ 0, 0, 0 };
    {
        const d64_seg_t *s = &lvl->segs[pl->seg];
        d64_vec3 wall_n = { 0, 0, D64_FIX_ONE };
        pl->pos = (d64_vec3){
            D64_I2F(s->sphere_center[0]),
            D64_I2F(s->sphere_center[1]),
            D64_I2F(s->sphere_center[2])
        };
        if (s->coll_count > 0u) {
            const d64_coll_tri_t *best_ct = &lvl->coll[s->coll_first];
            int32_t best_dist = -1;
            for (uint16_t ci = 0u; ci < s->coll_count; ++ci) {
                const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + ci];
                int32_t dist_i = (int32_t)(((int64_t)ct->n[0] * s->sphere_center[0] +
                                            (int64_t)ct->n[1] * s->sphere_center[1] +
                                            (int64_t)ct->n[2] * s->sphere_center[2] - ct->d) >> 14);
                if (dist_i > best_dist) {
                    best_dist = dist_i;
                    best_ct = ct;
                }
            }
            wall_n = (d64_vec3){ (d64_fix)best_ct->n[0] << 2, (d64_fix)best_ct->n[1] << 2, (d64_fix)best_ct->n[2] << 2 };
            d64_vec3 aim = { -wall_n.x, -wall_n.y, -wall_n.z };
            if (aim.x != 0 || aim.y != 0 || aim.z != 0)
                d64_mat3_from_fwd(&pl->orient, aim);
        }
        d64_game_tick(lvl, &z_pad, NULL);
        int ph_idx = -1;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_PHOENIX) {
                ph_idx = (int)i;
                break;
            }
        }
        if (ph_idx >= 0) {
            for (t = 0u; t < 25u && mut->shots[ph_idx].active; ++t) {
                if (mut->shots[ph_idx].bounces_left < 2u) {
                    d64_fix dot_n = d64_vec3_dot(mut->shots[ph_idx].vel, wall_n);
                    if (dot_n > 0) {
                        phoenix_ok = 1;
                        break;
                    }
                }
                d64_game_tick(lvl, &idle, NULL);
            }
        }
    }

    /* 2. Helix 5-bolt fan spawn & phase rotation. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->seg      = lvl->hdr->spawn_seg;
    pl->pos      = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
    pl->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
    pl->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
    d64_mat3_orthonormalize(&pl->orient);
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->primary_mask |= (uint16_t)(1u << D64_WP_HELIX);
    pl->weapon = D64_WP_HELIX;
    pl->fire_cd = 0u;
    pl->energy = 200;
    pl->helix_phase = 0u;
    d64_game_tick(lvl, &z_pad, NULL);
    {
        unsigned hcnt = 0u;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_HELIX)
                hcnt++;
        }
        helix_ok = (hcnt == 5u && pl->helix_phase == 1u);
    }

    /* 3. Flash missile blinds nearby hostile robot (blind_ticks > 0). */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->seg      = lvl->hdr->spawn_seg;
    pl->pos      = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
    pl->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
    pl->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
    d64_mat3_orthonormalize(&pl->orient);
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->sec_weapon = D64_SEC_FLASH;
    pl->sec_ammo[D64_SEC_FLASH] = 2u;
    pl->sec_cd = 0u;
    {
        d64_robot_t *tgt = &mut->robots[0];
        memset(tgt, 0, sizeof(*tgt));
        tgt->active   = 1u;
        tgt->ent_type = D64_ENT_ROBOT;
        tgt->seg      = pl->seg;
        tgt->hp       = 200;
        tgt->max_hp   = 200;
        tgt->radius   = 8u;
        tgt->fire_cd  = 200u;
        tgt->pos = (d64_vec3){
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(12)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(12)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(12))
        };
        tgt->fwd = (d64_vec3){ -pl->orient.f.x, -pl->orient.f.y, -pl->orient.f.z };
        d64_game_tick(lvl, &r_pad, NULL);
        for (t = 0u; t < 20u; ++t) {
            if (tgt->blind_ticks > 0u) {
                flash_ok = 1;
                break;
            }
            d64_game_tick(lvl, &idle, NULL);
        }
        tgt->active = 0u;
    }

    /* 4. Afterburner speed boost & charge drain. */
    {
        d64_vec3 start_pos = {
            D64_I2F(lvl->segs[lvl->hdr->spawn_seg].sphere_center[0]),
            D64_I2F(lvl->segs[lvl->hdr->spawn_seg].sphere_center[1]),
            D64_I2F(lvl->segs[lvl->hdr->spawn_seg].sphere_center[2])
        };
        d64_fix spd_norm = 0, spd_ab = 0;
        pl->d2_flags |= D64_D2_AFTERBURNER;
        pl->afterburner_charge = 255u;
        pl->vel = (d64_vec3){ 0, 0, 0 };
        for (t = 0u; t < 12u; ++t) {
            pl->pos = start_pos;
            pl->seg = lvl->hdr->spawn_seg;
            d64_game_tick(lvl, &a_pad, NULL);
        }
        spd_norm = d64_vec3_len(pl->vel);

        pl->vel = (d64_vec3){ 0, 0, 0 };
        pl->afterburner_charge = 255u;
        for (t = 0u; t < 12u; ++t) {
            pl->pos = start_pos;
            pl->seg = lvl->hdr->spawn_seg;
            d64_game_tick(lvl, &al_pad, NULL);
        }
        spd_ab = d64_vec3_len(pl->vel);
        ab_ok = (spd_ab > spd_norm && pl->afterburner_charge < 255u);
        pl->vel = (d64_vec3){ 0, 0, 0 };
    }

    /* 5. Guide-Bot friendliness (immune to player shots) & BFS target toward uncollected key. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->seg = lvl->hdr->spawn_seg;
    pl->pos = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->keys = 0u;
    pl->weapon = D64_WP_LASER;
    pl->fire_cd = 0u;
    pl->energy = 200;
    {
        uint16_t key_seg = pl->seg;
        const d64_seg_t *sp = &lvl->segs[pl->seg];
        for (uint16_t pi = 0u; pi < sp->portal_count; ++pi) {
            uint16_t nb = lvl->portals[sp->portal_first + pi].neighbor_seg;
            if (nb < lvl->hdr->nsegs && nb != pl->seg) {
                key_seg = nb;
                break;
            }
        }
        mut->nitems = 1u;
        memset(&mut->items[0], 0, sizeof(mut->items[0]));
        mut->items[0].active   = 1u;
        mut->items[0].ent_type = D64_ENT_POWERUP;
        mut->items[0].id       = 4u; /* Blue Key */
        mut->items[0].seg      = key_seg;
        mut->items[0].pos      = (d64_vec3){
            D64_I2F(lvl->segs[key_seg].sphere_center[0]),
            D64_I2F(lvl->segs[key_seg].sphere_center[1]),
            D64_I2F(lvl->segs[key_seg].sphere_center[2])
        };

        d64_robot_t *gb = &mut->robots[0];
        memset(gb, 0, sizeof(*gb));
        gb->active         = 1u;
        gb->ent_type       = D64_ENT_ROBOT;
        gb->d2_flags       = D64_ROB_D2_COMPANION;
        gb->seg            = pl->seg;
        gb->hp             = 100;
        gb->max_hp         = 100;
        gb->radius         = 6u;
        gb->path_seg       = 0xffffu;
        gb->guide_goal_seg = 0xffffu;
        gb->pos = (d64_vec3){
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(10)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(10)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(10))
        };
        gb->fwd = pl->orient.f;

        d64_game_tick(lvl, &z_pad, NULL);
        for (t = 0u; t < 10u; ++t)
            d64_game_tick(lvl, &idle, NULL);
        guide_ok = (gb->active && gb->hp == 100 && gb->guide_goal_seg == key_seg &&
                    gb->path_seg != 0xffffu);
        gb->active = 0u;
        mut->items[0].active = 0u;
        mut->nitems = 0u;
    }

    /* 6. Thief-Bot steals owned Quad Lasers, flees, and drops it back on death. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->seg = lvl->hdr->spawn_seg;
    pl->pos = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->quad_lasers = 1u;
    pl->weapon = D64_WP_LASER;
    pl->laser_level = 4u;
    pl->fire_cd = 0u;
    pl->energy = 200;
    mut->thief_stolen_count = 0u;
    {
        d64_robot_t *tb = &mut->robots[0];
        int stole_ok = 0, drop_ok = 0;
        memset(tb, 0, sizeof(*tb));
        tb->active   = 1u;
        tb->ent_type = D64_ENT_ROBOT;
        tb->d2_flags = D64_ROB_D2_THIEF;
        tb->seg      = pl->seg;
        tb->hp       = 8;
        tb->max_hp   = 8;
        tb->radius   = 6u;
        tb->pos = (d64_vec3){
            pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(8)),
            pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(8)),
            pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(8))
        };
        tb->fwd = (d64_vec3){ -pl->orient.f.x, -pl->orient.f.y, -pl->orient.f.z };
        d64_game_tick(lvl, &idle, NULL);
        stole_ok = (pl->quad_lasers == 0u && mut->thief_stolen_count >= 1u && tb->thief_flee_ticks > 0u);

        /* Hold thief in front of ship and destroy it -> must drop Quad Lasers (id=12). */
        pl->fire_cd = 0u;
        for (t = 0u; t < 12u && tb->active; ++t) {
            tb->pos = (d64_vec3){
                pl->pos.x + d64_fix_mul(pl->orient.f.x, D64_I2F(12)),
                pl->pos.y + d64_fix_mul(pl->orient.f.y, D64_I2F(12)),
                pl->pos.z + d64_fix_mul(pl->orient.f.z, D64_I2F(12))
            };
            tb->seg = pl->seg;
            tb->vel = (d64_vec3){ 0, 0, 0 };
            d64_game_tick(lvl, &z_pad, NULL);
        }
        if (!tb->active && mut->thief_stolen_count == 0u) {
            for (uint16_t it = 0u; it < mut->nitems; ++it) {
                if (mut->items[it].active && mut->items[it].ent_type == D64_ENT_POWERUP &&
                    mut->items[it].id == 12u) {
                    drop_ok = 1;
                    break;
                }
            }
        }
        thief_ok = stole_ok && drop_ok;
    }

    /* 7. Forcefield energy-bolt bounce, OPEN_WALL disable (preserving FORCEFIELD flag), & CLOSE_WALL re-enable. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->weapon = D64_WP_LASER;
    pl->laser_level = 1u;
    pl->quad_lasers = 0u;
    pl->fire_cd = 0u;
    pl->energy = 200;
    {
        uint16_t ff_seg = 0xffffu;
        const d64_portal_t *ff_pt = NULL;
        for (uint16_t s = 0u; s < lvl->hdr->nsegs && !ff_pt; ++s) {
            const d64_seg_t *sg = &lvl->segs[s];
            if (sg->coll_count == 0u)
                continue;
            for (uint16_t pi = 0u; pi < sg->portal_count; ++pi) {
                const d64_portal_t *pt = &lvl->portals[sg->portal_first + pi];
                if (pt->door_idx < mut->ndoors) {
                    ff_seg = s;
                    ff_pt = pt;
                    break;
                }
            }
        }
        if (ff_pt) {
            uint8_t ff_idx = ff_pt->door_idx;
            d64_door_t saved_ff = mut->doors[ff_idx];
            d64_door_t *ff = &mut->doors[ff_idx];
            d64_vec3 ctr = {
                D64_I2F((int32_t)(ff_pt->verts[0][0] + ff_pt->verts[1][0] +
                                  ff_pt->verts[2][0] + ff_pt->verts[3][0]) / 4),
                D64_I2F((int32_t)(ff_pt->verts[0][1] + ff_pt->verts[1][1] +
                                  ff_pt->verts[2][1] + ff_pt->verts[3][1]) / 4),
                D64_I2F((int32_t)(ff_pt->verts[0][2] + ff_pt->verts[1][2] +
                                  ff_pt->verts[2][2] + ff_pt->verts[3][2]) / 4)
            };
            d64_vec3 n_in = {
                (d64_fix)ff_pt->plane_n[0] << 2,
                (d64_fix)ff_pt->plane_n[1] << 2,
                (d64_fix)ff_pt->plane_n[2] << 2
            };
            ff->wall_type = D64_WALL_CLOSED;
            ff->state     = 0u;
            ff->open_frac = 0u;
            ff->key_flags = D64_DOOR_FLAG_LOCKED;
            ff->d2_flags  = D64_DOOR_FLAG_FORCEFIELD;

            /* 7a. Shoot active forcefield with energy bolt -> reflects velocity & subtracts 15 ttl. */
            pl->seg = ff_seg;
            pl->pos = (d64_vec3){
                ctr.x + d64_fix_mul(n_in.x, D64_I2F(8)),
                ctr.y + d64_fix_mul(n_in.y, D64_I2F(8)),
                ctr.z + d64_fix_mul(n_in.z, D64_I2F(8))
            };
            pl->vel = (d64_vec3){ 0, 0, 0 };
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -n_in.x, -n_in.y, -n_in.z });
            d64_game_tick(lvl, &z_pad, NULL);
            int bounce_ok = 0;
            int shot_i = -1;
            uint16_t init_ttl = 0u;
            for (i = 0u; i < D64_MAX_SHOTS; ++i) {
                if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_LASER) {
                    shot_i = (int)i;
                    init_ttl = mut->shots[i].ttl;
                    break;
                }
            }
            if (shot_i >= 0) {
                for (t = 0u; t < 12u && mut->shots[shot_i].active; ++t) {
                    if (d64_vec3_dot(mut->shots[shot_i].vel, n_in) > 0 &&
                        mut->shots[shot_i].ttl + 12u < init_ttl) {
                        bounce_ok = 1;
                        break;
                    }
                    d64_game_tick(lvl, &idle, NULL);
                }
            }

            /* 7b. Shoot WALL_OVERLAY solid-wall OPEN_WALL switch -> disables forcefield (keeps FORCEFIELD bit),
             * then CLOSE_WALL switch -> re-enables forcefield! */
            memset(mut->shots, 0, sizeof(mut->shots));
            memset(mut->trig_disabled, 0, sizeof(mut->trig_disabled));
            memset(mut->panel_broken, 0, sizeof(mut->panel_broken));
            const d64_seg_t *sg = &lvl->segs[ff_seg];
            const d64_coll_tri_t *ct = &lvl->coll[sg->coll_first];
            uint8_t sw_side = (uint8_t)(ct->side_flags & 7u);
            d64_vec3 wn = { (d64_fix)ct->n[0] << 2, (d64_fix)ct->n[1] << 2, (d64_fix)ct->n[2] << 2 };

            d64_level_view_t t_lvl = *lvl;
            d64_lvl_hdr_t t_hdr = *lvl->hdr;
            d64_panel_t t_pan;
            d64_trig_spawn_t t_tr[2];
            memset(&t_pan, 0, sizeof(t_pan));
            memset(t_tr, 0, sizeof(t_tr));
            t_pan.seg = ff_seg;
            t_pan.side = sw_side;
            t_tr[0].src_seg       = ff_seg;
            t_tr[0].src_side      = sw_side;
            t_tr[0].action        = D64_TACT_OPEN_WALL;
            t_tr[0].flags         = D64_TFLAG_SHOOTABLE | D64_TFLAG_ONE_SHOT;
            t_tr[0].nlinks        = 1u;
            t_tr[0].src_door_idx  = 0xffffu;
            t_tr[0].src_panel_idx = 0u;
            t_tr[0].dest_mat      = 0xffffu;
            t_tr[0].targets[0]    = ff_idx;
            t_hdr.npanels   = 1u;
            t_hdr.ntriggers = 1u;
            t_lvl.hdr       = &t_hdr;
            t_lvl.panels    = &t_pan;
            t_lvl.triggers  = t_tr;

            pl->seg = ff_seg;
            pl->pos = (d64_vec3){ D64_I2F(sg->sphere_center[0]), D64_I2F(sg->sphere_center[1]), D64_I2F(sg->sphere_center[2]) };
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->fire_cd = 0u;
            pl->energy = 200;
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -wn.x, -wn.y, -wn.z });
            int was_blk = d64_door_blocks(mut, ff_idx);
            d64_game_tick(&t_lvl, &z_pad, NULL);
            for (t = 0u; t < 20u && d64_door_blocks(mut, ff_idx); ++t)
                d64_game_tick(&t_lvl, &idle, NULL);
            int open_ok = was_blk &&
                          (ff->wall_type == D64_WALL_OPEN) &&
                          (ff->state == 2u) &&
                          !d64_door_blocks(mut, ff_idx) &&
                          ((ff->d2_flags & D64_DOOR_FLAG_FORCEFIELD) != 0u) &&
                          d64_panel_is_broken(mut, 0u) &&
                          (mut->trig_disabled[0] == 1u);

            /* Re-close via CLOSE_WALL shootable switch */
            memset(mut->shots, 0, sizeof(mut->shots));
            mut->trig_disabled[0] = 0u;
            t_tr[0].action        = D64_TACT_CLOSE_WALL;
            t_tr[0].src_panel_idx = 0xffffu;
            pl->fire_cd = 0u;
            d64_game_tick(&t_lvl, &z_pad, NULL);
            for (t = 0u; t < 20u && !d64_door_blocks(mut, ff_idx); ++t)
                d64_game_tick(&t_lvl, &idle, NULL);
            int reclose_ok = (ff->wall_type == D64_WALL_CLOSED) &&
                             (ff->state == 0u) &&
                             d64_door_blocks(mut, ff_idx) &&
                             ((ff->d2_flags & D64_DOOR_FLAG_FORCEFIELD) != 0u);

            mut->doors[ff_idx] = saved_ff;
            ff_ok = bounce_ok && open_ok && reclose_ok;
        }
    }

    /* 8. D2 Spreadfire reads DWPN[12] (wp_id=12, dmg=9) instead of D1 W20. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->primary_mask |= (uint16_t)(1u << D64_WP_SPREADFIRE);
    pl->weapon = D64_WP_SPREADFIRE;
    pl->fire_cd = 0u;
    pl->energy = 200;
    d64_game_tick(lvl, &z_pad, NULL);
    for (i = 0u; i < D64_MAX_SHOTS; ++i) {
        if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_SPREAD) {
            if (mut->shots[i].wp_id == 12u && mut->shots[i].damage == 9)
                spread_w12_ok = 1;
            break;
        }
    }

    /* 9. Fusion 2.0x charge cap at 2.0s (chg=60 -> 60 dmg on D2 base 30). */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->primary_mask |= (uint16_t)(1u << D64_WP_FUSION);
    pl->weapon = D64_WP_FUSION;
    pl->fire_cd = 0u;
    pl->fusion_charge = 0u;
    for (t = 0u; t < 60u; ++t) {
        pl->energy = 200;
        d64_game_tick(lvl, &z_pad, NULL);
    }
    d64_game_tick(lvl, &idle, NULL);
    for (i = 0u; i < D64_MAX_SHOTS; ++i) {
        if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_FUSION) {
            if (mut->shots[i].damage == 60)
                fus_cap_ok = 1;
            break;
        }
    }

    /* 10. Enemy Smart Missile spawns W29 children (not player W19 dmg=35). */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->weapon = D64_WP_LASER;
    pl->fusion_charge = 0u;
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->invuln_ticks = 2400u;
    {
        const d64_weapon_bank_t *wb = d64_res_weapons();
        int16_t exp_w29 = (wb && wb->loaded && wb->hdr && 29u < wb->hdr->count && wb->defs[29].damage[1] > 0u)
                              ? (int16_t)wb->defs[29].damage[1] : 6;
        d64_shot_t *es = &mut->shots[0];
        memset(es, 0, sizeof(*es));
        es->active = 1u;
        es->owner  = 0xffu; /* SHOT_OWNER_ROBOT */
        es->kind   = D64_SHOT_SMART;
        es->wp_id  = 17u;
        es->seg    = pl->seg;
        es->pos    = pl->pos;
        es->vel    = (d64_vec3){ 0, 0, D64_I2F(1) };
        es->ttl    = 30u;
        es->damage = 20;
        es->splash = 20u;
        es->src_rob_type = 0xffu;
        d64_game_tick(lvl, &idle, NULL);
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_SMART_PLASMA &&
                mut->shots[i].owner == 0xffu) {
                if (mut->shots[i].wp_id == 29u && mut->shots[i].damage == exp_w29)
                    esmart_w29_ok = 1;
                break;
            }
        }
    }

    /* 11. Authentic linear-falloff LOS splash: closer robot > farther robot, wall/door blocks splash. */
    memset(mut->shots, 0, sizeof(mut->shots));
    for (uint16_t r = 0u; r < mut->nrobots; ++r)
        mut->robots[r].active = 0u;
    if (mut->nrobots < 3u)
        mut->nrobots = 3u;
    {
        int falloff_ok = 0, los_block_ok = 0;
        const d64_seg_t *sp = &lvl->segs[lvl->hdr->spawn_seg];
        d64_vec3 cpos = {
            D64_I2F(sp->sphere_center[0]),
            D64_I2F(sp->sphere_center[1]),
            D64_I2F(sp->sphere_center[2])
        };
        d64_vec3 sp_f = { lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
        d64_vec3 p_near = { cpos.x + d64_fix_mul(sp_f.x, D64_I2F(3)),
                            cpos.y + d64_fix_mul(sp_f.y, D64_I2F(3)),
                            cpos.z + d64_fix_mul(sp_f.z, D64_I2F(3)) };
        d64_vec3 p_far  = { cpos.x - d64_fix_mul(sp_f.x, D64_I2F(10)),
                            cpos.y - d64_fix_mul(sp_f.y, D64_I2F(10)),
                            cpos.z - d64_fix_mul(sp_f.z, D64_I2F(10)) };
        if (!d64_los_clear(lvl, mut, lvl->hdr->spawn_seg, cpos, lvl->hdr->spawn_seg, p_far)) {
            p_far = (d64_vec3){ cpos.x - d64_fix_mul(sp_f.x, D64_I2F(6)),
                                cpos.y - d64_fix_mul(sp_f.y, D64_I2F(6)),
                                cpos.z - d64_fix_mul(sp_f.z, D64_I2F(6)) };
        }
        pl->seg = lvl->hdr->spawn_seg;
        pl->pos = cpos;
        pl->vel = (d64_vec3){ 0, 0, 0 };

        d64_robot_t *rn = &mut->robots[0];
        d64_robot_t *rf = &mut->robots[1];
        memset(rn, 0, sizeof(*rn));
        memset(rf, 0, sizeof(*rf));
        rn->active = 1u; rn->ent_type = D64_ENT_ROBOT; rn->seg = pl->seg;
        rn->hp = 500; rn->max_hp = 500; rn->radius = 4u; rn->fire_cd = 200u; rn->pos = p_near; rn->fwd = sp_f;
        rf->active = 1u; rf->ent_type = D64_ENT_ROBOT; rf->seg = pl->seg;
        rf->hp = 500; rf->max_hp = 500; rf->radius = 4u; rf->fire_cd = 200u; rf->pos = p_far; rf->fwd = sp_f;

        /* Trigger pure splash at cpos by detonating an armed Prox Bomb with a co-located shot. */
        d64_shot_t *bm = &mut->shots[0];
        d64_shot_t *trig = &mut->shots[1];
        memset(bm, 0, sizeof(*bm));
        memset(trig, 0, sizeof(*trig));
        bm->active = 1u; bm->owner = 0u; bm->kind = D64_SHOT_PROX; bm->wp_id = 16u;
        bm->seg = pl->seg; bm->pos = cpos; bm->ttl = 300u; bm->damage = 40; bm->splash = 40u;
        bm->arm_ticks = 20u; bm->src_rob_type = 0xffu;
        trig->active = 1u; trig->owner = 0u; trig->kind = D64_SHOT_LASER; trig->wp_id = 0u;
        trig->seg = pl->seg; trig->pos = cpos; trig->vel = (d64_vec3){ 0, 0, D64_FIX_ONE };
        trig->ttl = 10u; trig->damage = 1; trig->src_rob_type = 0xffu;

        d64_game_tick(lvl, &idle, NULL);
        {
            int dmg_n = 500 - rn->hp;
            int dmg_f = 500 - rf->hp;
            falloff_ok = (!bm->active && dmg_n > 0 && dmg_f > 0 && dmg_n > dmg_f);
        }
        rn->active = 0u;
        rf->active = 0u;

        /* Verify closed door blocks splash LOS to robot on opposite side within radius. */
        los_block_ok = 1;
        for (uint16_t di = 0u; di < mut->ndoors; ++di) {
            d64_door_t *dr = &mut->doors[di];
            if (dr->wall_type == D64_WALL_DOOR &&
                dr->seg0 < lvl->hdr->nsegs && dr->seg1 < lvl->hdr->nsegs && dr->seg0 != dr->seg1) {
                d64_vec3 s0p = { D64_I2F(lvl->segs[dr->seg0].sphere_center[0]),
                                 D64_I2F(lvl->segs[dr->seg0].sphere_center[1]),
                                 D64_I2F(lvl->segs[dr->seg0].sphere_center[2]) };
                d64_vec3 s1p = { D64_I2F(lvl->segs[dr->seg1].sphere_center[0]),
                                 D64_I2F(lvl->segs[dr->seg1].sphere_center[1]),
                                 D64_I2F(lvl->segs[dr->seg1].sphere_center[2]) };
                d64_vec3 dcp = { D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2]) };
                d64_vec3 a_pos = { (s0p.x + dcp.x) / 2, (s0p.y + dcp.y) / 2, (s0p.z + dcp.z) / 2 };
                d64_vec3 b_pos = { (s1p.x + dcp.x) / 2, (s1p.y + dcp.y) / 2, (s1p.z + dcp.z) / 2 };
                dr->state = 0u;
                dr->open_frac = 0u;
                memset(mut->shots, 0, sizeof(mut->shots));

                d64_robot_t *rb_blk = &mut->robots[2];
                memset(rb_blk, 0, sizeof(*rb_blk));
                rb_blk->active = 1u; rb_blk->ent_type = D64_ENT_ROBOT; rb_blk->seg = dr->seg1;
                rb_blk->hp = 500; rb_blk->max_hp = 500; rb_blk->radius = 4u;
                rb_blk->fire_cd = 200u; rb_blk->pos = b_pos; rb_blk->fwd = sp_f;

                d64_shot_t *bm2 = &mut->shots[0];
                d64_shot_t *tr2 = &mut->shots[1];
                memset(bm2, 0, sizeof(*bm2));
                memset(tr2, 0, sizeof(*tr2));
                bm2->active = 1u; bm2->owner = 0u; bm2->kind = D64_SHOT_PROX; bm2->wp_id = 16u;
                bm2->seg = dr->seg0; bm2->pos = a_pos; bm2->ttl = 300u; bm2->damage = 60; bm2->splash = 80u;
                bm2->arm_ticks = 20u; bm2->src_rob_type = 0xffu;
                tr2->active = 1u; tr2->owner = 0u; tr2->kind = D64_SHOT_LASER; tr2->wp_id = 0u;
                tr2->seg = dr->seg0; tr2->pos = a_pos; tr2->vel = (d64_vec3){ 0, 0, D64_FIX_ONE };
                tr2->ttl = 10u; tr2->damage = 1; tr2->src_rob_type = 0xffu;

                d64_game_tick(lvl, &idle, NULL);
                los_block_ok = (!bm2->active && rb_blk->hp == 500);
                rb_blk->active = 0u;
                break;
            }
        }
        splash_los_ok = falloff_ok && los_block_ok;
    }

    /* 12. D2 Quad Laser 0.75x damage scaling per bolt. */
    memset(mut->shots, 0, sizeof(mut->shots));
    pl->seg = lvl->hdr->spawn_seg;
    pl->pos = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
    pl->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
    pl->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
    pl->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
    d64_mat3_orthonormalize(&pl->orient);
    pl->vel = (d64_vec3){ 0, 0, 0 };
    pl->weapon = D64_WP_LASER;
    pl->laser_level = 4u;
    pl->quad_lasers = 0u;
    pl->fire_cd = 0u;
    pl->energy = 200;
    {
        int16_t dmg_twin = 0, dmg_quad = 0;
        unsigned quad_cnt = 0u;
        d64_game_tick(lvl, &z_pad, NULL);
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_LASER) {
                dmg_twin = mut->shots[i].damage;
                break;
            }
        }
        memset(mut->shots, 0, sizeof(mut->shots));
        pl->quad_lasers = 1u;
        pl->fire_cd = 0u;
        pl->energy = 200;
        d64_game_tick(lvl, &z_pad, NULL);
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_LASER) {
                dmg_quad = mut->shots[i].damage;
                quad_cnt++;
            }
        }
        quad_075_ok = (dmg_twin > 0 && quad_cnt == 4u &&
                       dmg_quad == (int16_t)((dmg_twin * 3 + 2) / 4));
    }

    /* 13. D2 cooked trigger table present + UNLOCK_DOOR shootable switch (unlocks without force-opening). */
    {
        int has_trigs = (lvl->hdr->ntriggers > 0u && lvl->triggers != NULL);
        int unlock_ok = 0;
        const d64_seg_t *sp = &lvl->segs[lvl->hdr->spawn_seg];
        if (has_trigs && sp->coll_count > 0u && mut->ndoors > 0u) {
            const d64_coll_tri_t *ct = &lvl->coll[sp->coll_first];
            uint8_t sw_side = (uint8_t)(ct->side_flags & 7u);
            d64_vec3 wn = { (d64_fix)ct->n[0] << 2, (d64_fix)ct->n[1] << 2, (d64_fix)ct->n[2] << 2 };
            d64_door_t saved_d0 = mut->doors[0];
            d64_level_view_t t_lvl = *lvl;
            d64_lvl_hdr_t t_hdr = *lvl->hdr;
            d64_trig_spawn_t t_tr;
            memset(&t_tr, 0, sizeof(t_tr));
            memset(mut->shots, 0, sizeof(mut->shots));
            memset(mut->trig_disabled, 0, sizeof(mut->trig_disabled));
            mut->doors[0].wall_type = D64_WALL_DOOR;
            mut->doors[0].state     = 0u;
            mut->doors[0].open_frac = 0u;
            mut->doors[0].key_flags = (uint8_t)(D64_DOOR_FLAG_LOCKED | D64_KEY_BLUE);
            t_tr.src_seg       = lvl->hdr->spawn_seg;
            t_tr.src_side      = sw_side;
            t_tr.action        = D64_TACT_UNLOCK_DOOR;
            t_tr.flags         = D64_TFLAG_SHOOTABLE | D64_TFLAG_ONE_SHOT;
            t_tr.nlinks        = 1u;
            t_tr.src_door_idx  = 0xffffu;
            t_tr.src_panel_idx = 0xffffu;
            t_tr.dest_mat      = 0xffffu;
            t_tr.targets[0]    = 0u;
            t_hdr.ntriggers    = 1u;
            t_lvl.hdr          = &t_hdr;
            t_lvl.triggers     = &t_tr;

            pl->seg = lvl->hdr->spawn_seg;
            pl->pos = (d64_vec3){ D64_I2F(sp->sphere_center[0]), D64_I2F(sp->sphere_center[1]), D64_I2F(sp->sphere_center[2]) };
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->weapon = D64_WP_LASER;
            pl->quad_lasers = 0u;
            pl->fire_cd = 0u;
            pl->energy = 200;
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -wn.x, -wn.y, -wn.z });
            d64_game_tick(&t_lvl, &z_pad, NULL);
            for (t = 0u; t < 20u && (mut->doors[0].key_flags & D64_DOOR_FLAG_LOCKED); ++t)
                d64_game_tick(&t_lvl, &idle, NULL);
            unlock_ok = ((mut->doors[0].key_flags & (D64_DOOR_FLAG_LOCKED | D64_KEY_BLUE)) == 0u) &&
                        (mut->doors[0].state == 0u) &&
                        (mut->trig_disabled[0] == 1u);
            mut->doors[0] = saved_d0;
        }
        trig_ok = has_trigs && unlock_ok;
    }

    /* 14. Segment-crossing fly-through MATCEN trigger: does NOT fire on proximity, DOES fire on crossing! */
    {
        const d64_portal_t *open_pt = NULL;
        uint16_t src_seg = lvl->hdr->spawn_seg;
        for (uint16_t s = 0u; s < lvl->hdr->nsegs && !open_pt; ++s) {
            uint16_t cand = (s == 0u) ? lvl->hdr->spawn_seg : s;
            const d64_seg_t *sg = &lvl->segs[cand];
            for (uint16_t pi = 0u; pi < sg->portal_count; ++pi) {
                const d64_portal_t *pt = &lvl->portals[sg->portal_first + pi];
                if (pt->neighbor_seg < lvl->hdr->nsegs && pt->neighbor_seg != cand &&
                    !d64_door_blocks(mut, pt->door_idx)) {
                    src_seg = cand;
                    open_pt = pt;
                    break;
                }
            }
        }
        if (open_pt) {
            d64_level_view_t t_lvl = *lvl;
            d64_lvl_hdr_t t_hdr = *lvl->hdr;
            d64_trig_spawn_t t_tr;
            d64_vec3 ctr = {
                D64_I2F((int32_t)(open_pt->verts[0][0] + open_pt->verts[1][0] +
                                  open_pt->verts[2][0] + open_pt->verts[3][0]) / 4),
                D64_I2F((int32_t)(open_pt->verts[0][1] + open_pt->verts[1][1] +
                                  open_pt->verts[2][1] + open_pt->verts[3][1]) / 4),
                D64_I2F((int32_t)(open_pt->verts[0][2] + open_pt->verts[1][2] +
                                  open_pt->verts[2][2] + open_pt->verts[3][2]) / 4)
            };
            d64_vec3 n_in = {
                (d64_fix)open_pt->plane_n[0] << 2,
                (d64_fix)open_pt->plane_n[1] << 2,
                (d64_fix)open_pt->plane_n[2] << 2
            };
            memset(&t_tr, 0, sizeof(t_tr));
            memset(mut->trig_disabled, 0, sizeof(mut->trig_disabled));
            if (mut->nmatcens == 0u) {
                mut->nmatcens = 1u;
                mut->matcens[0].seg = src_seg;
                mut->matcens[0].robot_flags = 1u;
            }
            mut->matcens[0].active    = 0u;
            mut->matcens[0].remaining = 0u;
            mut->matcens[0].cooldown  = 0u;

            t_tr.src_seg       = src_seg;
            t_tr.src_side      = open_pt->side;
            t_tr.action        = D64_TACT_MATCEN;
            t_tr.flags         = 0u; /* fly-through */
            t_tr.nlinks        = 1u;
            t_tr.src_door_idx  = 0xffffu;
            t_tr.src_panel_idx = 0xffffu;
            t_tr.dest_mat      = 0xffffu;
            t_tr.targets[0]    = 0u;
            t_hdr.ntriggers    = 1u;
            t_lvl.hdr          = &t_hdr;
            t_lvl.triggers     = &t_tr;

            /* Hover 4 u in front of portal without crossing -> must NOT fire! */
            pl->seg = src_seg;
            pl->pos = (d64_vec3){
                ctr.x + d64_fix_mul(n_in.x, D64_I2F(4)),
                ctr.y + d64_fix_mul(n_in.y, D64_I2F(4)),
                ctr.z + d64_fix_mul(n_in.z, D64_I2F(4))
            };
            pl->vel = (d64_vec3){ 0, 0, 0 };
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -n_in.x, -n_in.y, -n_in.z });
            for (t = 0u; t < 3u; ++t)
                d64_game_tick(&t_lvl, &idle, NULL);
            int no_prox_fire = (mut->matcens[0].active == 0u);

            /* Now cross straight through the portal -> MUST fire exact matcen[0]! */
            pl->pos = (d64_vec3){
                ctr.x + d64_fix_mul(n_in.x, D64_I2F(2)),
                ctr.y + d64_fix_mul(n_in.y, D64_I2F(2)),
                ctr.z + d64_fix_mul(n_in.z, D64_I2F(2))
            };
            pl->vel = (d64_vec3){
                -d64_fix_mul(n_in.x, D64_I2F(55)),
                -d64_fix_mul(n_in.y, D64_I2F(55)),
                -d64_fix_mul(n_in.z, D64_I2F(55))
            };
            for (t = 0u; t < 15u && !mut->matcens[0].active; ++t)
                d64_game_tick(&t_lvl, &idle, NULL);
            fly_ok = no_prox_fire && (mut->matcens[0].active == 1u);
            mut->matcens[0].active = 0u;
            mut->matcens[0].remaining = 0u;
        }
    }

    /* 15. Omega Cannon beam hits solid-wall shootable switch & fires it! */
    {
        const d64_seg_t *sp = &lvl->segs[lvl->hdr->spawn_seg];
        if (sp->coll_count > 0u && mut->ndoors > 0u) {
            const d64_coll_tri_t *ct = &lvl->coll[sp->coll_first];
            uint8_t sw_side = (uint8_t)(ct->side_flags & 7u);
            d64_vec3 wn = { (d64_fix)ct->n[0] << 2, (d64_fix)ct->n[1] << 2, (d64_fix)ct->n[2] << 2 };
            d64_door_t saved_d0 = mut->doors[0];
            d64_level_view_t t_lvl = *lvl;
            d64_lvl_hdr_t t_hdr = *lvl->hdr;
            d64_trig_spawn_t t_tr;
            memset(&t_tr, 0, sizeof(t_tr));
            memset(mut->trig_disabled, 0, sizeof(mut->trig_disabled));
            for (uint16_t r = 0u; r < mut->nrobots; ++r)
                mut->robots[r].active = 0u;
            mut->doors[0].wall_type = D64_WALL_CLOSED;
            mut->doors[0].state     = 0u;
            mut->doors[0].open_frac = 0u;
            t_tr.src_seg       = lvl->hdr->spawn_seg;
            t_tr.src_side      = sw_side;
            t_tr.action        = D64_TACT_OPEN_WALL;
            t_tr.flags         = D64_TFLAG_SHOOTABLE | D64_TFLAG_ONE_SHOT;
            t_tr.nlinks        = 1u;
            t_tr.src_door_idx  = 0xffffu;
            t_tr.src_panel_idx = 0xffffu;
            t_tr.dest_mat      = 0xffffu;
            t_tr.targets[0]    = 0u;
            t_hdr.ntriggers    = 1u;
            t_lvl.hdr          = &t_hdr;
            t_lvl.triggers     = &t_tr;

            pl->seg = lvl->hdr->spawn_seg;
            pl->pos = (d64_vec3){ D64_I2F(sp->sphere_center[0]), D64_I2F(sp->sphere_center[1]), D64_I2F(sp->sphere_center[2]) };
            pl->vel = (d64_vec3){ 0, 0, 0 };
            pl->primary_mask |= (uint16_t)(1u << D64_WP_OMEGA);
            pl->weapon = D64_WP_OMEGA;
            pl->omega_charge = 100u;
            pl->fire_cd = 0u;
            d64_mat3_from_fwd(&pl->orient, (d64_vec3){ -wn.x, -wn.y, -wn.z });
            d64_game_tick(&t_lvl, &z_pad, NULL);
            omega_sw_ok = (mut->doors[0].wall_type == D64_WALL_OPEN &&
                           mut->doors[0].state == 2u &&
                           mut->trig_disabled[0] == 1u);
            mut->doors[0] = saved_d0;
        }
    }

    /* 16. Explosive weapon ttl == 0 calls detonate_shot() (Smart Missile spawns children on expiration!). */
    {
        const d64_seg_t *sp = &lvl->segs[lvl->hdr->spawn_seg];
        memset(mut->shots, 0, sizeof(mut->shots));
        d64_shot_t *sm = &mut->shots[D64_MAX_SHOTS - 1u];
        sm->active = 1u;
        sm->owner  = 0u;
        sm->kind   = D64_SHOT_SMART;
        sm->wp_id  = 17u;
        sm->seg    = lvl->hdr->spawn_seg;
        sm->pos    = (d64_vec3){ D64_I2F(sp->sphere_center[0]), D64_I2F(sp->sphere_center[1]), D64_I2F(sp->sphere_center[2]) };
        sm->vel    = (d64_vec3){ 0, 0, 0 };
        sm->ttl    = 0u;
        sm->damage = 25;
        sm->splash = 20u;
        sm->src_rob_type = 0xffu;
        d64_game_tick(lvl, &idle, NULL);
        unsigned kids = 0u;
        for (i = 0u; i < D64_MAX_SHOTS; ++i) {
            if (mut->shots[i].active && mut->shots[i].kind == D64_SHOT_SMART_PLASMA)
                kids++;
        }
        ttl_det_ok = (!sm->active && kids >= 4u);
    }

    int ok = phoenix_ok && helix_ok && flash_ok && ab_ok && guide_ok && thief_ok && ff_ok &&
             spread_w12_ok && fus_cap_ok && esmart_w29_ok && splash_los_ok && quad_075_ok &&
             trig_ok && fly_ok && omega_sw_ok && ttl_det_ok;
    log_printf("selftest-d2: %s (phoenix=%d helix=%d flash=%d ab=%d guide=%d thief=%d ff=%d w12=%d fus2x=%d w29=%d los=%d q75=%d trig=%d fly=%d omgsw=%d ttldet=%d)\n",
               ok ? "PASS" : "FAIL", phoenix_ok, helix_ok, flash_ok, ab_ok, guide_ok, thief_ok, ff_ok,
               spread_w12_ok, fus_cap_ok, esmart_w29_ok, splash_los_ok, quad_075_ok,
               trig_ok, fly_ok, omega_sw_ok, ttl_det_ok);
    return ok;
}

static void run_selftest(void)
{
    /* 1. Verify `test` TLB code unit load -> call -> unload. */
    code_loading_begin();
    code_load("test");
    code_loading_end();
    uint32_t probe = code_call("test", 0x12345678u);
    if (probe != ((0x12345678u ^ 0x5a5a1234u) + 1u))
        sys_error("selftest: test unit returned %08lx", (unsigned long)probe);
    code_loading_begin();
    code_unload("test");
    code_loading_end();
    log_printf("selftest: tlbcode test unit PASS probe=%08lx\n", (unsigned long)probe);

    /* 1b. Verify libn64midi (or active SD WAV) music playback inside audio/midi pools. */
    int midi_ok = 1;
    if (d64_music_available()) {
        static uint8_t st_job[N64MIDI_JOB_MAX] __attribute__((aligned(16)));
        int16_t pcm[N64MIDI_MIX_MAX * 2];
        int peak = 0;
        if (d64_music_play("DESCENT", 1, 1) != 0)
            (void)d64_music_play_index(0u, 1, 1);
        for (uint32_t b = 0u; b < 48u; ++b) {
            if (d64_music_sd_active() && d64_music_sd_mix(pcm, 224u) == 0) {
                /* Decoded from host/flashcart SD WAV. */
            } else {
                n64midi_job_t *job = (n64midi_job_t *)(void *)st_job;
                n64midi_job_begin(job, b + 1u, 224u);
                d64_music_plan(224u, N64MIDI_VOICES, job, sizeof(st_job));
                n64midi_mix_exec(job, pcm);
            }
            for (uint32_t i = 0u; i < 224u * 2u; ++i) {
                int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
                if (v > peak) peak = v;
            }
        }
        midi_ok = (peak > 0);
        log_printf("selftest-midi: %s peak_pcm=%d sd=%d\n",
                   midi_ok ? "PASS" : "FAIL", peak, d64_music_sd_active());
    }

    /* 1c. Verify pure C99 RIFF .WAV (PCM + stereo MS IMA-ADPCM) streaming decoder. */
    int sd_wav_ok = verify_sd_wav();

    /* 2. Load `front` TLB code unit -> render Title (`descent.pcx`), Menu (`menu.pcx`),
     * and real decoded Briefing (`brief01.pcx` + `brief02.pcx`) -> unload `front`. */
    code_loading_begin();
    code_load("front");
    code_loading_end();
    (void)code_call("front", D64_FRONT_OP_INIT << 16);
    (void)code_call("front", D64_FRONT_OP_DRAW << 16);
    d64_gpu_finish();
    sys_shot("title");

    g_front.screen = D64_FRONT_MENU;
    (void)code_call("front", D64_FRONT_OP_DRAW << 16);
    d64_gpu_finish();
    sys_shot("menu");

    g_front.screen = D64_FRONT_PILOT;
    g_front.sub_cursor = 0u;
    (void)code_call("front", D64_FRONT_OP_DRAW << 16);
    d64_gpu_finish();
    sys_shot("pilot");

    g_front.screen = D64_FRONT_BRIEFING;
    g_front.brf_instant = 1u;
    g_front.brf_page = 0u;
    g_front.brf_end_page = (g_front.brf_count > 1u) ? 1u : 0u;
    (void)code_call("front", D64_FRONT_OP_DRAW << 16);
    d64_gpu_finish();
    sys_shot("briefing");

    /* 2a. Render one $R<id> robot preview briefing page to verify 3D POF over 2D backdrop. */
    for (uint32_t bp = 0u; g_front.brf_pages && bp < g_front.brf_count; ++bp) {
        if (g_front.brf_pages[bp].robot_id >= 0) {
            g_front.brf_page = (uint8_t)bp;
            g_front.brf_spin = 32u;
            (void)code_call("front", D64_FRONT_OP_DRAW << 16);
            g_front.brf_spin = 36u;
            (void)code_call("front", D64_FRONT_OP_DRAW << 16);
            d64_gpu_finish();
            sys_shot("briefing_robot");
            log_printf("selftest-brf-pof: page=%lu screen=%u robot_id=%d\n",
                       (unsigned long)bp, (unsigned)g_front.brf_pages[bp].screen_id,
                       (int)g_front.brf_pages[bp].robot_id);
            break;
        }
    }

    code_loading_begin();
    code_unload("front");
    code_loading_end();

    /* 2b. Verify all 7 demo levels load, destroy reactor/boss, unlock exit, and complete! */
    int demo_ok = verify_demo_levels_completable();
    int secrets_ok = verify_secret_levels();

    /* 3. Load Level 1 via `load` TLB code unit, verify Pass 2 & Pass 3 parity,
     * and run 90 deterministic 1P ticks. */
    if (d64_res_load_level(0u) != 0)
        sys_error("selftest: failed loading level 0");
    play_level_music(0u);
    const d64_level_view_t *lvl = d64_res_level();
    int walls_ok  = verify_l1_fans_and_grills(lvl);
    int portal_ok = verify_portal_close_vis(lvl);
    int parity_ok = verify_pass2_parity(lvl);
    int pass3_ok   = verify_pass3_parity(lvl);
    int passb_ok   = verify_passb_debris_and_drops(lvl);
    int weapons_ok = verify_weapons_and_fx(lvl);
    int panels_ok  = verify_panels_and_difficulty(lvl);
    int save_ok    = verify_save_and_roster(lvl);
    int keys_orient_ok = verify_keys_and_robot_orient(lvl);
    int flare_joints_ok = verify_flare_and_joints(lvl);
    int d2_ok      = verify_d2_gameplay(lvl);
    d64_game_start(lvl, 1u, 1u, 1u);

    d64_render_stats_t st;
    memset(&st, 0, sizeof(st));
    for (uint32_t f = 1u; f <= 90u; ++f) {
        d64_io_frame();
        code_frame(f);
        d64_game_tick(lvl, NULL, NULL);
        pump_sfx_events(d64_game_state());
        d64_render_frame_1p(lvl, d64_game_state(), &st);
        if (f == 1u) {
            d64_gpu_finish();
            sys_shot("opening");
        } else if (f == 90u) {
            d64_gpu_finish();
            sys_shot("gameplay");
        }
    }

    uint32_t hash_1p = d64_game_hash();
    const d64_game_state_t *gs = d64_game_state();
    log_printf("selftest-1p: hash=%08lx segs=%u vis=%lu tris=%lu tex_up=%lu pal_up=%lu submit_us=%lu done_us=%lu seg=%u shots=%u wall_hits=%lu\n",
               (unsigned long)hash_1p, (unsigned)lvl->hdr->nsegs,
               (unsigned long)st.vis_segs, (unsigned long)st.gpu.triangles,
               (unsigned long)st.gpu.texture_uploads, (unsigned long)st.gpu.palette_uploads,
               (unsigned long)st.gpu.submit_us, (unsigned long)st.gpu.done_us,
               (unsigned)gs->players[0].seg, (unsigned)gs->players[0].shots_fired,
               (unsigned long)gs->wall_hits);

    /* 3b. Diagnostic shot positioning camera directly in front of a Level 1 POF robot + DSPR powerup
     * (save/restore on stack so hash_1p and subsequent Pak shots remain untouched). */
    {
        d64_game_state_t *mut = d64_game_state_mut();
        d64_ship_t saved_p1 = mut->players[0];
        d64_robot_t saved_bot;
        d64_item_t saved_it;
        int r_idx = -1, i_idx = -1;

        for (uint16_t r = 0u; r < mut->nrobots; ++r) {
            if (mut->robots[r].active && mut->robots[r].ent_type == D64_ENT_ROBOT && !mut->robots[r].is_boss) {
                r_idx = (int)r;
                break;
            }
        }
        for (uint16_t it = 0u; it < mut->nitems; ++it) {
            if (mut->items[it].active && mut->items[it].ent_type == D64_ENT_POWERUP) {
                i_idx = (int)it;
                break;
            }
        }

        d64_ship_t *p1 = &mut->players[0];
        p1->seg      = lvl->hdr->spawn_seg;
        p1->pos      = (d64_vec3){ lvl->hdr->spawn_pos[0], lvl->hdr->spawn_pos[1], lvl->hdr->spawn_pos[2] };
        p1->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
        p1->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
        p1->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
        d64_mat3_orthonormalize(&p1->orient);

        if (r_idx >= 0) {
            saved_bot = mut->robots[r_idx];
            d64_robot_t *rb = &mut->robots[r_idx];
            rb->seg        = p1->seg;
            rb->cloak_type = 0u;
            rb->pos.x      = p1->pos.x + d64_fix_mul(p1->orient.f.x, D64_I2F(22)) - d64_fix_mul(p1->orient.r.x, D64_I2F(5));
            rb->pos.y      = p1->pos.y + d64_fix_mul(p1->orient.f.y, D64_I2F(22)) - d64_fix_mul(p1->orient.r.y, D64_I2F(5));
            rb->pos.z      = p1->pos.z + d64_fix_mul(p1->orient.f.z, D64_I2F(22)) - d64_fix_mul(p1->orient.r.z, D64_I2F(5));
            rb->fwd        = (d64_vec3){ -p1->orient.f.x, -p1->orient.f.y, -p1->orient.f.z };
            rb->up         = p1->orient.u;
        }
        if (i_idx >= 0) {
            saved_it = mut->items[i_idx];
            d64_item_t *it = &mut->items[i_idx];
            it->seg   = p1->seg;
            it->pos.x = p1->pos.x + d64_fix_mul(p1->orient.f.x, D64_I2F(20)) + d64_fix_mul(p1->orient.r.x, D64_I2F(6));
            it->pos.y = p1->pos.y + d64_fix_mul(p1->orient.f.y, D64_I2F(20)) + d64_fix_mul(p1->orient.r.y, D64_I2F(6));
            it->pos.z = p1->pos.z + d64_fix_mul(p1->orient.f.z, D64_I2F(20)) + d64_fix_mul(p1->orient.r.z, D64_I2F(6));
        }

        d64_render_stats_t st_show;
        d64_render_frame_1p(lvl, gs, &st_show);
        d64_gpu_finish();
        sys_shot("pof_showcase");
        log_printf("selftest-pof: bot=%d item=%d vis=%lu tris=%lu\n",
                   r_idx, i_idx, (unsigned long)st_show.vis_segs, (unsigned long)st_show.gpu.triangles);

        mut->players[0] = saved_p1;
        if (r_idx >= 0) mut->robots[r_idx] = saved_bot;
        if (i_idx >= 0) mut->items[i_idx]  = saved_it;
    }

    /* 4. If 8 MiB Expansion Pak is present, verify hi-res 640x400 + 2P split-screen! */
    if (sys_display_modes() > 1u) {
        code_loading_begin();
        code_load("front");
        code_loading_end();
        (void)code_call("front", (D64_FRONT_OP_SETMODE << 16) | 2u);
        code_loading_begin();
        code_unload("front");
        code_loading_end();

        d64_render_stats_t st_hi;
        d64_render_frame_1p(lvl, gs, &st_hi);
        d64_gpu_finish();
        sys_shot("pak_640x400");
        log_printf("selftest-pak-hires: mode=%ux%u vis=%lu tris=%lu done_us=%lu\n",
                   (unsigned)sys_display_width(), (unsigned)sys_display_height(),
                   (unsigned long)st_hi.vis_segs, (unsigned long)st_hi.gpu.triangles,
                   (unsigned long)st_hi.gpu.done_us);

        d64_game_start(lvl, 1u, 2u, 1u);
        for (uint32_t k = 0; k < 15u; ++k)
            d64_game_tick(lvl, NULL, NULL);
        code_loading_begin();
        code_load("split");
        code_loading_end();
        d64_render_stats_t st_sp;
        d64_render_frame_split(lvl, d64_game_state(), &st_sp);
        d64_gpu_finish();
        sys_shot("pak_split_640x400");
        code_loading_begin();
        code_unload("split");
        code_loading_end();
        log_printf("selftest-pak-split: mode=%ux%u vis=%lu tris=%lu done_us=%lu hash=%08lx\n",
                   (unsigned)sys_display_width(), (unsigned)sys_display_height(),
                   (unsigned long)st_sp.vis_segs, (unsigned long)st_sp.gpu.triangles,
                   (unsigned long)st_sp.gpu.done_us, (unsigned long)d64_game_hash());
    }

    /* 5. Verify 4-player Anarchy (Deathmatch) multiplayer simulation determinism. */
    {
        d64_match_t dm;
        memset(&dm, 0, sizeof(dm));
        dm.mode          = D64_MODE_ANARCHY;
        dm.players       = 4u;
        dm.local_players = 4u;
        dm.difficulty    = 1u;
        dm.frag_limit    = 10u;
        dm.flags         = D64_MATCH_DEMO;
        d64_game_start_match(lvl, &dm);
        for (uint32_t k = 0u; k < 20u; ++k)
            d64_game_tick_inputs(lvl, NULL, 0u);
        log_printf("selftest-anarchy: players=%u robots=%u hash=%08lx\n",
                   (unsigned)d64_game_state()->player_count,
                   (unsigned)d64_game_state()->nrobots,
                   (unsigned long)d64_game_hash());
    }

    sys_memory_report();
    code_log();
    d64_music_report();

    int pass = midi_ok && sd_wav_ok && demo_ok && secrets_ok && walls_ok && portal_ok && parity_ok && pass3_ok && passb_ok && weapons_ok && panels_ok && save_ok && keys_orient_ok && flare_joints_ok && d2_ok && (lvl->hdr->nsegs >= 16u) && (st.vis_segs >= 1u) &&
               (st.gpu.triangles >= 12u) && (gs->players[0].shots_fired >= 1u);
    log_printf("SELFTEST %s hash=%08lx mode=%s\n",
               pass ? "PASS" : "FAIL", (unsigned long)hash_1p,
               sys_display_modes() > 1u ? "8MB-PAK" : "4MB-STOCK");
    log_flush();
    sys_quit(pass ? 0 : 1);
}

static void launch_selected_level(uint8_t *split_active, const d64_ship_t *carry_ships, uint8_t carry_count)
{
    d64_match_t m;
    int8_t load_slot = g_front.load_slot;
    uint8_t lvl_idx = g_front.level_index;
    uint8_t players = g_front.players >= 2u ? 2u : 1u;

    g_front.load_slot = -1;

    d64_gpu_finish();
    code_loading_begin();
    code_unload("front");
    code_loading_end();

    if (load_slot >= 0 && load_slot < (int8_t)D64_SAVE_MAX_SLOTS) {
        const d64_save_slot_info_t *si = d64_save_slot_info((uint8_t)load_slot);
        if (si && si->valid) {
            lvl_idx = si->level_index;
            if (d64_res_load_level(lvl_idx) != 0)
                sys_error("app: failed loading saved level %u", (unsigned)lvl_idx);
            if (d64_save_load_slot((uint8_t)load_slot, d64_res_level()) == 0) {
                const d64_game_state_t *gs = d64_game_state();
                players = gs->player_count >= 2u ? 2u : 1u;
                g_front.carry_players = 0u;
                if (gs->reactor_destroyed) {
                    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
                    if (d64_music_available())
                        (void)d64_music_play("ENDLEVEL", 1, 1);
                } else {
                    play_level_music(lvl_idx);
                }
                d64_game_notify("GAME LOADED");
                if (players >= 2u) {
                    code_loading_begin();
                    code_load("split");
                    code_loading_end();
                    *split_active = 1u;
                } else {
                    *split_active = 0u;
                }
                return;
            }
        }
    }

    if (d64_res_load_level(lvl_idx) != 0)
        sys_error("app: failed loading level %u", (unsigned)lvl_idx);

    memset(&m, 0, sizeof(m));
    if (g_front.mp_mode == 2u)      m.mode = D64_MODE_ANARCHY;
    else if (g_front.mp_mode == 1u) m.mode = D64_MODE_COOP;
    else                            m.mode = D64_MODE_SOLO;
    m.players       = players;
    m.local_players = players;
    m.difficulty    = g_front.difficulty;
    m.frag_limit    = (m.mode == D64_MODE_ANARCHY) ? 10u : 0u;
    d64_game_start_match(d64_res_level(), &m);
    if (g_front.carry_players && carry_ships && carry_count > 0u)
        d64_game_carry_players(carry_ships, carry_count);
    g_front.carry_players = 0u;

    play_level_music(lvl_idx);

    if (players >= 2u) {
        code_loading_begin();
        code_load("split");
        code_loading_end();
        *split_active = 1u;
    } else {
        *split_active = 0u;
    }
}

static void leave_level_to_front(uint8_t *split_active, uint32_t front_op)
{
    d64_gpu_finish();
    if (*split_active) {
        code_loading_begin();
        code_unload("split");
        code_loading_end();
        *split_active = 0u;
    }
    d64_res_unload_level();
    code_loading_begin();
    code_load("front");
    code_loading_end();
    (void)code_call("front", front_op << 16);
}

void d64_app_run(int selftest)
{
    code_boot();
    if (sys_cart_bind(D64_PACK_OFFSET, sys_cart_size()) != 0)
        sys_error("app: failed binding cart pack at 0x%08lx", (unsigned long)D64_PACK_OFFSET);
    d64_io_init(sys_cart_size());
    d64_res_init();
    d64_music_init();
    d64_game_init();
    d64_save_init();
    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);

    const uint8_t *sfx_base = NULL;
    const d64_sfx_hdr_t *sfx_hdr = NULL;
    (void)d64_res_load_sfx(&sfx_base, &sfx_hdr);
    sys_snd_init(sfx_base, sfx_hdr);

    if (selftest) {
        run_selftest();
        return;
    }

    uint32_t frame = 0;
    int in_game = 0;
    int paused = 0;
    int automap_open = 0;
    uint8_t pause_cursor = 0;
    uint8_t pause_sub = 0; /* 0=main pause, 1=save slot picker, 2=load slot picker */
    uint8_t pause_slot_cursor = 0;
    uint16_t pause_msg_ticks = 0;
    uint16_t pause_msg_col = 0x2fe9u;
    char pause_msg[32];
    uint8_t split_active = 0;
    uint8_t exit_music_played = 0;
    uint16_t prev_p1_btn = 0;
    d64_ship_t carry_ships[D64_MAX_PLAYERS];
    uint8_t carry_count = 0;
    memset(carry_ships, 0, sizeof(carry_ships));
    pause_msg[0] = '\0';

    code_loading_begin();
    code_load("front");
    code_loading_end();
    (void)code_call("front", D64_FRONT_OP_INIT << 16);
    if (sys_display_modes() > 1u) {
        uint8_t saved_dm = d64_save_saved_display_mode();
        if (saved_dm > 0u && saved_dm < sys_display_modes())
            (void)code_call("front", (D64_FRONT_OP_SETMODE << 16) | (uint32_t)saved_dm);
    }

    uint32_t last_us = sys_time_us();
    uint32_t accum_us = 0;

    for (;;) {
        d64_pad_t p1, p2;
        uint16_t p1_pressed;
        memset(&p1, 0, sizeof(p1));
        memset(&p2, 0, sizeof(p2));
        sys_pad_read(&p1, &p2);
        p1_pressed = (uint16_t)(p1.buttons & (uint16_t)~prev_p1_btn);
        prev_p1_btn = p1.buttons;
        d64_io_frame();
        code_frame(++frame);

        if (!in_game) {
            sys_snd_frame(); /* Keep menu/briefing/tally/ending GM MIDI streaming smoothly! */
            g_front.cur_pad = p1;
            if (code_call("front", D64_FRONT_OP_UPDATE << 16) != 0u) {
                launch_selected_level(&split_active, carry_ships, carry_count);
                in_game = 1;
                paused = 0;
                automap_open = 0;
                exit_music_played = 0u;
                last_us = sys_time_us();
                accum_us = 0;
                continue;
            }
            (void)code_call("front", D64_FRONT_OP_DRAW << 16);
        } else {
            if ((p1_pressed & D64_BTN_START) && !d64_game_state()->exit_seq_active) {
                if (automap_open) {
                    automap_open = 0;
                    paused = 0;
                    pause_sub = 0u;
                } else {
                    paused = !paused;
                    pause_cursor = 0u;
                    pause_sub = 0u;
                    pause_msg_ticks = 0u;
                    pause_msg[0] = '\0';
                }
                last_us = sys_time_us();
                accum_us = 0;
            }

            if (paused) {
                sys_snd_frame();
                if (pause_msg_ticks > 0u) {
                    pause_msg_ticks--;
                    if (pause_msg_ticks == 0u)
                        pause_msg[0] = '\0';
                }
                if (automap_open) {
                    if (p1_pressed & D64_BTN_B)
                        automap_open = 0;
                } else if (pause_sub == 1u || pause_sub == 2u) {
                    if (p1_pressed & D64_BTN_D_UP)
                        pause_slot_cursor = (uint8_t)((pause_slot_cursor + D64_SAVE_MAX_SLOTS - 1u) % D64_SAVE_MAX_SLOTS);
                    if (p1_pressed & D64_BTN_D_DOWN)
                        pause_slot_cursor = (uint8_t)((pause_slot_cursor + 1u) % D64_SAVE_MAX_SLOTS);
                    if (p1_pressed & D64_BTN_B)
                        pause_sub = 0u;
                    if (p1_pressed & D64_BTN_A) {
                        if (pause_sub == 1u) {
                            if (d64_save_write_slot(pause_slot_cursor, d64_res_level(), d64_game_state()) == 0) {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "SAVED SLOT %u!",
                                             (unsigned)(pause_slot_cursor + 1u));
                                pause_msg_col   = 0x2fe9u;
                                pause_msg_ticks = 90u;
                                pause_sub       = 0u;
                            } else {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "CANNOT SAVE NOW");
                                pause_msg_col   = 0xf801u;
                                pause_msg_ticks = 90u;
                            }
                        } else {
                            const d64_save_slot_info_t *si = d64_save_slot_info(pause_slot_cursor);
                            if (si && si->valid) {
                                uint8_t target_lvl = si->level_index;
                                d64_gpu_finish();
                                if (target_lvl != (uint8_t)d64_res_level()->level_index) {
                                    if (split_active) {
                                        code_loading_begin();
                                        code_unload("split");
                                        code_loading_end();
                                        split_active = 0u;
                                    }
                                    if (d64_res_load_level(target_lvl) != 0)
                                        sys_error("app: failed loading saved level %u", (unsigned)target_lvl);
                                }
                                if (d64_save_load_slot(pause_slot_cursor, d64_res_level()) == 0) {
                                    const d64_game_state_t *lgs = d64_game_state();
                                    if (lgs->player_count >= 2u && !split_active) {
                                        code_loading_begin();
                                        code_load("split");
                                        code_loading_end();
                                        split_active = 1u;
                                    } else if (lgs->player_count < 2u && split_active) {
                                        code_loading_begin();
                                        code_unload("split");
                                        code_loading_end();
                                        split_active = 0u;
                                    }
                                    if (lgs->reactor_destroyed) {
                                        d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
                                        if (d64_music_available())
                                            (void)d64_music_play("ENDLEVEL", 1, 1);
                                    } else {
                                        play_level_music(target_lvl);
                                    }
                                    d64_game_notify("GAME LOADED");
                                    exit_music_played = 0u;
                                    paused = 0;
                                    pause_sub = 0u;
                                    automap_open = 0;
                                    last_us = sys_time_us();
                                    accum_us = 0;
                                    continue;
                                } else {
                                    d64_snprintf(pause_msg, sizeof(pause_msg), "LOAD FAILED!");
                                    pause_msg_col   = 0xf801u;
                                    pause_msg_ticks = 90u;
                                }
                            }
                        }
                    }
                } else {
                    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
                    uint8_t nitems = is_d2 ? 11u : 9u;
                    uint8_t abort_idx = is_d2 ? 10u : 8u;
                    if (p1_pressed & D64_BTN_D_UP)   pause_cursor = (uint8_t)((pause_cursor + nitems - 1u) % nitems);
                    if (p1_pressed & D64_BTN_D_DOWN) pause_cursor = (uint8_t)((pause_cursor + 1u) % nitems);
                    if (p1_pressed & D64_BTN_B)      paused = 0;
                    if (p1_pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT)) {
                        int dir = (p1_pressed & D64_BTN_D_LEFT) ? -1 : 1;
                        if (pause_cursor == 5u) {
                            int st = !g_d64_opts.music_on
                                         ? 2
                                         : ((g_d64_opts.music_source == D64_MUSIC_SRC_MIDI) ? 1 : 0);
                            int ns = (st + dir + 3) % 3;
                            if (ns == 0) {
                                g_d64_opts.music_on     = 1u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
                            } else if (ns == 1) {
                                g_d64_opts.music_on     = 1u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
                            } else {
                                g_d64_opts.music_on     = 0u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
                            }
                            d64_music_apply_options();
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 6u) {
                            g_d64_opts.sfx_on ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 7u) {
                            g_d64_opts.invert_pitch ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        }
                    }
                    if (p1_pressed & D64_BTN_A) {
                        const d64_game_state_t *cgs = d64_game_state();
                        if (pause_cursor == 0u) {
                            paused = 0;
                        } else if (pause_cursor == 1u) {
                            automap_open = 1;
                        } else if (pause_cursor == 2u) {
                            if (cgs->exit_seq_active || cgs->level_complete || cgs->game_over ||
                                cgs->match.mode == D64_MODE_ANARCHY ||
                                cgs->match.mode == D64_MODE_TEAM_ANARCHY) {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "CANNOT SAVE NOW");
                                pause_msg_col   = 0xf801u;
                                pause_msg_ticks = 90u;
                            } else {
                                pause_sub = 1u;
                                pause_slot_cursor = 0u;
                            }
                        } else if (pause_cursor == 3u) {
                            pause_sub = 2u;
                            pause_slot_cursor = 0u;
                        } else if (pause_cursor == 4u) {
                            d64_game_start_match(d64_res_level(), &cgs->match);
                            play_level_music((uint8_t)d64_game_state()->level_index);
                            exit_music_played = 0u;
                            paused = 0;
                            pause_sub = 0u;
                            automap_open = 0;
                        } else if (pause_cursor == 5u) {
                            int st = !g_d64_opts.music_on
                                         ? 2
                                         : ((g_d64_opts.music_source == D64_MUSIC_SRC_MIDI) ? 1 : 0);
                            int ns = (st + 1) % 3;
                            if (ns == 0) {
                                g_d64_opts.music_on     = 1u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
                            } else if (ns == 1) {
                                g_d64_opts.music_on     = 1u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_MIDI;
                            } else {
                                g_d64_opts.music_on     = 0u;
                                g_d64_opts.music_source = D64_MUSIC_SRC_AUTO;
                            }
                            d64_music_apply_options();
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 6u) {
                            g_d64_opts.sfx_on ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 7u) {
                            g_d64_opts.invert_pitch ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (is_d2 && pause_cursor == 8u) {
                            d64_game_state_t *mgs = d64_game_state_mut();
                            if (mgs && (mgs->players[0].d2_flags & D64_D2_HEADLIGHT)) {
                                if (mgs->players[0].d2_flags & D64_D2_HEADLIGHT_ON) {
                                    mgs->players[0].d2_flags &= (uint8_t)~D64_D2_HEADLIGHT_ON;
                                    d64_snprintf(pause_msg, sizeof(pause_msg), "HEADLIGHT OFF");
                                    pause_msg_col = 0xdedbu;
                                } else if (mgs->players[0].energy > 10) {
                                    mgs->players[0].d2_flags |= D64_D2_HEADLIGHT_ON;
                                    d64_snprintf(pause_msg, sizeof(pause_msg), "HEADLIGHT ON");
                                    pause_msg_col = 0xffe1u;
                                } else {
                                    d64_snprintf(pause_msg, sizeof(pause_msg), "LOW ENERGY!");
                                    pause_msg_col = 0xf801u;
                                }
                            } else {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "NO HEADLIGHT");
                                pause_msg_col = 0xf801u;
                            }
                            pause_msg_ticks = 90u;
                        } else if (is_d2 && pause_cursor == 9u) {
                            int conv = d64_game_use_converter(0u, 10);
                            if (conv > 0) {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "CONVERTED +%d SH!", conv);
                                pause_msg_col = 0x2fe9u;
                            } else {
                                d64_snprintf(pause_msg, sizeof(pause_msg), "CANNOT CONVERT");
                                pause_msg_col = 0xf801u;
                            }
                            pause_msg_ticks = 90u;
                        } else if (pause_cursor == abort_idx) {
                            leave_level_to_front(&split_active, D64_FRONT_OP_INIT);
                            in_game = 0;
                            paused = 0;
                            pause_sub = 0u;
                            automap_open = 0;
                            continue;
                        }
                    }
                }
                /* Draw paused 3D scene with either Automap or Pause Menu overlay. */
                d64_gpu_viewport_t vp = { 0, 0, (int16_t)sys_display_width(), (int16_t)sys_display_height() };
                d64_gpu_frame_begin(0x0841u, 1);
                d64_render_view(d64_res_level(), d64_game_state(), 0u, &vp, NULL);
                if (automap_open)
                    d64_render_automap(d64_res_level(), d64_game_state());
                else
                    draw_pause_overlay(pause_cursor, pause_sub, pause_slot_cursor,
                                       pause_msg, pause_msg_col);
                d64_gpu_frame_end(NULL);
                continue;
            }

            uint32_t now = sys_time_us();
            uint32_t dt = now - last_us;
            last_us = now;
            if (dt > 133333u) dt = 133333u;
            accum_us += dt;
            int steps = 0;
            while (accum_us >= D64_TICK_US && steps < 4) {
                d64_game_tick(d64_res_level(), &p1, &p2);
                pump_sfx_events(d64_game_state());
                accum_us -= D64_TICK_US;
                steps++;
            }
            if (steps == 0)
                sys_snd_frame();

            const d64_game_state_t *gs = d64_game_state();
            if (gs->exit_seq_active && !exit_music_played) {
                exit_music_played = 1u;
                d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
                if (d64_music_available())
                    (void)d64_music_play("ENDLEVEL", 1, 1);
            }
            if (gs->level_complete) {
                const d64_ship_t *sh = &gs->players[0];
                uint32_t sh_bonus = (sh->shields > 0 ? (uint32_t)sh->shields * 10u : 0u) +
                                    (sh->energy > 0 ? (uint32_t)sh->energy * 5u : 0u);
                g_front.tally.level_index      = (uint16_t)gs->level_index;
                g_front.tally.robots_killed    = gs->robots_destroyed;
                g_front.tally.robots_total     = gs->robots_total;
                g_front.tally.hostages_rescued = gs->hostages_rescued;
                g_front.tally.hostages_total   = gs->hostages_total;
                g_front.tally.shields          = sh->shields;
                g_front.tally.energy           = sh->energy;
                g_front.tally.ticks            = gs->tick;
                g_front.tally.score_before     = sh->score;
                g_front.tally.bonus_score      = sh_bonus;
                g_front.tally.score_after      = sh->score + sh_bonus;

                carry_count = gs->player_count;
                memcpy(carry_ships, gs->players, sizeof(carry_ships));
                carry_ships[0].score = g_front.tally.score_after;

                const d64_manifest_hdr_t *mf = d64_res_manifest();
                uint32_t main_cnt = mf->main_level_count ? (uint32_t)mf->main_level_count : mf->level_count;
                g_front.tally_secret_exit = gs->secret_exit_taken;
                if (gs->secret_exit_taken) {
                    g_front.secret_return_level   = (uint8_t)gs->level_index;
                    g_front.secret_return_reactor = gs->reactor_destroyed;
                }

                if (gs->match.mode != D64_MODE_ANARCHY && gs->match.mode != D64_MODE_TEAM_ANARCHY) {
                    g_front.tally_unlocked_new = (uint8_t)d64_save_record_level_clear(
                        (uint8_t)gs->level_index,
                        g_front.tally.score_after,
                        gs->robots_destroyed,
                        gs->hostages_rescued,
                        gs->tick,
                        &carry_ships[0],
                        main_cnt);
                } else {
                    g_front.tally_unlocked_new = 0u;
                }

                leave_level_to_front(&split_active, D64_FRONT_OP_TALLY);
                in_game = 0;
                continue;
            }
            if (gs->game_over) {
                leave_level_to_front(&split_active, D64_FRONT_OP_GAMEOVER);
                in_game = 0;
                continue;
            }

            if (split_active)
                d64_render_frame_split(d64_res_level(), gs, NULL);
            else
                d64_render_frame_1p(d64_res_level(), gs, NULL);
        }
    }
}
