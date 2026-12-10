/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_RES_INTERNAL_H
#define D64_ENGINE_RES_INTERNAL_H

#include <stdint.h>
#include "d64/res.h"

enum {
    D64_LOAD_OP_LEVEL    = 0u,
    D64_LOAD_OP_UI       = 1u,
    D64_LOAD_OP_BRIEFING = 2u,
    D64_LOAD_OP_MESHES   = 3u,
    D64_LOAD_OP_SFX      = 4u,
    D64_LOAD_OP_SPRITES  = 5u,
    D64_LOAD_OP_ROBOTS   = 6u,
    D64_LOAD_OP_WEAPONS  = 7u,
    D64_LOAD_OP_OBJTEX   = 8u
};

/* Resident state shared between res.c (resident) and load_level.c (`load` unit). */
extern d64_filetable_t g_res_ftab;
extern d64_manifest_hdr_t g_res_manifest;
extern d64_level_view_t g_res_level;
extern d64_mesh_bank_t g_res_meshes;
extern d64_objtex_bank_t g_res_objtex;
extern d64_sprite_bank_t g_res_sprites;
extern d64_robot_bank_t g_res_robots;
extern d64_weapon_bank_t g_res_weapons;
extern const uint8_t *g_res_ui_pixels;
extern const uint16_t *g_res_ui_tlut;
extern uint16_t g_res_ui_w;
extern uint16_t g_res_ui_h;
extern const d64_brf_page_t *g_res_brf_pages;
extern uint32_t g_res_brf_count;
extern const uint8_t *g_res_sfx_base;
extern const d64_sfx_hdr_t *g_res_sfx_hdr;

#endif
