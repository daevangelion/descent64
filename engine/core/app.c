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

    if (sub_mode == 3u) {
        static const char *mode_names[SYS_DISPLAY_MODES] = {
            "320X240", "640X240", "640X400", "320X240 32B"
        };
        static const char *vi_names[3]     = { "OFF", "DEDITHER", "AA+DEDITHER" };
        static const char *dither_names[3] = { "OFF", "BAYER", "MAGIC" };
        static const char *pip_names[3]    = { "OFF", "MISSILE", "REAR+MSL" };
        static const char *labels[10] = {
            "RESOLUTION", "ASPECT", "TEX FILTER", "VI FILTER", "RDP DITHER",
            "RDP AA", "DEPTH FOG", "BLAST DECALS", "EMISSIVE GLOW", "PIP CAMERA"
        };
        const char *vals[10];
        vals[0] = sys_display_modes() > 1u
                      ? mode_names[sys_display_mode() % SYS_DISPLAY_MODES]
                      : "320X240 (4MB)";
        vals[1] = g_d64_opts.widescreen ? "16:9" : "4:3";
        vals[2] = g_d64_opts.tex_filter ? "BILINEAR" : "POINT";
        vals[3] = vi_names[g_d64_opts.vi_filter % 3u];
        vals[4] = dither_names[g_d64_opts.rdp_dither % 3u];
        vals[5] = g_d64_opts.rdp_aa ? "REDUCED" : "OFF";
        vals[6] = g_d64_opts.fog_on ? "ON" : "OFF";
        vals[7] = g_d64_opts.decals_on ? "ON" : "OFF";
        vals[8] = g_d64_opts.emissive_on ? "ON" : "OFF";
        vals[9] = pip_names[g_d64_opts.pip_mode % 3u];

        d64_gpu_2d_fill(34, 22, 252, 196, 0x1085u);
        d64_gpu_2d_fill(34, 22, 252, 2, 0x5295u);
        d64_gpu_2d_fill(34, 216, 252, 2, 0x0001u);
        d64_gpu_2d_fill(34, 22, 2, 196, 0x5295u);
        d64_gpu_2d_fill(284, 22, 2, 196, 0x0001u);
        d64_font_draw_centered(160, 30, 1, 0xffe1u, "VIDEO & RENDER");

        for (uint8_t i = 0u; i < 10u; ++i) {
            uint16_t col = (i == slot_cursor) ? 0xffe1u : 0xdedbu;
            int y = 46 + (int)i * 15;
            d64_snprintf(buf, sizeof(buf), "%s %s: %s",
                         (i == slot_cursor) ? ">" : " ", labels[i], vals[i]);
            d64_font_draw(46, y, 1, col, buf);
        }
        d64_font_draw_centered(160, 200, 1, 0x8c71u, "L/R/A: CHANGE   B: BACK");
        return;
    }

    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    const d64_game_state_t *pgs = d64_game_state();
    int box_y = is_d2 ? 14 : 22;
    int box_h = is_d2 ? 210 : 196;
    int step  = is_d2 ? 13 : 14;
    int y0    = box_y + 22;
    uint8_t abort_idx = is_d2 ? 11u : 9u;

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
        d64_snprintf(buf, sizeof(buf), "%s MUSIC: %s", cursor == 5 ? ">" : " ", d64_music_mode_label());
        d64_font_draw(84, y0 + 5 * step, 1, cursor == 5 ? 0xffe1u : 0xdedbu, buf);
    }
    d64_snprintf(buf, sizeof(buf), "%s SOUND FX: %s", cursor == 6 ? ">" : " ", g_d64_opts.sfx_on ? "ON" : "OFF");
    d64_font_draw(84, y0 + 6 * step, 1, cursor == 6 ? 0xffe1u : 0xdedbu, buf);
    d64_snprintf(buf, sizeof(buf), "%s INVERT PITCH: %s", cursor == 7 ? ">" : " ", g_d64_opts.invert_pitch ? "YES" : "NO");
    d64_font_draw(84, y0 + 7 * step, 1, cursor == 7 ? 0xffe1u : 0xdedbu, buf);
    d64_font_draw(84, y0 + 8 * step, 1, cursor == 8 ? 0x07ffu : 0xdedbu,
                  cursor == 8 ? "> VIDEO & RENDER" : "  VIDEO & RENDER");
    if (is_d2) {
        const d64_ship_t *p0 = pgs ? &pgs->players[0] : NULL;
        const char *hl_st = (p0 && (p0->d2_flags & D64_D2_HEADLIGHT))
                                ? ((p0->d2_flags & D64_D2_HEADLIGHT_ON) ? "ON" : "OFF")
                                : "--";
        d64_snprintf(buf, sizeof(buf), "%s HEADLIGHT: %s", cursor == 9 ? ">" : " ", hl_st);
        d64_font_draw(84, y0 + 9 * step, 1, cursor == 9 ? 0xffe1u : 0xdedbu, buf);
        d64_font_draw(84, y0 + 10 * step, 1, cursor == 10 ? 0x07ffu : 0xdedbu,
                      cursor == 10 ? "> CONVERT EN->SH" : "  CONVERT EN->SH");
    }
    d64_font_draw(84, y0 + (int)abort_idx * step, 1, cursor == abort_idx ? 0xf801u : 0xdedbu,
                  cursor == abort_idx ? "> ABORT TO MENU" : "  ABORT TO MENU");

    if (status_msg && status_msg[0])
        d64_font_draw_centered(160, box_y + box_h - 14, 1, status_col, status_msg);
}

#if defined(D64_PLAYTHROUGH) && D64_PLAYTHROUGH

static void run_playthrough(void)
{
    uint32_t pt_frame = 0u;
    uint32_t f;
    d64_match_t match;

    d64_render_set_interp(0u);

    /* 1. Title Screen (30 frames = 1.0 s @ 30 Hz). */
    code_loading_begin();
    code_load("front");
    code_loading_end();
    (void)code_call("front", D64_FRONT_OP_INIT << 16);
    g_front.screen = D64_FRONT_TITLE;
    log_printf("PT_MUSIC %lu DESCENT\n", (unsigned long)pt_frame);
    for (f = 0u; f < 30u; ++f) {
        d64_io_frame();
        code_frame(pt_frame + 1u);
        (void)code_call("front", D64_FRONT_OP_DRAW << 16);
        d64_gpu_finish();
        sys_shot("pt");
        pt_frame++;
    }

    /* 2. Briefing Screen with spinning 3D robot preview (75 frames = 2.5 s). */
    {
        uint32_t robot_bp = 0u;
        uint32_t bp;
        for (bp = 0u; g_front.brf_pages && bp < g_front.brf_count; ++bp) {
            if (g_front.brf_pages[bp].robot_id >= 0) {
                robot_bp = bp;
                break;
            }
        }
        g_front.screen       = D64_FRONT_BRIEFING;
        g_front.brf_instant  = 0u;
        g_front.brf_page     = (uint8_t)robot_bp;
        g_front.brf_end_page = (uint8_t)robot_bp;
        g_front.brf_chars    = 0u;
        g_front.brf_spin     = 0u;
        g_front.brf_ver++;
        memset(&g_front.cur_pad, 0, sizeof(g_front.cur_pad));
        log_printf("PT_MUSIC %lu BRIEFING\n", (unsigned long)pt_frame);
        for (f = 0u; f < 75u; ++f) {
            d64_io_frame();
            code_frame(pt_frame + 1u);
            memset(&g_front.cur_pad, 0, sizeof(g_front.cur_pad));
            (void)code_call("front", D64_FRONT_OP_UPDATE << 16);
            if (g_front.brf_chars < 4000u)
                g_front.brf_chars++;
            (void)code_call("front", D64_FRONT_OP_DRAW << 16);
            d64_gpu_finish();
            sys_shot("pt");
            pt_frame++;
        }
    }

    code_loading_begin();
    code_unload("front");
    code_loading_end();

    /* 3. Level 1 Gameplay (level_index = 0, difficulty = 0 Trainee, 1P solo live). */
    if (d64_res_load_level(0u) != 0)
        sys_error("playthrough: failed loading level 0");
    memset(&match, 0, sizeof(match));
    match.mode          = D64_MODE_SOLO;
    match.players       = 1u;
    match.local_players = 1u;
    match.difficulty    = 0u;
    match.flags         = 0u;
    d64_game_start_match(d64_res_level(), &match);

    code_loading_begin();
    code_load("test");
    code_loading_end();
    pt_frame = code_call("test", (3u << 24) | (pt_frame & 0xffffffu));
    code_loading_begin();
    code_unload("test");
    code_loading_end();

    /* 4. Mission Tally Screen (60 frames = 2.0 s). */
    {
        const d64_game_state_t *gs = d64_game_state();
        const d64_ship_t *sh = &gs->players[0];
        uint32_t sh_bonus = (sh->shields > 0 ? (uint32_t)sh->shields * 10u : 0u) +
                            (sh->energy > 0 ? (uint32_t)sh->energy * 5u : 0u);
        uint16_t kills = gs->robots_destroyed;
        uint32_t score = sh->score + sh_bonus;
        uint8_t complete = gs->level_complete ? 1u : 0u;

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
        g_front.tally.score_after      = score;
        g_front.tally_unlocked_new     = complete;
        g_front.tally_secret_exit      = 0u;

        d64_gpu_finish();
        d64_res_unload_level();
        code_loading_begin();
        code_load("front");
        code_loading_end();
        (void)code_call("front", D64_FRONT_OP_TALLY << 16);
        for (f = 0u; f < 60u; ++f) {
            d64_io_frame();
            code_frame(pt_frame + 1u);
            (void)code_call("front", D64_FRONT_OP_DRAW << 16);
            d64_gpu_finish();
            sys_shot("pt");
            pt_frame++;
        }
        code_loading_begin();
        code_unload("front");
        code_loading_end();

        log_printf("PLAYTHROUGH %s frames=%lu kills=%u score=%lu complete=%u\n",
                   complete ? "PASS" : "FAIL",
                   (unsigned long)pt_frame, (unsigned)kills,
                   (unsigned long)score, (unsigned)complete);
        log_flush();
        sys_quit(complete ? 0 : 1);
    }
}

#else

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

static void run_selftest(void)
{
    d64_render_set_interp(0u);
    /* 1. Verify `test` TLB code unit load -> call -> sd_wav check -> unload. */
    code_loading_begin();
    code_load("test");
    code_loading_end();
    uint32_t probe = code_call("test", 0x12345678u);
    if (probe != ((0x12345678u ^ 0x5a5a1234u) + 1u))
        sys_error("selftest: test unit returned %08lx", (unsigned long)probe);
    int sd_wav_ok = (int)code_call("test", 1u);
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
    code_loading_begin();
    code_load("test");
    code_loading_end();
    int suite_ok = (int)code_call("test", 2u);
    code_loading_begin();
    code_unload("test");
    code_loading_end();
    d64_render_set_interp(0u);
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

        /* Exercise RSP+RDP depth fog, magic-square dithering, and reduced AA on real hardware. */
        {
            d64_render_stats_t st_fx;
            d64_gpu_set_dither(2u);
            d64_gpu_set_aa(1);
            d64_gpu_set_fog(1);
            d64_render_frame_1p(lvl, gs, &st_fx);
            d64_gpu_finish();
            d64_gpu_set_fog(0);
            d64_gpu_set_aa(0);
            d64_gpu_set_dither(0u);
            log_printf("selftest-pak-fx: vis=%lu tris=%lu done_us=%lu\n",
                       (unsigned long)st_fx.vis_segs, (unsigned long)st_fx.gpu.triangles,
                       (unsigned long)st_fx.gpu.done_us);
        }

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

    int pass = midi_ok && sd_wav_ok && demo_ok && secrets_ok && suite_ok && (lvl->hdr->nsegs >= 16u) && (st.vis_segs >= 1u) &&
               (st.gpu.triangles >= 12u) && (gs->players[0].shots_fired >= 1u);
    log_printf("SELFTEST %s hash=%08lx mode=%s\n",
               pass ? "PASS" : "FAIL", (unsigned long)hash_1p,
               sys_display_modes() > 1u ? "8MB-PAK" : "4MB-STOCK");
    log_flush();
    sys_quit(pass ? 0 : 1);
}

#endif /* !D64_PLAYTHROUGH */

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

static void render_interactive_1p(const d64_level_view_t *lvl, const d64_game_state_t *gs)
{
    d64_render_stats_t local;
    d64_vis_set_t vis;
    int sw = (int)sys_display_width();
    int sh = (int)sys_display_height();
    d64_gpu_viewport_t vp = { 0, 0, (int16_t)sw, (int16_t)sh };
    uint16_t clear_col;
    d64_ship_t pip_cam;
    int pip_shot_idx = -1;
    uint16_t pip_bcol = 0u;
    const char *pip_lbl = NULL;

    memset(&local, 0, sizeof(local));
    memset(&vis, 0, sizeof(vis));
    clear_col = (gs && gs->exit_seq_active &&
                 (gs->exit_stage == D64_EXIT_OUTSIDE || gs->exit_stage == D64_EXIT_STOPPED))
                    ? 0x0001u
                    : 0x0841u;

    if (gs && !gs->exit_seq_active && g_d64_opts.pip_mode >= 1u) {
        int guided_idx = -1;
        int homing_idx = -1;
        uint16_t best_ttl = 0u;
        for (unsigned i = 0u; i < D64_MAX_SHOTS; ++i) {
            const d64_shot_t *shot = &gs->shots[i];
            if (!shot->active || shot->owner != 0u)
                continue;
            if (shot->kind == D64_SHOT_GUIDED) {
                guided_idx = (int)i;
                break;
            }
            if (shot->kind == D64_SHOT_HOMING || shot->kind == D64_SHOT_MEGA ||
                shot->kind == D64_SHOT_MERCURY) {
                if (homing_idx < 0 || shot->ttl > best_ttl) {
                    homing_idx = (int)i;
                    best_ttl   = shot->ttl;
                }
            }
        }
        pip_shot_idx = (guided_idx >= 0) ? guided_idx : homing_idx;
        if (pip_shot_idx >= 0) {
            const d64_shot_t *shot = &gs->shots[pip_shot_idx];
            memset(&pip_cam, 0, sizeof(pip_cam));
            pip_cam.pos   = shot->pos;
            pip_cam.vel   = shot->vel;
            pip_cam.seg   = shot->seg;
            pip_cam.alive = 1u;
            if (shot->vel.x != 0 || shot->vel.y != 0 || shot->vel.z != 0)
                d64_mat3_from_fwd(&pip_cam.orient, shot->vel);
            else
                pip_cam.orient = gs->players[0].orient;
            if (shot->kind == D64_SHOT_GUIDED) {
                pip_bcol = 0x2fe9u;
                pip_lbl  = "GUIDED";
            } else if (shot->kind == D64_SHOT_MEGA) {
                pip_bcol = 0xfba1u;
                pip_lbl  = "MEGA";
            } else if (shot->kind == D64_SHOT_MERCURY) {
                pip_bcol = 0xffe1u;
                pip_lbl  = "MERCURY";
            } else {
                pip_bcol = 0xffe1u;
                pip_lbl  = "HOMING";
            }
        } else if (g_d64_opts.pip_mode == 2u && gs->players[0].alive) {
            const d64_ship_t *p0 = &gs->players[0];
            memset(&pip_cam, 0, sizeof(pip_cam));
            pip_cam.pos      = p0->pos;
            pip_cam.seg      = p0->seg;
            pip_cam.alive    = 1u;
            pip_cam.orient.f = (d64_vec3){ -p0->orient.f.x, -p0->orient.f.y, -p0->orient.f.z };
            pip_cam.orient.r = (d64_vec3){ -p0->orient.r.x, -p0->orient.r.y, -p0->orient.r.z };
            pip_cam.orient.u = p0->orient.u;
            pip_bcol         = 0x07ffu;
            pip_lbl          = "REAR";
        }
    }

    d64_gpu_frame_begin(clear_col, 1);
    d64_render_view(lvl, gs, 0u, &vp, &vis);
    local.vis_segs = vis.count;
    local.portals_culled = vis.portals_culled;

    if (pip_lbl != NULL) {
        d64_gpu_viewport_t pip_vp;
        pip_vp.x = (int16_t)((216 * sw) / (int)D64_WIDTH);
        pip_vp.y = (int16_t)((22  * sh) / (int)D64_HEIGHT);
        pip_vp.w = (int16_t)((96  * sw) / (int)D64_WIDTH);
        pip_vp.h = (int16_t)((64  * sh) / (int)D64_HEIGHT);
        d64_gpu_clear_rect(216, 22, 96, 64, 0x0001u, 1, 1);
        d64_render_set_pip_pass(1);
        d64_render_set_pip_shot(pip_shot_idx);
        d64_render_world_ex(lvl, gs, &pip_cam, &pip_vp, NULL);
        d64_render_set_pip_shot(-1);
        d64_render_set_pip_pass(0);
    }

    d64_render_hud_1p(gs, &local);

    if (pip_lbl != NULL) {
        d64_gpu_2d_fill(215, 21, 98, 1, pip_bcol);
        d64_gpu_2d_fill(215, 86, 98, 1, pip_bcol);
        d64_gpu_2d_fill(215, 21, 1, 66, pip_bcol);
        d64_gpu_2d_fill(312, 21, 1, 66, pip_bcol);
        if (pip_shot_idx >= 0) {
            d64_gpu_2d_fill(260, 54, 3, 1, pip_bcol);
            d64_gpu_2d_fill(266, 54, 3, 1, pip_bcol);
            d64_gpu_2d_fill(264, 50, 1, 3, pip_bcol);
            d64_gpu_2d_fill(264, 56, 1, 3, pip_bcol);
        }
        d64_font_draw(218, 23, 1, pip_bcol, pip_lbl);
    }

    d64_gpu_frame_end(&local.gpu);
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
    d64_gpu_set_filter(g_d64_opts.tex_filter);
    d64_gpu_set_dither(g_d64_opts.rdp_dither);
    d64_gpu_set_aa(g_d64_opts.rdp_aa);
    d64_gpu_set_fog(g_d64_opts.fog_on);
    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);

    const uint8_t *sfx_base = NULL;
    const d64_sfx_hdr_t *sfx_hdr = NULL;
    (void)d64_res_load_sfx(&sfx_base, &sfx_hdr);
    sys_snd_init(sfx_base, sfx_hdr);

    if (selftest) {
#if defined(D64_PLAYTHROUGH) && D64_PLAYTHROUGH
        run_playthrough();
#else
        run_selftest();
#endif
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

    if (sys_display_modes() > 1u) {
        uint8_t saved_dm = d64_save_saved_display_mode();
        if (saved_dm > 0u && saved_dm < sys_display_modes())
            sys_display_set(saved_dm);
    }
    if (g_d64_opts.vi_filter > 0u)
        sys_display_set_filter(g_d64_opts.vi_filter);

    code_loading_begin();
    code_load("front");
    code_loading_end();
    (void)code_call("front", D64_FRONT_OP_INIT << 16);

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
                } else if (pause_sub == 3u) {
                    if (p1_pressed & D64_BTN_D_UP)
                        pause_slot_cursor = (uint8_t)((pause_slot_cursor + 9u) % 10u);
                    if (p1_pressed & D64_BTN_D_DOWN)
                        pause_slot_cursor = (uint8_t)((pause_slot_cursor + 1u) % 10u);
                    if (p1_pressed & D64_BTN_B)
                        pause_sub = 0u;
                    if (p1_pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT | D64_BTN_A)) {
                        int dir = (p1_pressed & D64_BTN_D_LEFT) ? -1 : 1;
                        int changed = 0;
                        switch (pause_slot_cursor) {
                        case 0u:
                            if (sys_display_modes() > 1u) {
                                unsigned nm = sys_display_modes();
                                unsigned cur_m = sys_display_mode();
                                unsigned next_m = (unsigned)(((int)cur_m + dir + (int)nm) % (int)nm);
                                sys_display_set(next_m);
                                g_front.display_mode = (uint8_t)sys_display_mode();
                                changed = 1;
                            }
                            break;
                        case 1u:
                            g_d64_opts.widescreen ^= 1u;
                            changed = 1;
                            break;
                        case 2u:
                            g_d64_opts.tex_filter ^= 1u;
                            d64_gpu_set_filter(g_d64_opts.tex_filter);
                            changed = 1;
                            break;
                        case 3u:
                            g_d64_opts.vi_filter = (uint8_t)(((int)g_d64_opts.vi_filter + dir + 3) % 3);
                            sys_display_set_filter(g_d64_opts.vi_filter);
                            changed = 1;
                            break;
                        case 4u:
                            g_d64_opts.rdp_dither = (uint8_t)(((int)g_d64_opts.rdp_dither + dir + 3) % 3);
                            d64_gpu_set_dither(g_d64_opts.rdp_dither);
                            changed = 1;
                            break;
                        case 5u:
                            g_d64_opts.rdp_aa ^= 1u;
                            d64_gpu_set_aa(g_d64_opts.rdp_aa);
                            changed = 1;
                            break;
                        case 6u:
                            g_d64_opts.fog_on ^= 1u;
                            d64_gpu_set_fog(g_d64_opts.fog_on);
                            changed = 1;
                            break;
                        case 7u:
                            g_d64_opts.decals_on ^= 1u;
                            changed = 1;
                            break;
                        case 8u:
                            g_d64_opts.emissive_on ^= 1u;
                            changed = 1;
                            break;
                        case 9u:
                            g_d64_opts.pip_mode = (uint8_t)(((int)g_d64_opts.pip_mode + dir + 3) % 3);
                            changed = 1;
                            break;
                        default:
                            break;
                        }
                        if (changed)
                            d64_save_sync_options((uint8_t)sys_display_mode());
                    }
                } else {
                    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
                    uint8_t nitems = is_d2 ? 12u : 10u;
                    uint8_t abort_idx = is_d2 ? 11u : 9u;
                    if (p1_pressed & D64_BTN_D_UP)   pause_cursor = (uint8_t)((pause_cursor + nitems - 1u) % nitems);
                    if (p1_pressed & D64_BTN_D_DOWN) pause_cursor = (uint8_t)((pause_cursor + 1u) % nitems);
                    if (p1_pressed & D64_BTN_B)      paused = 0;
                    if (p1_pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT)) {
                        int dir = (p1_pressed & D64_BTN_D_LEFT) ? -1 : 1;
                        if (pause_cursor == 5u) {
                            d64_music_cycle_mode(dir);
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
                            d64_music_cycle_mode(1);
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 6u) {
                            g_d64_opts.sfx_on ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 7u) {
                            g_d64_opts.invert_pitch ^= 1u;
                            d64_save_sync_options((uint8_t)sys_display_mode());
                        } else if (pause_cursor == 8u) {
                            pause_sub = 3u;
                            pause_slot_cursor = 0u;
                        } else if (is_d2 && pause_cursor == 9u) {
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
                        } else if (is_d2 && pause_cursor == 10u) {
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
                d64_render_set_interp(0u);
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

            if (!split_active && !d64_game_state()->exit_seq_active &&
                (p1.buttons & D64_BTN_L) && (p1_pressed & D64_BTN_C_DOWN)) {
                g_d64_opts.pip_mode = (g_d64_opts.pip_mode == 2u) ? 1u : 2u;
                d64_game_notify((g_d64_opts.pip_mode == 2u) ? "REAR VIEW ON" : "REAR VIEW OFF");
                d64_save_sync_options((uint8_t)sys_display_mode());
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

            {
                uint32_t iq8 = (accum_us < D64_TICK_US) ? ((accum_us * 256u) / D64_TICK_US) : 255u;
                d64_render_set_interp((uint8_t)iq8);
            }
            if (split_active)
                d64_render_frame_split(d64_res_level(), gs, NULL);
            else
                render_interactive_1p(d64_res_level(), gs);
        }
    }
}
