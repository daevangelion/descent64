/* SPDX-License-Identifier: MIT */
#ifndef D64_RES_H
#define D64_RES_H

#include <stdint.h>
#include "d64/pack.h"

typedef struct {
    const uint8_t *bytes;
    uint32_t count;
    uint32_t cart_size;
} d64_filetable_t;

typedef struct {
    uint32_t id;
    uint32_t offset;
    uint32_t size;
    uint32_t crc;
} d64_file_t;

typedef struct {
    const d64_lvl_hdr_t     *hdr;
    const d64_seg_t         *segs;
    const d64_seg_batch_t   *batches;
    const d64_gpu_part_t    *parts;
    const d64_gpu_vtx_t     *verts;
    const uint8_t           *indices;
    const d64_portal_t      *portals;
    const d64_coll_tri_t    *coll;
    const d64_entity_spawn_t *robots;
    const d64_entity_spawn_t *items;
    const d64_door_spawn_t  *doors;
    const d64_matcen_spawn_t *matcens;
    const d64_panel_t       *panels;
    const d64_trig_spawn_t  *triggers;
    const d64_tex_hdr_t     *tex_hdr;
    const d64_tex_entry_t   *tex_entries;
    const uint8_t           *tex_base;
    uint16_t                 level_index;
    int                      loaded;
} d64_level_view_t;

typedef struct {
    const d64_mesh_hdr_t       *hdr;
    const d64_mesh_entry_t     *entries;
    const d64_gpu_part_t       *parts;
    const d64_mesh_part_meta_t *part_meta;
    const d64_gpu_vtx_t        *verts;
    const uint8_t              *indices;
    const d64_mesh_rig_t       *rigs;
    int                         loaded;
} d64_mesh_bank_t;

typedef struct {
    const d64_tex_hdr_t   *hdr;
    const d64_tex_entry_t *entries;
    const uint8_t         *base;
    int                    loaded;
} d64_objtex_bank_t;

typedef struct {
    const d64_spr_hdr_t   *hdr;
    const d64_spr_slot_t  *slots;
    const d64_spr_entry_t *entries;
    const uint8_t         *base;
    int                    loaded;
} d64_sprite_bank_t;

typedef struct {
    const d64_rob_hdr_t   *hdr;
    const d64_rob_def_t   *defs;
    const d64_rob_joint_t *joints;
    int                    loaded;
} d64_robot_bank_t;

typedef struct {
    const d64_wpn_hdr_t *hdr;
    const d64_wpn_def_t *defs;
    int                  loaded;
} d64_weapon_bank_t;

uint16_t d64_be16(const uint8_t *p);
uint32_t d64_be32(const uint8_t *p);
uint32_t d64_crc32(uint32_t crc, const uint8_t *p, uint32_t n);

int d64_filetable_open(d64_filetable_t *t, const uint8_t *p, uint32_t n);
int d64_file_find(const d64_filetable_t *t, uint32_t id, d64_file_t *out);

void d64_res_init(void);
const d64_manifest_hdr_t *d64_res_manifest(void);
const d64_level_view_t *d64_res_level(void);
const d64_mesh_bank_t *d64_res_meshes(void);
const d64_objtex_bank_t *d64_res_objtex(void);
const d64_sprite_bank_t *d64_res_sprites(void);
const d64_robot_bank_t *d64_res_robot_defs(void);
const d64_weapon_bank_t *d64_res_weapons(void);
int d64_res_find(uint32_t file_id, d64_file_t *out);

/* Load level via `load` TLB code unit (resets level/tex pools first). */
int d64_res_load_level(uint32_t level_index);
void d64_res_unload_level(void);

/* Load a UI backdrop or briefing into borrowed `tex` pool (only when no level resident). */
int d64_res_load_ui_backdrop(uint32_t ui_idx, const uint8_t **pixels, const uint16_t **tlut,
                             uint16_t *w, uint16_t *h);
const d64_brf_page_t *d64_res_load_briefing(uint32_t *out_pages);

/* Audio bank (loaded once into audio pool). */
int d64_res_load_sfx(const uint8_t **base_out, const d64_sfx_hdr_t **hdr_out);

/* Material lookup for current level & persistent POF object texture bank. */
void d64_res_material(uint16_t material_id, d64_gpu_material_t *out);
void d64_res_material_anim(uint16_t material_id, uint32_t tick, d64_gpu_material_t *out);
void d64_res_obj_material(uint16_t tex_id, d64_gpu_material_t *out);

#endif
