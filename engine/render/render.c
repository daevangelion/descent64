/* SPDX-License-Identifier: MIT */
/* Native N64 RSP 3D mine + entity renderer & Descent 1 HUD. */
#include <string.h>
#include "d64/code.h"
#include "d64/fixed.h"
#include "d64/gpu.h"
#include "d64/limits.h"
#include "engine/core/fmt.h"
#include "engine/core/sys.h"
#include "engine/render/render.h"
#include "engine/ui/font.h"

const d64_level_view_t *g_split_lvl;
const d64_game_state_t *g_split_gs;
d64_render_stats_t g_split_stats;

static d64_vis_set_t s_vis;
static uint8_t s_seg_vis_flags[D64_MAX_SEGS];
static uint8_t s_interp_q8;
static uint8_t s_pip_pass;
static int     s_pip_skip_shot = -1;

void d64_render_set_interp(uint8_t q8)
{
    s_interp_q8 = q8;
}

void d64_render_set_pip_pass(int is_pip)
{
    s_pip_pass = is_pip ? 1u : 0u;
}

int d64_render_is_pip_pass(void)
{
    return (int)s_pip_pass;
}

void d64_render_set_pip_shot(int shot_idx)
{
    s_pip_skip_shot = shot_idx;
}

static d64_vec3 interp_vel_pos(d64_vec3 pos, d64_vec3 vel)
{
    if (s_interp_q8 == 0u)
        return pos;
    int32_t q = (int32_t)s_interp_q8;
    return (d64_vec3){
        pos.x + (d64_fix)((((int64_t)(vel.x / 30)) * q) >> 8),
        pos.y + (d64_fix)((((int64_t)(vel.y / 30)) * q) >> 8),
        pos.z + (d64_fix)((((int64_t)(vel.z / 30)) * q) >> 8)
    };
}

/* Static 16-byte-aligned camera-facing billboard quad (Q13.3: +/-36 => +/-4.5 world units). */
static const d64_gpu_vtx_t s_bboard_verts[4] __attribute__((aligned(16))) = {
    { -36,  36, 0, 0,   0,   0, 0xffffu, 0xffffu },
    {  36,  36, 0, 0, 992,   0, 0xffffu, 0xffffu },
    {  36, -36, 0, 0, 992, 992, 0xffffu, 0xffffu },
    { -36, -36, 0, 0,   0, 992, 0xffffu, 0xffffu }
};
/* Large camera-facing billboard quad (+/-256 units at shift=0, for Earth/Sun & giant exit blast). */
static const d64_gpu_vtx_t s_sky_verts[4] __attribute__((aligned(16))) = {
    { -256,  256, 0, 0,    0,    0, 0xffffu, 0xffffu },
    {  256,  256, 0, 0, 1008,    0, 0xffffu, 0xffffu },
    {  256, -256, 0, 0, 1008, 1008, 0xffffu, 0xffffu },
    { -256, -256, 0, 0,    0, 1008, 0xffffu, 0xffffu }
};
/* Charcoal-tinted quad (+/-48 Q13.3 = +/-6.0 world units) for wall blast scorch decals. */
static const d64_gpu_vtx_t s_decal_verts[4] __attribute__((aligned(16))) = {
    { -48,  48, 0, 0,   0,   0, 0x1816u, 0x14ffu },
    {  48,  48, 0, 0, 992,   0, 0x1816u, 0x14ffu },
    {  48, -48, 0, 0, 992, 992, 0x1816u, 0x14ffu },
    { -48, -48, 0, 0,   0, 992, 0x1816u, 0x14ffu }
};
static const d64_gpu_part_t s_bboard_parts[1] __attribute__((aligned(16))) = {
    { 0u, 4u, 0u, 2u }
};
static const uint8_t s_bboard_idx[8] __attribute__((aligned(16))) = {
    0u, 1u, 2u, 0u, 2u, 3u, 0u, 0u
};

static d64_vec3 world_to_cam_pos(const d64_ship_t *cam, d64_vec3 world)
{
    d64_vec3 d = { world.x - cam->pos.x, world.y - cam->pos.y, world.z - cam->pos.z };
    return (d64_vec3){
        d64_vec3_dot(d, cam->orient.r),
        d64_vec3_dot(d, cam->orient.u),
        d64_vec3_dot(d, cam->orient.f)
    };
}

static d64_mat3 mat3_mul_cam(const d64_mat3 *cam_rot, const d64_mat3 *obj_rot)
{
    d64_mat3 out;
    /* R_cam * R_obj^T: maps object local (r, u, f) -> world -> camera space. */
    out.r.x = d64_vec3_dot(cam_rot->r, obj_rot->r);
    out.r.y = d64_vec3_dot(cam_rot->r, obj_rot->u);
    out.r.z = d64_vec3_dot(cam_rot->r, obj_rot->f);
    out.u.x = d64_vec3_dot(cam_rot->u, obj_rot->r);
    out.u.y = d64_vec3_dot(cam_rot->u, obj_rot->u);
    out.u.z = d64_vec3_dot(cam_rot->u, obj_rot->f);
    out.f.x = d64_vec3_dot(cam_rot->f, obj_rot->r);
    out.f.y = d64_vec3_dot(cam_rot->f, obj_rot->u);
    out.f.z = d64_vec3_dot(cam_rot->f, obj_rot->f);
    return out;
}

static void mat3_from_pbh(d64_mat3 *m, int16_t p, int16_t b, int16_t h)
{
    d64_fix sp = d64_sin(p), cp = d64_cos(p);
    d64_fix sb = d64_sin(b), cb = d64_cos(b);
    d64_fix sh = d64_sin(h), ch = d64_cos(h);
    d64_fix spsb = d64_fix_mul(sp, sb);
    d64_fix spcb = d64_fix_mul(sp, cb);
    m->r.x = d64_fix_mul(cb, ch) + d64_fix_mul(spsb, sh);
    m->r.y = d64_fix_mul(sb, cp);
    m->r.z = d64_fix_mul(spsb, ch) - d64_fix_mul(cb, sh);
    m->u.x = d64_fix_mul(spcb, sh) - d64_fix_mul(sb, ch);
    m->u.y = d64_fix_mul(cb, cp);
    m->u.z = d64_fix_mul(sb, sh) + d64_fix_mul(spcb, ch);
    m->f.x = d64_fix_mul(sh, cp);
    m->f.y = -sp;
    m->f.z = d64_fix_mul(ch, cp);
}

static void draw_mesh_posed_ex(const d64_mesh_bank_t *mb, unsigned mesh_id,
                               int submodel_filter, const d64_gpu_xform_t *xf,
                               const int16_t angles[10][3],
                               uint16_t tint5551, uint8_t extra_flags,
                               int force_flat)
{
    if (!mb || !mb->loaded || !xf || mesh_id >= mb->hdr->count)
        return;
    const d64_mesh_entry_t *e = &mb->entries[mesh_id];
    if (e->part_count == 0u)
        return;

    int articulated = (submodel_filter < 0 && e->rig_idx != 0xffu &&
                       mb->rigs != NULL && e->rig_idx < mb->hdr->nrigs);
    d64_vec3 sm_pos[10];
    d64_mat3 sm_rot[10];
    uint8_t last_sm = 0xffu;

    if (articulated) {
        const d64_mesh_rig_t *rig = &mb->rigs[e->rig_idx];
        uint8_t nsub = e->n_submodels;
        uint8_t done[10];
        if (nsub < 1u) nsub = 1u;
        if (nsub > 10u) nsub = 10u;
        memset(done, 0, sizeof(done));
        sm_rot[0] = xf->rot;
        sm_pos[0] = xf->pos;
        if (rig->offset[0][0] || rig->offset[0][1] || rig->offset[0][2]) {
            d64_vec3 o0 = { (d64_fix)((int32_t)rig->offset[0][0] << 13),
                            (d64_fix)((int32_t)rig->offset[0][1] << 13),
                            (d64_fix)((int32_t)rig->offset[0][2] << 13) };
            sm_pos[0].x += d64_vec3_dot(xf->rot.r, o0);
            sm_pos[0].y += d64_vec3_dot(xf->rot.u, o0);
            sm_pos[0].z += d64_vec3_dot(xf->rot.f, o0);
        }
        done[0] = 1u;
        for (uint8_t pass = 0u; pass < nsub; ++pass) {
            int progress = 0;
            for (uint8_t sm = 1u; sm < nsub; ++sm) {
                uint8_t par;
                d64_vec3 off;
                if (done[sm]) continue;
                par = rig->parent[sm];
                if (par >= nsub) par = 0u;
                if (!done[par]) continue;
                off.x = (d64_fix)((int32_t)rig->offset[sm][0] << 13);
                off.y = (d64_fix)((int32_t)rig->offset[sm][1] << 13);
                off.z = (d64_fix)((int32_t)rig->offset[sm][2] << 13);
                sm_pos[sm].x = sm_pos[par].x + d64_vec3_dot(sm_rot[par].r, off);
                sm_pos[sm].y = sm_pos[par].y + d64_vec3_dot(sm_rot[par].u, off);
                sm_pos[sm].z = sm_pos[par].z + d64_vec3_dot(sm_rot[par].f, off);
                if (angles && (angles[sm][0] || angles[sm][1] || angles[sm][2])) {
                    d64_mat3 loc;
                    mat3_from_pbh(&loc, angles[sm][0], angles[sm][1], angles[sm][2]);
                    sm_rot[sm] = mat3_mul_cam(&sm_rot[par], &loc);
                } else {
                    sm_rot[sm] = sm_rot[par];
                }
                done[sm] = 1u;
                progress = 1;
            }
            if (!progress) break;
        }
        for (uint8_t sm = 1u; sm < nsub; ++sm) {
            if (!done[sm]) {
                sm_pos[sm] = sm_pos[0];
                sm_rot[sm] = sm_rot[0];
            }
        }
    } else {
        d64_gpu_xform(xf);
    }

    uint32_t start = e->part_first;
    uint32_t end   = start + e->part_count;
    uint32_t pi    = start;
    while (pi < end) {
        if (submodel_filter >= 0 && (int)mb->part_meta[pi].submodel != submodel_filter) {
            pi++;
            continue;
        }
        uint16_t tex_id = mb->part_meta[pi].tex_id;
        uint8_t  sm     = mb->part_meta[pi].submodel;
        uint32_t run    = 1u;
        while (pi + run < end) {
            if (!force_flat && mb->part_meta[pi + run].tex_id != tex_id)
                break;
            if (articulated && mb->part_meta[pi + run].submodel != sm)
                break;
            if (submodel_filter >= 0 && (int)mb->part_meta[pi + run].submodel != submodel_filter)
                break;
            run++;
        }

        if (articulated) {
            uint8_t sidx = (sm < 10u) ? sm : 0u;
            if (sidx != last_sm) {
                d64_gpu_xform_t sxf;
                sxf.rot   = sm_rot[sidx];
                sxf.pos   = sm_pos[sidx];
                sxf.shift = xf->shift;
                d64_gpu_xform(&sxf);
                last_sm = sidx;
            }
        }

        d64_gpu_material_t mat;
        if (force_flat || tex_id == 0xffffu) {
            memset(&mat, 0, sizeof(mat));
            mat.format = D64_GPU_FLAT;
            mat.flags  = (uint8_t)(D64_GPU_TWO_SIDED | extra_flags);
            mat.flat   = tint5551 ? tint5551 : e->flat_color;
        } else {
            d64_res_obj_material(tex_id, &mat);
            mat.flags |= (uint8_t)(D64_GPU_TWO_SIDED | extra_flags);
        }
        d64_gpu_material(&mat);
        d64_gpu_mesh(mb->verts, &mb->parts[pi], run, mb->indices);
        pi += run;
    }
}

void d64_render_draw_mesh_submodel(const d64_mesh_bank_t *mb, unsigned mesh_id,
                                   int submodel_filter, const d64_gpu_xform_t *xf,
                                   uint16_t tint5551)
{
    draw_mesh_posed_ex(mb, mesh_id, submodel_filter, xf, NULL, tint5551, 0u, 0);
}

static void draw_entity_mesh_flags(const d64_mesh_bank_t *mb, unsigned mesh_id,
                                   int submodel_filter, const d64_ship_t *cam,
                                   d64_vec3 world_pos, const d64_mat3 *obj_rot,
                                   uint16_t tint5551, uint8_t extra_flags)
{
    if (!mb || !mb->loaded || mesh_id >= mb->hdr->count)
        return;
    const d64_mesh_entry_t *e = &mb->entries[mesh_id];
    d64_gpu_xform_t xf;
    xf.rot   = obj_rot ? mat3_mul_cam(&cam->orient, obj_rot) : cam->orient;
    xf.pos   = world_to_cam_pos(cam, world_pos);
    xf.shift = (int32_t)e->shift;
    draw_mesh_posed_ex(mb, mesh_id, submodel_filter, &xf, NULL, tint5551, extra_flags, 0);
}

static void draw_entity_mesh_posed_ex(const d64_mesh_bank_t *mb, unsigned mesh_id,
                                      const d64_ship_t *cam, d64_vec3 world_pos,
                                      const d64_mat3 *obj_rot, const int16_t angles[10][3],
                                      uint16_t tint5551, uint8_t extra_flags,
                                      int force_flat)
{
    if (!mb || !mb->loaded || mesh_id >= mb->hdr->count)
        return;
    const d64_mesh_entry_t *e = &mb->entries[mesh_id];
    d64_gpu_xform_t xf;
    xf.rot   = obj_rot ? mat3_mul_cam(&cam->orient, obj_rot) : cam->orient;
    xf.pos   = world_to_cam_pos(cam, world_pos);
    xf.shift = (int32_t)e->shift;
    draw_mesh_posed_ex(mb, mesh_id, -1, &xf, angles, tint5551, extra_flags, force_flat);
}

static void draw_entity_mesh_submodel(const d64_mesh_bank_t *mb, unsigned mesh_id,
                                      int submodel_filter, const d64_ship_t *cam,
                                      d64_vec3 world_pos, const d64_mat3 *obj_rot,
                                      uint16_t tint5551)
{
    draw_entity_mesh_flags(mb, mesh_id, submodel_filter, cam, world_pos, obj_rot, tint5551, 0u);
}

static void draw_entity_mesh(const d64_mesh_bank_t *mb, unsigned mesh_id,
                             const d64_ship_t *cam, d64_vec3 world_pos,
                             const d64_mat3 *obj_rot, uint16_t tint5551)
{
    draw_entity_mesh_flags(mb, mesh_id, -1, cam, world_pos, obj_rot, tint5551, 0u);
}

static void draw_sprite_billboard_ex(const d64_sprite_bank_t *sb, unsigned slot,
                                     unsigned frame_idx, const d64_ship_t *cam,
                                     d64_vec3 world_pos, int32_t shift, d64_fix scale,
                                     uint8_t extra_flags)
{
    if (!sb || !sb->loaded || slot >= sb->hdr->count || sb->hdr->nframes == 0u)
        return;
    const d64_spr_slot_t *sl = &sb->slots[slot];
    uint32_t fi = (uint32_t)sl->frame_first +
                  (sl->frame_count > 1u ? (frame_idx % (uint32_t)sl->frame_count) : 0u);
    if (fi >= sb->hdr->nframes)
        fi = 0u;
    const d64_spr_entry_t *e = &sb->entries[fi];
    d64_gpu_material_t mat;
    memset(&mat, 0, sizeof(mat));
    mat.texels = sb->base + e->texel_off;
    mat.tlut   = sb->base + e->tlut_off;
    mat.width  = e->width;
    mat.height = e->height;
    mat.format = e->format;
    mat.flags  = (uint8_t)(e->flags | D64_GPU_TWO_SIDED | extra_flags);
    mat.flat   = e->avg_color;
    d64_gpu_material(&mat);

    d64_gpu_xform_t xf;
    d64_mat3_identity(&xf.rot); /* Camera-facing billboard! */
    xf.rot.r.x = scale;
    xf.rot.u.y = scale;
    xf.pos     = world_to_cam_pos(cam, world_pos);
    xf.shift   = shift;
    d64_gpu_xform(&xf);
    d64_gpu_mesh(s_bboard_verts, s_bboard_parts, 1u, s_bboard_idx);
}

static void draw_sprite_billboard_scaled(const d64_sprite_bank_t *sb, unsigned slot,
                                         unsigned frame_idx, const d64_ship_t *cam,
                                         d64_vec3 world_pos, int32_t shift, d64_fix scale)
{
    draw_sprite_billboard_ex(sb, slot, frame_idx, cam, world_pos, shift, scale, 0u);
}

static unsigned spr_slot_or(const d64_sprite_bank_t *sb, unsigned d2_slot, unsigned fallback_slot)
{
    return (sb && sb->loaded && sb->hdr && d2_slot < sb->hdr->count) ? d2_slot : fallback_slot;
}

static unsigned spr_anim_frame(const d64_sprite_bank_t *sb, unsigned slot, uint32_t step)
{
    if (sb && sb->loaded && sb->hdr && slot < sb->hdr->count) {
        unsigned fc = sb->slots[slot].frame_count;
        if (fc > 1u)
            return (unsigned)(step % fc);
    }
    return 0u;
}

static unsigned item_to_spr_slot(const d64_sprite_bank_t *sb, uint8_t ent_type, uint8_t id)
{
    if (ent_type == D64_ENT_HOSTAGE)
        return D64_SPR_HOSTAGE;
    switch (id) {
    case 0u:  return D64_SPR_LIFE;
    case 1u:  return D64_SPR_ENERGY;
    case 2u:  return D64_SPR_SHIELD;
    case 3u:  return D64_SPR_LASER;
    case 4u:  return D64_SPR_KEY_BLUE;
    case 5u:  return D64_SPR_KEY_RED;
    case 6u:  return D64_SPR_KEY_GOLD;
    case 10u: return D64_SPR_CONC1;
    case 11u: return D64_SPR_CONC4;
    case 12u: return D64_SPR_QUAD;
    case 13u: return D64_SPR_VULCAN;
    case 14u: return D64_SPR_SPREAD;
    case 15u: return D64_SPR_PLASMA;
    case 16u: return D64_SPR_FUSION;
    case 17u: return D64_SPR_PROX;
    case 18u: return D64_SPR_HOMING1;
    case 19u: return D64_SPR_HOMING4;
    case 20u: return D64_SPR_SMART;
    case 21u: return D64_SPR_MEGA;
    case 22u: return D64_SPR_VAMMO;
    case 23u: return D64_SPR_CLOAK;
    case 25u: return D64_SPR_INVULN;
    /* Descent 2 powerups (28..45, docs/specs/d2-gameplay.md) */
    case 28u: return spr_slot_or(sb, D64_SPR_D2_GAUSS,       D64_SPR_VULCAN);
    case 29u: return spr_slot_or(sb, D64_SPR_D2_HELIX,       D64_SPR_SPREAD);
    case 30u: return spr_slot_or(sb, D64_SPR_D2_PHOENIX,     D64_SPR_PLASMA);
    case 31u: return spr_slot_or(sb, D64_SPR_D2_OMEGA,       D64_SPR_FUSION);
    case 32u: return spr_slot_or(sb, D64_SPR_D2_SUPER_LASER, D64_SPR_LASER);
    case 33u: return spr_slot_or(sb, D64_SPR_D2_FULL_MAP,    D64_SPR_SHIELD);
    case 34u: return spr_slot_or(sb, D64_SPR_D2_CONVERTER,   D64_SPR_ENERGY);
    case 35u: return spr_slot_or(sb, D64_SPR_D2_AMMO_RACK,   D64_SPR_VAMMO);
    case 36u: return spr_slot_or(sb, D64_SPR_D2_AFTERBURNER, D64_SPR_ENERGY);
    case 37u: return spr_slot_or(sb, D64_SPR_D2_HEADLIGHT,   D64_SPR_INVULN);
    case 38u: return spr_slot_or(sb, D64_SPR_D2_FLASH1,      D64_SPR_CONC1);
    case 39u: return spr_slot_or(sb, D64_SPR_D2_FLASH4,      D64_SPR_CONC4);
    case 40u: return spr_slot_or(sb, D64_SPR_D2_GUIDED1,     D64_SPR_HOMING1);
    case 41u: return spr_slot_or(sb, D64_SPR_D2_GUIDED4,     D64_SPR_HOMING4);
    case 42u: return spr_slot_or(sb, D64_SPR_D2_SMART_MINE4, D64_SPR_PROX);
    case 43u: return spr_slot_or(sb, D64_SPR_D2_MERCURY1,    D64_SPR_SMART);
    case 44u: return spr_slot_or(sb, D64_SPR_D2_MERCURY4,    D64_SPR_SMART);
    case 45u: return spr_slot_or(sb, D64_SPR_D2_EARTHSHAKER, D64_SPR_MEGA);
    default:  return D64_SPR_ENERGY;
    }
}

static uint16_t door_tint(const d64_door_t *dr, uint32_t tick)
{
    if (dr->key_flags & D64_KEY_BLUE) return 0x03ffu;
    if (dr->key_flags & D64_KEY_GOLD) return 0xffe1u;
    if (dr->key_flags & D64_KEY_RED)  return 0xf801u;
    if (dr->key_flags & D64_DOOR_FLAG_REACTOR)
        return ((tick >> 3) & 1u) ? 0xfb01u : 0xb081u;
    if (dr->wall_type == D64_WALL_BLASTABLE)
        return 0xd521u;
    if (dr->key_flags & D64_DOOR_FLAG_LOCKED)
        return 0x8421u;
    return 0xc631u;
}

static void draw_large_billboard(const d64_gpu_material_t *mat, const d64_ship_t *cam,
                                 d64_vec3 world_pos, int32_t radius_u)
{
    d64_gpu_xform_t xf;
    d64_fix scale;
    if (!mat || !cam || radius_u <= 0)
        return;
    if (radius_u > 320)
        radius_u = 320;
    d64_gpu_material(mat);
    d64_mat3_identity(&xf.rot);
    scale = (d64_fix)(((int64_t)radius_u * D64_FIX_ONE) / 256);
    xf.rot.r.x = scale;
    xf.rot.u.y = scale;
    xf.pos     = world_to_cam_pos(cam, world_pos);
    xf.shift   = 0;
    d64_gpu_xform(&xf);
    d64_gpu_mesh(s_sky_verts, s_bboard_parts, 1u, s_bboard_idx);
}

static void render_exterior_scene(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                                  const d64_ship_t *cam, const d64_gpu_viewport_t *vp,
                                  d64_vis_set_t *vis_out)
{
    const d64_exit_exterior_t *ext = &lvl->hdr->exit_ext;
    const d64_mesh_bank_t *mb = d64_res_meshes();
    const d64_sprite_bank_t *sb = d64_res_sprites();
    d64_mat3 surf_rot, ex_rot;
    d64_vec3 ex_pt, gnd_pt, sat_dir;
    int prev_fog = g_d64_opts.fog_on ? 1 : 0;

    if (prev_fog)
        d64_gpu_set_fog(0);

    if (vis_out)
        memset(vis_out, 0, sizeof(*vis_out));

    if (ext->valid) {
        ex_pt   = (d64_vec3){ ext->exit_point[0], ext->exit_point[1], ext->exit_point[2] };
        gnd_pt  = (d64_vec3){ ext->exit_ground_point[0], ext->exit_ground_point[1], ext->exit_ground_point[2] };
        sat_dir = (d64_vec3){ ext->sat_dir[0], ext->sat_dir[1], ext->sat_dir[2] };
        ex_rot.r   = (d64_vec3){ ext->exit_orient[0], ext->exit_orient[1], ext->exit_orient[2] };
        ex_rot.u   = (d64_vec3){ ext->exit_orient[3], ext->exit_orient[4], ext->exit_orient[5] };
        ex_rot.f   = (d64_vec3){ ext->exit_orient[6], ext->exit_orient[7], ext->exit_orient[8] };
        surf_rot.r = (d64_vec3){ ext->surface_orient[0], ext->surface_orient[1], ext->surface_orient[2] };
        surf_rot.u = (d64_vec3){ ext->surface_orient[3], ext->surface_orient[4], ext->surface_orient[5] };
        surf_rot.f = (d64_vec3){ ext->surface_orient[6], ext->surface_orient[7], ext->surface_orient[8] };
    } else {
        ex_pt   = gs->players[0].pos;
        gnd_pt  = (d64_vec3){ ex_pt.x, ex_pt.y - D64_I2F(20), ex_pt.z };
        sat_dir = (d64_vec3){ 0, 16384, -63450 };
        d64_mat3_identity(&ex_rot);
        d64_mat3_identity(&surf_rot);
    }

    /* 1. Draw 64 deterministic stars in upper hemisphere of surface_orient BEFORE 3D
     *    so terrain, mine exit structure, and Pyro-GX naturally occlude stars behind them. */
    d64_gpu_2d_begin();
    {
        uint32_t rng = 0x51a7c0deu ^ (lvl->level_index * 2654435761u);
        for (unsigned i = 0u; i < 64u; ++i) {
            rng = rng * 1664525u + 1013904223u;
            int32_t az = (int32_t)(rng & 65535u);
            rng = rng * 1664525u + 1013904223u;
            int32_t el = 1024 + (int32_t)((rng >> 16) % 13824u); /* ~5.6..81.5 deg above horizon */
            d64_fix ca = d64_cos(az), sa = d64_sin(az);
            d64_fix ce = d64_cos(el), se = d64_sin(el);
            d64_fix hx = d64_fix_mul(ca, ce);
            d64_fix hz = d64_fix_mul(sa, ce);
            d64_vec3 sdir = {
                d64_fix_mul(surf_rot.r.x, hx) + d64_fix_mul(surf_rot.f.x, hz) + d64_fix_mul(surf_rot.u.x, se),
                d64_fix_mul(surf_rot.r.y, hx) + d64_fix_mul(surf_rot.f.y, hz) + d64_fix_mul(surf_rot.u.y, se),
                d64_fix_mul(surf_rot.r.z, hx) + d64_fix_mul(surf_rot.f.z, hz) + d64_fix_mul(surf_rot.u.z, se)
            };
            d64_fix cx = d64_vec3_dot(sdir, cam->orient.r);
            d64_fix cy = d64_vec3_dot(sdir, cam->orient.u);
            d64_fix cz = d64_vec3_dot(sdir, cam->orient.f);
            if (cz > 4096) {
                int sx = 160 + (int)(((int64_t)cx * 213) / (int64_t)cz);
                int sy = 120 - (int)(((int64_t)cy * 213) / (int64_t)cz);
                if (sx >= 0 && sx < 319 && sy >= 24 && sy < 215) {
                    static const uint16_t k_star_col[4] = { 0xffffu, 0xffe9u, 0xcfffu, 0x94a5u };
                    int sz = (i < 10u) ? 2 : 1;
                    d64_gpu_2d_fill(sx, sy, sz, sz, k_star_col[i & 3u]);
                }
            }
        }
    }

    /* 2. Configure 3D exterior view (far = 2000 u covers Earth/Sun at 900 u + terrain). */
    d64_gpu_view_t view;
    d64_compute_view_focal(vp, (int)sys_display_width(), (int)sys_display_height(),
                           &view.focal_x, &view.focal_y);
    view.near    = (3 * D64_FIX_ONE) / 2;
    view.far     = 2000 * D64_FIX_ONE;
    view.clear   = 0x0001u;
    view.vp      = *vp;
    d64_gpu_set_view(&view);

    /* 3. Draw Earth / Sun sky billboard at exit_point + sat_dir * 900. */
    if (ext->valid && lvl->tex_hdr && ext->sat_mat < lvl->tex_hdr->count) {
        d64_gpu_material_t smat;
        d64_vec3 sat_pos = {
            ex_pt.x + d64_fix_mul(sat_dir.x, D64_I2F(900)),
            ex_pt.y + d64_fix_mul(sat_dir.y, D64_I2F(900)),
            ex_pt.z + d64_fix_mul(sat_dir.z, D64_I2F(900))
        };
        int32_t rad = (int32_t)(((uint32_t)(ext->sat_size ? ext->sat_size : 200u) * 900u) / 1024u);
        d64_res_material(ext->sat_mat, &smat);
        smat.flags |= D64_GPU_CUTOUT | D64_GPU_TWO_SIDED | D64_GPU_CLAMP_S | D64_GPU_CLAMP_T;
        draw_large_billboard(&smat, cam, sat_pos, rad);
    }

    /* 4. Draw 16x16 cratered Moon / Venus / Mercury 3D terrain mesh! */
    if (ext->valid && ext->terr_part_count > 0u &&
        (uint32_t)ext->terr_part_first + ext->terr_part_count <= lvl->hdr->nparts) {
        d64_gpu_material_t tmat;
        d64_gpu_xform_t txf;
        d64_res_material(ext->terrain_mat, &tmat);
        tmat.flags |= D64_GPU_TWO_SIDED;
        d64_gpu_material(&tmat);
        txf.rot   = mat3_mul_cam(&cam->orient, &surf_rot);
        txf.pos   = world_to_cam_pos(cam, gnd_pt);
        txf.shift = 0;
        d64_gpu_xform(&txf);
        d64_gpu_mesh(lvl->verts, &lvl->parts[ext->terr_part_first], ext->terr_part_count, lvl->indices);
    }

    /* 5. Draw intact (POF[41]) or destroyed (POF[42]) Mine Exit Structure at exit_point + 15 * exit_orient.f. */
    {
        d64_vec3 ex_mesh_pos = {
            ex_pt.x + d64_fix_mul(ex_rot.f.x, D64_I2F(15)),
            ex_pt.y + d64_fix_mul(ex_rot.f.y, D64_I2F(15)),
            ex_pt.z + d64_fix_mul(ex_rot.f.z, D64_I2F(15))
        };
        unsigned exit_mid = gs->exit_mine_destroyed ? D64_MESH_EXIT_DESTROYED : D64_MESH_EXIT;
        draw_entity_mesh(mb, exit_mid, cam, ex_mesh_pos, &ex_rot, 0xffffu);
    }

    /* 6. Draw fleeing Pyro-GX (D64_MESH_SHIP) + pulsing tail thruster glow! */
    {
        const d64_ship_t *p0 = &gs->players[0];
        d64_vec3 tail = {
            p0->pos.x - d64_fix_mul(p0->orient.f.x, 294912), /* -4.5 u */
            p0->pos.y - d64_fix_mul(p0->orient.f.y, 294912),
            p0->pos.z - d64_fix_mul(p0->orient.f.z, 294912)
        };
        d64_fix glow_scale = ((gs->tick & 1u) != 0u) ? 49152 : 36045;
        draw_entity_mesh(mb, D64_MESH_SHIP, cam, p0->pos, &p0->orient, 0xffffu);
        draw_sprite_billboard_scaled(sb, D64_SPR_EXPLOSION, (unsigned)(gs->tick & 3u),
                                     cam, tail, 3, glow_scale);
    }

    /* 7. Draw giant ~50 u mine exit explosion billboard while active! */
    if (gs->exit_expl_active && sb && sb->loaded &&
        D64_SPR_EXPLOSION < sb->hdr->count && sb->hdr->nframes > 0u) {
        const d64_spr_slot_t *sl = &sb->slots[D64_SPR_EXPLOSION];
        unsigned fc = sl->frame_count ? (unsigned)sl->frame_count : 1u;
        unsigned frame = (unsigned)(((uint32_t)gs->exit_expl_ticks * fc) / 36u);
        if (frame >= fc) frame = fc - 1u;
        uint32_t fi = (uint32_t)sl->frame_first + frame;
        if (fi >= sb->hdr->nframes) fi = 0u;
        const d64_spr_entry_t *e = &sb->entries[fi];
        d64_gpu_material_t emat;
        int32_t rad;
        memset(&emat, 0, sizeof(emat));
        emat.texels = sb->base + e->texel_off;
        emat.tlut   = sb->base + e->tlut_off;
        emat.width  = e->width;
        emat.height = e->height;
        emat.format = e->format;
        emat.flags  = (uint8_t)(e->flags | D64_GPU_CUTOUT | D64_GPU_TWO_SIDED |
                                D64_GPU_CLAMP_S | D64_GPU_CLAMP_T);
        emat.flat   = e->avg_color;
        rad = (gs->exit_expl_ticks < 18u)
                  ? (26 + (int32_t)gs->exit_expl_ticks * 2)
                  : (26 + (int32_t)(36u - gs->exit_expl_ticks) * 2);
        if (rad < 20) rad = 20;
        draw_large_billboard(&emat, cam, gs->exit_expl_pos, rad);
    }

    if (prev_fog)
        d64_gpu_set_fog(1);
}

#define D64_MAX_DYN_LIGHTS 8u

typedef struct {
    int16_t x, y, z;
    uint8_t r, g, b;
    uint8_t radius;
} d64_dyn_light_t;

static int oct_dist_i(int dx, int dy, int dz)
{
    int a = dx < 0 ? -dx : dx;
    int b = dy < 0 ? -dy : dy;
    int c = dz < 0 ? -dz : dz;
    int mx = a, sum = b + c;
    if (b > mx) { mx = b; sum = a + c; }
    if (c > mx) { mx = c; sum = a + b; }
    return mx + (sum >> 1);
}

static uint8_t clamp_u8(int v, int lo)
{
    if (v < lo)  v = lo;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static void submit_modified_parts_lit(const d64_level_view_t *lvl, uint16_t part_first,
                                      uint16_t part_count, int16_t du, int16_t dv, int light_delta,
                                      const d64_dyn_light_t *lights, uint8_t light_mask)
{
    uint16_t inv_r[D64_MAX_DYN_LIGHTS];
    if (light_mask != 0u && lights != NULL) {
        uint8_t lm = light_mask;
        unsigned li = 0u;
        for (; lm != 0u; lm >>= 1, ++li) {
            if (lm & 1u) {
                unsigned rad = lights[li].radius ? (unsigned)lights[li].radius : 1u;
                inv_r[li] = (uint16_t)((192u << 8) / rad);
            }
        }
    }
    for (uint16_t pi = 0u; pi < part_count; ++pi) {
        const d64_gpu_part_t *pt = &lvl->parts[part_first + pi];
        d64_gpu_vtx_t *sv = d64_gpu_scratch_verts(pt->vtx_count);
        d64_gpu_part_t *sp = sv ? d64_gpu_scratch_parts(1u) : NULL;
        if (!sv || !sp) {
            d64_gpu_mesh(lvl->verts, pt, 1u, lvl->indices);
            continue;
        }
        memcpy(sv, &lvl->verts[pt->vtx_first], (size_t)pt->vtx_count * sizeof(d64_gpu_vtx_t));
        for (uint16_t k = 0u; k < pt->vtx_count; ++k) {
            sv[k].s = (int16_t)(sv[k].s + du);
            sv[k].t = (int16_t)(sv[k].t + dv);
            if (light_delta != 0 || light_mask != 0u) {
                int lo = (light_delta != 0) ? 16 : 0;
                int cr = (int)(sv[k].rg >> 8) + light_delta;
                int cg = (int)(sv[k].rg & 0xffu) + light_delta;
                int cb = (int)(sv[k].ba >> 8) + light_delta;
                if (light_delta != 0) {
                    if (cr < 16) cr = 16; else if (cr > 255) cr = 255;
                    if (cg < 16) cg = 16; else if (cg > 255) cg = 255;
                    if (cb < 16) cb = 16; else if (cb > 255) cb = 255;
                }
                if (light_mask != 0u && lights != NULL) {
                    uint8_t lm = light_mask;
                    unsigned li = 0u;
                    for (; lm != 0u; lm >>= 1, ++li) {
                        int d, rad;
                        if (!(lm & 1u)) continue;
                        rad = (int)lights[li].radius;
                        d = oct_dist_i((int)sv[k].x - (int)lights[li].x,
                                       (int)sv[k].y - (int)lights[li].y,
                                       (int)sv[k].z - (int)lights[li].z);
                        if (d < rad) {
                            int w = ((rad - d) * (int)inv_r[li]) >> 8;
                            cr += (w * (int)lights[li].r) >> 8;
                            cg += (w * (int)lights[li].g) >> 8;
                            cb += (w * (int)lights[li].b) >> 8;
                        }
                    }
                }
                sv[k].rg = (uint16_t)(((uint16_t)clamp_u8(cr, lo) << 8) | clamp_u8(cg, lo));
                sv[k].ba = (uint16_t)(((uint16_t)clamp_u8(cb, lo) << 8) | (sv[k].ba & 0xffu));
            }
        }
        sp->vtx_first = 0u;
        sp->vtx_count = pt->vtx_count;
        sp->idx_first = pt->idx_first;
        sp->tri_count = pt->tri_count;
        d64_gpu_flush(sv, (uint32_t)pt->vtx_count * (uint32_t)sizeof(d64_gpu_vtx_t));
        d64_gpu_flush(sp, (uint32_t)sizeof(d64_gpu_part_t));
        d64_gpu_mesh(sv, sp, 1u, lvl->indices);
    }
}

static uint16_t resolve_batch_material(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                                       uint16_t batch_idx, uint16_t default_mat)
{
    if (lvl->panels && lvl->hdr->npanels > 0u) {
        uint16_t np = lvl->hdr->npanels > D64_MAX_PANELS ? D64_MAX_PANELS : lvl->hdr->npanels;
        for (uint16_t pi = 0u; pi < np; ++pi) {
            if ((pi & 7u) == 0u && gs->panel_broken[pi >> 3] == 0u) {
                pi = (uint16_t)(pi + 7u);
                continue;
            }
            if (d64_panel_is_broken(gs, pi) && lvl->panels[pi].batch_idx == batch_idx)
                return lvl->panels[pi].dest_mat;
        }
    }
    return default_mat;
}

void d64_compute_view_focal(const d64_gpu_viewport_t *vp, int full_w, int full_h,
                            d64_fix *out_fx, d64_fix *out_fy)
{
    d64_fix fx = 213 * D64_FIX_ONE;
    d64_fix fy = 213 * D64_FIX_ONE;

    if (vp && vp->w > 0 && vp->h > 0 && full_w > 0 && full_h > 0) {
        int64_t lhs = (int64_t)vp->w * (int64_t)full_h;
        int64_t rhs = (int64_t)vp->h * (int64_t)full_w;
        if (lhs > rhs) {
            /* Wide stacked splitscreen (e.g. 320x120, 640x200): preserve exact 1:1 physical aspect. */
            fx = 160 * D64_FIX_ONE;
            fy = (d64_fix)(((int64_t)fx * lhs) / rhs);
        } else if (lhs < rhs) {
            /* Narrower/square viewport (e.g. briefing 3D robot preview): preserve exact 1:1 physical aspect. */
            fy = 213 * D64_FIX_ONE;
            fx = (d64_fix)(((int64_t)fy * rhs) / lhs);
        }
    }
    if (g_d64_opts.widescreen != 0u)
        fx = (d64_fix)(((int64_t)fx * 3) / 4);
    if (out_fx) *out_fx = fx;
    if (out_fy) *out_fy = fy;
}

static void render_world_internal(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                                  const d64_ship_t *cam, int skip_player_idx,
                                  const d64_gpu_viewport_t *vp, d64_vis_set_t *vis_out)
{
    const d64_mesh_bank_t *mb = d64_res_meshes();
    const d64_sprite_bank_t *sb = d64_res_sprites();

    d64_portal_walk(lvl, gs, cam, vp, &s_vis);
    if (vis_out)
        *vis_out = s_vis;

    memset(s_seg_vis_flags, 0, lvl->hdr->nsegs);
    for (uint16_t i = 0; i < s_vis.count; ++i)
        s_seg_vis_flags[s_vis.list[i].seg] = 1u;

    /* Set RSP viewport & aspect-preserving perspective FOV (4:3 -> canonical 213; splitscreen -> 1:1 aspect). */
    d64_gpu_view_t view;
    d64_compute_view_focal(vp, (int)sys_display_width(), (int)sys_display_height(),
                           &view.focal_x, &view.focal_y);
    view.near    = (3 * D64_FIX_ONE) / 2; /* 1.5 world units */
    view.far     = 2000 * D64_FIX_ONE;
    view.clear   = 0x0841u;
    view.vp      = *vp;
    d64_gpu_set_view(&view);

    /* World-to-camera transform once for the entire static mine! */
    d64_gpu_xform_t world_xf;
    world_xf.rot = cam->orient;
    world_xf.pos = world_to_cam_pos(cam, (d64_vec3){ 0, 0, 0 });
    world_xf.shift = 0;
    d64_gpu_xform(&world_xf);

    /* Gather up to 8 dynamic colored point lights: 1) Flares, 2) Explosions, 3) Glowing Projectiles. */
    uint32_t tick_q8 = (gs->tick << 8) + (uint32_t)s_interp_q8;
    d64_dyn_light_t lights[D64_MAX_DYN_LIGHTS];
    unsigned nlights = 0u;
    if (!s_pip_pass)
    for (unsigned i = 0u; i < D64_MAX_SHOTS && nlights < D64_MAX_DYN_LIGHTS; ++i) {
        const d64_shot_t *sh = &gs->shots[i];
        uint32_t intens;
        d64_vec3 sp;
        if (!sh->active || sh->kind != D64_SHOT_FLARE)
            continue;
        intens = 224u + (((gs->tick * 17u) + (i * 53u)) & 31u);
        if (sh->ttl < 30u)
            intens = (intens * (uint32_t)sh->ttl) / 30u;
        if (intens == 0u)
            continue;
        sp = sh->stuck ? sh->pos : interp_vel_pos(sh->pos, sh->vel);
        lights[nlights].x = (int16_t)D64_F2I(sp.x);
        lights[nlights].y = (int16_t)D64_F2I(sp.y);
        lights[nlights].z = (int16_t)D64_F2I(sp.z);
        lights[nlights].r = (uint8_t)((255u * intens) >> 8);
        lights[nlights].g = (uint8_t)((200u * intens) >> 8);
        lights[nlights].b = (uint8_t)((100u * intens) >> 8);
        lights[nlights].radius = 72u;
        nlights++;
    }
    if (!s_pip_pass)
    for (unsigned i = 0u; i < D64_MAX_FX && nlights < D64_MAX_DYN_LIGHTS; ++i) {
        const d64_fx_t *fx = &gs->fx[i];
        uint32_t max_t, fade;
        if (!fx->active || fx->size < 10u)
            continue;
        max_t = fx->max_ttl ? (uint32_t)fx->max_ttl : 12u;
        fade = ((uint32_t)fx->ttl * 255u) / max_t;
        if (fade > 255u) fade = 255u;
        if (fade == 0u) continue;
        lights[nlights].x = (int16_t)D64_F2I(fx->pos.x);
        lights[nlights].y = (int16_t)D64_F2I(fx->pos.y);
        lights[nlights].z = (int16_t)D64_F2I(fx->pos.z);
        lights[nlights].r = (uint8_t)((255u * fade) >> 8);
        lights[nlights].g = (uint8_t)((176u * fade) >> 8);
        lights[nlights].b = (uint8_t)((84u * fade) >> 8);
        lights[nlights].radius = 84u;
        nlights++;
    }
    if (!s_pip_pass)
    for (int pass = 0; pass < 2 && nlights < D64_MAX_DYN_LIGHTS; ++pass) {
        for (unsigned i = 0u; i < D64_MAX_SHOTS && nlights < D64_MAX_DYN_LIGHTS; ++i) {
            const d64_shot_t *sh = &gs->shots[i];
            int is_pl;
            uint8_t lr = 255u, lg = 120u, lb = 72u, lrad = 40u;
            d64_vec3 sp;
            if (!sh->active || sh->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[sh->seg])
                continue;
            if (sh->kind == D64_SHOT_VULCAN || sh->wp_id == 11u ||
                sh->kind == D64_SHOT_PROX || sh->kind == D64_SHOT_SMART_MINE ||
                sh->kind == D64_SHOT_FLARE)
                continue;
            is_pl = (sh->owner < gs->player_count);
            if ((pass == 0) != is_pl)
                continue;
            if (sh->kind == D64_SHOT_LASER) {
                lrad = 44u;
                if (sh->wp_id == 1u) { lr = 240u; lg = 80u; lb = 220u; }
                else if (sh->wp_id == 2u || sh->wp_id == 10u || sh->wp_id == 43u) { lr = 80u; lg = 175u; lb = 255u; }
                else if (sh->wp_id == 3u || sh->wp_id == 25u || sh->wp_id == 41u) { lr = 80u; lg = 240u; lb = 110u; }
                else if (sh->wp_id == 30u) { lr = 80u; lg = 255u; lb = 200u; }
                else if (sh->wp_id == 31u) { lr = 120u; lg = 240u; lb = 255u; }
                else { lr = 255u; lg = 96u; lb = 48u; }
            } else if (sh->kind == D64_SHOT_PLASMA || sh->kind == D64_SHOT_SMART_PLASMA) {
                lr = 96u; lg = 255u; lb = 110u; lrad = 52u;
            } else if (sh->kind == D64_SHOT_FUSION) {
                lr = 210u; lg = 85u; lb = 255u; lrad = 56u;
            } else if (sh->kind == D64_SHOT_SPREAD || sh->kind == D64_SHOT_HELIX) {
                lr = 85u; lg = 225u; lb = 255u; lrad = 44u;
            } else if (sh->kind == D64_SHOT_PHOENIX) {
                lr = 255u; lg = 135u; lb = 48u; lrad = 52u;
            } else if (sh->kind == D64_SHOT_CONCUSSION || sh->kind == D64_SHOT_HOMING ||
                       sh->kind == D64_SHOT_SMART || sh->kind == D64_SHOT_MEGA ||
                       sh->kind == D64_SHOT_FLASH || sh->kind == D64_SHOT_GUIDED ||
                       sh->kind == D64_SHOT_MERCURY || sh->kind == D64_SHOT_EARTHSHAKER ||
                       sh->kind == D64_SHOT_SHAKER_SUB) {
                lr = 255u; lg = 170u; lb = 72u; lrad = 48u;
            } else if (sh->wp_id == 35u || sh->wp_id == 47u || sh->wp_id == 48u ||
                       sh->wp_id == 49u || sh->wp_id == 56u || sh->wp_id == 60u) {
                lr = 160u; lg = 110u; lb = 255u; lrad = 40u;
            }
            sp = interp_vel_pos(sh->pos, sh->vel);
            lights[nlights].x = (int16_t)D64_F2I(sp.x);
            lights[nlights].y = (int16_t)D64_F2I(sp.y);
            lights[nlights].z = (int16_t)D64_F2I(sp.z);
            lights[nlights].r = lr;
            lights[nlights].g = lg;
            lights[nlights].b = lb;
            lights[nlights].radius = lrad;
            nlights++;
        }
    }

    uint8_t vis_light_mask[D64_VIS_MAX_SEGS];
    memset(vis_light_mask, 0, s_vis.count);
    if (nlights > 0u) {
        for (uint16_t vi = 0u; vi < s_vis.count; ++vi) {
            const d64_seg_t *seg = &lvl->segs[s_vis.list[vi].seg];
            uint8_t lm = 0u;
            for (unsigned li = 0u; li < nlights; ++li) {
                int lim = (int)seg->sphere_radius + (int)lights[li].radius;
                if (oct_dist_i((int)seg->sphere_center[0] - (int)lights[li].x,
                               (int)seg->sphere_center[1] - (int)lights[li].y,
                               (int)seg->sphere_center[2] - (int)lights[li].z) <= lim)
                    lm |= (uint8_t)(1u << li);
            }
            vis_light_mask[vi] = lm;
        }
    }

    /* Material-grouped submission across visible segments to minimize TMEM loads. */
    uint16_t nmat = lvl->tex_hdr ? lvl->tex_hdr->count : 0u;
    if (nmat > D64_MAX_MATERIALS)
        nmat = D64_MAX_MATERIALS;
    uint8_t mat_used[D64_MAX_MATERIALS];
    memset(mat_used, 0, sizeof(mat_used));
    for (uint16_t vi = 0; vi < s_vis.count; ++vi) {
        const d64_seg_t *seg = &lvl->segs[s_vis.list[vi].seg];
        for (uint16_t bi = 0; bi < seg->batch_count; ++bi) {
            uint16_t bidx = (uint16_t)(seg->batch_first + bi);
            uint16_t mid = resolve_batch_material(lvl, gs, bidx, lvl->batches[bidx].material_id);
            if (mid < nmat)
                mat_used[mid] = 1u;
        }
    }

    /* Collect intact visible lit panel batch indices for full-bright emissive boost. */
    uint16_t lit_batches[64];
    uint8_t n_lit_batches = 0u;
    if (g_d64_opts.emissive_on && lvl->panels && lvl->hdr->npanels > 0u) {
        uint16_t np = lvl->hdr->npanels > D64_MAX_PANELS ? D64_MAX_PANELS : lvl->hdr->npanels;
        for (uint16_t pi = 0u; pi < np && n_lit_batches < 64u; ++pi) {
            const d64_panel_t *pn = &lvl->panels[pi];
            if ((pn->flags & D64_PANEL_FLAG_LIGHT) != 0u &&
                pn->seg < lvl->hdr->nsegs && s_seg_vis_flags[pn->seg] &&
                !d64_panel_is_broken(gs, pi)) {
                lit_batches[n_lit_batches++] = pn->batch_idx;
            }
        }
    }

    for (uint16_t mid = 0; mid < nmat; ++mid) {
        int16_t du = 0, dv = 0;
        int mat_emissive = 0;
        if (!mat_used[mid])
            continue;
        d64_gpu_material_t mat;
        d64_res_material_anim(mid, gs->tick, &mat);
        if (lvl->tex_entries) {
            const d64_tex_entry_t *te = &lvl->tex_entries[mid];
            if (te->slide_u != 0)
                du = (int16_t)((((int64_t)te->slide_u * (int64_t)tick_q8) >> 8) & 1023);
            if (te->slide_v != 0)
                dv = (int16_t)((((int64_t)te->slide_v * (int64_t)tick_q8) >> 8) & 1023);
            if (g_d64_opts.emissive_on &&
                (D64_TEX_MAT_FLAGS(te) & (D64_MAT_LAVA | D64_MAT_FORCEFIELD)) != 0u)
                mat_emissive = 1;
        }
        d64_gpu_material(&mat);
        for (uint16_t vi = 0; vi < s_vis.count; ++vi) {
            uint16_t sidx = s_vis.list[vi].seg;
            const d64_seg_t *seg = &lvl->segs[sidx];
            int light_delta = 0;
            if (sidx < D64_MAX_SEGS && (gs->seg_light_dim[sidx >> 3] & (1u << (sidx & 7u))))
                light_delta -= 96;
            if (cam->d2_flags & D64_D2_HEADLIGHT_ON) {
                d64_vec3 sc = world_to_cam_pos(cam, (d64_vec3){
                    D64_I2F(seg->sphere_center[0]),
                    D64_I2F(seg->sphere_center[1]),
                    D64_I2F(seg->sphere_center[2])
                });
                if (sc.z > -D64_I2F(16) && sc.z < D64_I2F(80) &&
                    d64_fix_abs(sc.x) < D64_I2F(48) && d64_fix_abs(sc.y) < D64_I2F(48))
                    light_delta += 48;
            }
            for (uint16_t bi = 0; bi < seg->batch_count; ++bi) {
                uint16_t bidx = (uint16_t)(seg->batch_first + bi);
                const d64_seg_batch_t *b = &lvl->batches[bidx];
                int b_ld = light_delta;
                if (resolve_batch_material(lvl, gs, bidx, b->material_id) != mid)
                    continue;
                if (g_d64_opts.emissive_on) {
                    int is_em = mat_emissive;
                    if (!is_em && n_lit_batches > 0u) {
                        for (uint8_t li = 0u; li < n_lit_batches; ++li) {
                            if (lit_batches[li] == bidx) {
                                is_em = 1;
                                break;
                            }
                        }
                    }
                    if (is_em) {
                        if (b_ld < 0)
                            b_ld = 0;
                        b_ld += 40;
                    }
                }
                if (du != 0 || dv != 0 || b_ld != 0 || vis_light_mask[vi] != 0u)
                    submit_modified_parts_lit(lvl, b->part_first, b->part_count, du, dv, b_ld,
                                              lights, vis_light_mask[vi]);
                else
                    d64_gpu_mesh(lvl->verts, &lvl->parts[b->part_first], b->part_count, lvl->indices);
            }
        }
    }

    /* Multi-frame WallAnims cutout doors, blastable walls, animated fans/grates, forcefields & cloaked walls. */
    for (uint16_t d = 0; d < gs->ndoors; ++d) {
        const d64_door_t *dr = &gs->doors[d];
        int is_ff = ((dr->d2_flags & D64_DOOR_FLAG_FORCEFIELD) != 0u &&
                     dr->wall_type == D64_WALL_CLOSED && dr->state == 0u);
        int is_clk = ((dr->d2_flags & D64_DOOR_FLAG_CLOAKED) != 0u &&
                      (dr->wall_type == D64_WALL_CLOSED || dr->wall_type == D64_WALL_CLOAKED) &&
                      dr->state == 0u);
        if (dr->wall_type == D64_WALL_OPEN || dr->wall_type == D64_WALL_OVERLAY)
            continue;
        if (dr->wall_type == D64_WALL_BLASTABLE && dr->state == 2u)
            continue;
        if (dr->wall_type == D64_WALL_ILLUSION && !dr->see_through)
            continue;
        if (dr->wall_type != D64_WALL_ILLUSION && dr->state == 2u && dr->anim_count <= 1u)
            continue;
        if ((dr->seg0 < lvl->hdr->nsegs && s_seg_vis_flags[dr->seg0]) ||
            (dr->seg1 < lvl->hdr->nsegs && s_seg_vis_flags[dr->seg1])) {
            if (dr->part_idx != 0xffffu && dr->part_idx < lvl->hdr->nparts) {
                d64_gpu_material_t mat;
                if (dr->anim_count > 1u) {
                    unsigned ac = dr->anim_count <= D64_DOOR_MAX_FRAMES
                                      ? (unsigned)dr->anim_count : D64_DOOR_MAX_FRAMES;
                    int32_t eff_open_q8 = ((int32_t)dr->open_frac << 8) +
                                          ((dr->state == 1u) ? (int32_t)s_interp_q8 :
                                           ((dr->state == 3u) ? -(int32_t)s_interp_q8 : 0));
                    if (eff_open_q8 < 0) eff_open_q8 = 0;
                    if (eff_open_q8 > (30 << 8)) eff_open_q8 = (30 << 8);
                    unsigned frame = (unsigned)(((uint32_t)eff_open_q8 * (ac - 1u)) / (30u << 8));
                    if (frame >= ac)
                        frame = ac - 1u;
                    d64_res_material(dr->anim_mats[frame], &mat);
                } else {
                    d64_res_material_anim(dr->material_id, gs->tick, &mat);
                }
                mat.flags |= D64_GPU_TWO_SIDED;
                if (is_ff || is_clk)
                    mat.flags |= D64_GPU_TRANSLUCENT;
                else if (dr->see_through || (dr->state == 2u && dr->anim_count > 1u))
                    mat.flags |= D64_GPU_CUTOUT;
                d64_gpu_material(&mat);
                {
                    uint8_t dlm = 0u;
                    int d_ld = is_ff ? (g_d64_opts.emissive_on ? 40 : 0) : 0;
                    for (unsigned li = 0u; li < nlights; ++li) {
                        if (oct_dist_i((int)dr->center[0] - (int)lights[li].x,
                                       (int)dr->center[1] - (int)lights[li].y,
                                       (int)dr->center[2] - (int)lights[li].z) <= (int)lights[li].radius + 24)
                            dlm |= (uint8_t)(1u << li);
                    }
                    if (!is_ff) {
                        int d0 = (dr->seg0 < D64_MAX_SEGS && (gs->seg_light_dim[dr->seg0 >> 3] & (1u << (dr->seg0 & 7u)))) ? 1 : 0;
                        int d1 = (dr->seg1 < D64_MAX_SEGS && (gs->seg_light_dim[dr->seg1 >> 3] & (1u << (dr->seg1 & 7u)))) ? 1 : 0;
                        if (d0 && d1) d_ld -= 96;
                        else if (d0 || d1) d_ld -= 48;
                    }
                    if (is_ff || dlm != 0u || d_ld != 0) {
                        int16_t fdv = is_ff ? (int16_t)((((int64_t)tick_q8 * 16) >> 8) & 1023) : 0;
                        submit_modified_parts_lit(lvl, dr->part_idx, 1u, 0, fdv, d_ld, lights, dlm);
                    } else {
                        d64_gpu_mesh(lvl->verts, &lvl->parts[dr->part_idx], 1u, lvl->indices);
                    }
                }
            } else if (d64_door_blocks(gs, (uint8_t)d)) {
                d64_vec3 pos = {
                    D64_I2F(dr->center[0]),
                    D64_I2F(dr->center[1]),
                    D64_I2F(dr->center[2])
                };
                draw_entity_mesh_flags(mb, D64_MESH_DOOR, -1, cam, pos, NULL,
                                       is_ff ? 0x07ffu : door_tint(dr, gs->tick),
                                       (is_ff || is_clk) ? (uint8_t)D64_GPU_TRANSLUCENT : 0u);
                d64_gpu_xform(&world_xf);
            }
        }
    }

    /* Wall blast scorch decals in visible segments (N64 hardware ZMODE_DECAL). */
    if (g_d64_opts.decals_on && !s_pip_pass) {
        int has_vis_decal = 0;
        for (unsigned i = 0u; i < D64_MAX_DECALS; ++i) {
            const d64_decal_t *dc = &gs->decals[i];
            if (dc->active && dc->ttl > 0u && dc->seg < lvl->hdr->nsegs && s_seg_vis_flags[dc->seg]) {
                has_vis_decal = 1;
                break;
            }
        }
        if (has_vis_decal) {
            d64_gpu_material_t dmat;
            memset(&dmat, 0, sizeof(dmat));
            if (sb && sb->loaded && sb->hdr && sb->hdr->nframes > 0u) {
                unsigned dslot = (D64_SPR_EXP_BIG < sb->hdr->count) ? D64_SPR_EXP_BIG : D64_SPR_EXPLOSION;
                if (dslot < sb->hdr->count) {
                    uint32_t fi = (uint32_t)sb->slots[dslot].frame_first;
                    if (fi < sb->hdr->nframes) {
                        const d64_spr_entry_t *se = &sb->entries[fi];
                        dmat.texels = sb->base + se->texel_off;
                        dmat.tlut   = sb->base + se->tlut_off;
                        dmat.width  = se->width;
                        dmat.height = se->height;
                        dmat.format = se->format;
                        dmat.flags  = (uint8_t)(D64_GPU_DECAL | D64_GPU_TRANSLUCENT | D64_GPU_CUTOUT |
                                                D64_GPU_TWO_SIDED | D64_GPU_CLAMP_S | D64_GPU_CLAMP_T);
                        dmat.flat   = 0x1085u;
                    }
                }
            }
            if (!dmat.texels) {
                dmat.format = D64_GPU_FLAT;
                dmat.flags  = (uint8_t)(D64_GPU_DECAL | D64_GPU_TRANSLUCENT | D64_GPU_TWO_SIDED);
                dmat.flat   = 0xffffu;
            }
            d64_gpu_material(&dmat);
            for (unsigned i = 0u; i < D64_MAX_DECALS; ++i) {
                const d64_decal_t *dc = &gs->decals[i];
                d64_vec3 n_w, dpos;
                d64_mat3 basis;
                d64_gpu_xform_t dxf;
                uint32_t rad, alpha;
                d64_fix sc;
                if (!dc->active || dc->ttl == 0u || dc->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[dc->seg])
                    continue;
                alpha = dc->kind ? 168u : 120u;
                if (dc->ttl < 60u)
                    alpha = (alpha * (uint32_t)dc->ttl) / 60u;
                if (alpha < 4u)
                    continue;
                n_w.x = (d64_fix)dc->normal[0] << 9;
                n_w.y = (d64_fix)dc->normal[1] << 9;
                n_w.z = (d64_fix)dc->normal[2] << 9;
                if (n_w.x == 0 && n_w.y == 0 && n_w.z == 0)
                    n_w.z = D64_FIX_ONE;
                d64_mat3_from_fwd(&basis, n_w);
                rad = dc->radius;
                if (rad < 2u) rad = 2u;
                if (rad > 6u) rad = 6u;
                sc = (d64_fix)((rad * (uint32_t)D64_FIX_ONE) / 6u);
                basis.r.x = d64_fix_mul(basis.r.x, sc);
                basis.r.y = d64_fix_mul(basis.r.y, sc);
                basis.r.z = d64_fix_mul(basis.r.z, sc);
                basis.u.x = d64_fix_mul(basis.u.x, sc);
                basis.u.y = d64_fix_mul(basis.u.y, sc);
                basis.u.z = d64_fix_mul(basis.u.z, sc);
                dpos.x = D64_I2F(dc->pos[0]) + (basis.f.x >> 2);
                dpos.y = D64_I2F(dc->pos[1]) + (basis.f.y >> 2);
                dpos.z = D64_I2F(dc->pos[2]) + (basis.f.z >> 2);
                dxf.rot   = mat3_mul_cam(&cam->orient, &basis);
                dxf.pos   = world_to_cam_pos(cam, dpos);
                dxf.shift = 3;
                d64_gpu_set_xlu_alpha((uint8_t)alpha);
                d64_gpu_xform(&dxf);
                d64_gpu_mesh(s_decal_verts, s_bboard_parts, 1u, s_bboard_idx);
            }
            d64_gpu_set_xlu_alpha(148u);
        }
    }

    /* Robots, Reactors, and Bosses in visible segments (real POF 3D polymodels). */
    {
        const d64_robot_bank_t *rb = d64_res_robot_defs();
        const d64_manifest_hdr_t *mf = d64_res_manifest();
        for (uint16_t i = 0; i < gs->nrobots; ++i) {
            const d64_robot_t *r = &gs->robots[i];
            if (!r->active || r->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[r->seg])
                continue;
            d64_mat3 rm;
            if (r->ent_type == D64_ENT_REACTOR) {
                unsigned mid = D64_MESH_REACTOR;
                if (mf && (mf->flags & D64_GAME_FLAG_D2) && r->type < 8u) {
                    unsigned rm_slot = (unsigned)mf->reactor_meshes[r->type];
                    if (rm_slot > 0u && mb && mb->loaded && rm_slot < mb->hdr->count)
                        mid = rm_slot;
                }
                d64_mat3_identity(&rm);
                d64_mat3_rotate_local(&rm, 0, (int32_t)(gs->tick * 320u), 0);
                draw_entity_mesh(mb, mid, cam, r->pos, &rm, 0xffffu);
            } else {
                d64_vec3 rpos = interp_vel_pos(r->pos, r->vel);
                unsigned mid = 0u;
                uint8_t rob_extra_flags = 0u;
                int rob_force_flat = 0;
                if (rb && rb->loaded && rb->hdr && r->type < rb->hdr->count)
                    mid = (unsigned)rb->defs[r->type].mesh_id;
                else if (r->type < D64_ROB_COUNT)
                    mid = (unsigned)r->type;
                if (mb && mb->loaded && mid >= mb->hdr->count)
                    mid = 0u;
                uint16_t rtint = 0xffffu;
                if (r->d2_flags & D64_ROB_D2_COMPANION)
                    rtint = ((gs->tick >> 2) & 1u) ? 0x07ffu : 0xffe1u;
                else if (nlights > 0u) {
                    int rx = (int)D64_F2I(rpos.x), ry = (int)D64_F2I(rpos.y), rz = (int)D64_F2I(rpos.z);
                    int best_w = 0, br = 255, bg = 255, bb = 255;
                    for (unsigned li = 0u; li < nlights; ++li) {
                        int rad = (int)lights[li].radius;
                        int d = oct_dist_i(rx - (int)lights[li].x, ry - (int)lights[li].y, rz - (int)lights[li].z);
                        if (d < rad) {
                            int w = ((rad - d) * 255) / rad;
                            if (w > best_w) {
                                best_w = w;
                                br = 192 + ((int)lights[li].r >> 2);
                                bg = 192 + ((int)lights[li].g >> 2);
                                bb = 192 + ((int)lights[li].b >> 2);
                            }
                        }
                    }
                    if (best_w > 0) {
                        uint16_t r5 = (uint16_t)(clamp_u8(br, 0) >> 3);
                        uint16_t g5 = (uint16_t)(clamp_u8(bg, 0) >> 3);
                        uint16_t b5 = (uint16_t)(clamp_u8(bb, 0) >> 3);
                        rtint = (uint16_t)((r5 << 11) | (g5 << 6) | (b5 << 1) | 1u);
                    }
                }
                if (r->cloak_type != 0u) {
                    uint8_t alpha;
                    rob_extra_flags = D64_GPU_TRANSLUCENT;
                    if (r->flash_ticks == 0u) {
                        uint32_t ph = (gs->tick + (uint32_t)i * 7u) % 48u;
                        uint32_t tri = (ph < 24u) ? ph : (48u - ph);
                        alpha = (uint8_t)(52u + (tri * 40u) / 24u);
                        rob_force_flat = 1;
                        rtint = 0x294bu;
                    } else if (r->flash_ticks > 8u) {
                        uint32_t ft = (r->flash_ticks > 24u) ? 24u : (uint32_t)r->flash_ticks;
                        alpha = (uint8_t)(96u + ((ft - 9u) * 136u) / 15u);
                        rob_force_flat = 0;
                    } else {
                        uint32_t ft = (uint32_t)r->flash_ticks;
                        alpha = (uint8_t)(72u + ((ft - 1u) * 40u) / 7u);
                        rob_force_flat = 1;
                        rtint = 0x294bu;
                    }
                    d64_gpu_set_xlu_alpha(alpha);
                }
                d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                if (mb && mb->loaded && mid < mb->hdr->count && mb->entries[mid].rig_idx != 0xffu &&
                    rb && rb->loaded && rb->hdr && rb->joints && r->type < rb->hdr->count) {
                    const d64_rob_def_t *rdef = &rb->defs[r->type];
                    int16_t src_a[10][3], dst_a[10][3], ang[10][3];
                    uint8_t st0 = (r->anim_prev < 5u) ? r->anim_prev : 0u;
                    uint8_t st1 = (r->anim_state < 5u) ? r->anim_state : 0u;
                    memset(src_a, 0, sizeof(src_a));
                    memset(dst_a, 0, sizeof(dst_a));
                    for (uint8_t k = 0u; k < rdef->anim_cnt[st0]; ++k) {
                        uint32_t ji = (uint32_t)rdef->anim_off[st0] + k;
                        if (ji < rb->hdr->njoints && rb->joints[ji].sm < 10u) {
                            uint8_t sm = rb->joints[ji].sm;
                            src_a[sm][0] = rb->joints[ji].p;
                            src_a[sm][1] = rb->joints[ji].b;
                            src_a[sm][2] = rb->joints[ji].h;
                        }
                    }
                    for (uint8_t k = 0u; k < rdef->anim_cnt[st1]; ++k) {
                        uint32_t ji = (uint32_t)rdef->anim_off[st1] + k;
                        if (ji < rb->hdr->njoints && rb->joints[ji].sm < 10u) {
                            uint8_t sm = rb->joints[ji].sm;
                            dst_a[sm][0] = rb->joints[ji].p;
                            dst_a[sm][1] = rb->joints[ji].b;
                            dst_a[sm][2] = rb->joints[ji].h;
                        }
                    }
                    uint32_t eff_t = (uint32_t)r->anim_t;
                    if (eff_t < 255u && s_interp_q8 > 0u) {
                        uint32_t step = (r->attack_type == 1u || r->anim_state == D64_AS_FLINCH ||
                                         r->anim_state == D64_AS_RECOIL) ? 28u : 16u;
                        eff_t += (step * (uint32_t)s_interp_q8) >> 8;
                        if (eff_t > 255u) eff_t = 255u;
                    }
                    if (eff_t >= 255u) {
                        memcpy(ang, dst_a, sizeof(ang));
                    } else {
                        memset(ang, 0, sizeof(ang));
                        for (unsigned sm = 1u; sm < 10u; ++sm) {
                            for (unsigned ax = 0u; ax < 3u; ++ax) {
                                int16_t df = (int16_t)(dst_a[sm][ax] - src_a[sm][ax]);
                                ang[sm][ax] = (int16_t)(src_a[sm][ax] + (((int32_t)df * (int32_t)eff_t) >> 8));
                            }
                        }
                    }
                    draw_entity_mesh_posed_ex(mb, mid, cam, rpos, &rm, ang, rtint,
                                              rob_extra_flags, rob_force_flat);
                } else {
                    draw_entity_mesh_posed_ex(mb, mid, cam, rpos, &rm, NULL, rtint,
                                              rob_extra_flags, rob_force_flat);
                }
                if (r->cloak_type != 0u)
                    d64_gpu_set_xlu_alpha(148u);
                if (r->d2_flags & D64_ROB_D2_COMPANION) {
                    draw_sprite_billboard_ex(sb, D64_SPR_MUZZLE, (unsigned)(gs->tick % 3u),
                                             cam, rpos, 3, 42000, D64_GPU_TRANSLUCENT);
                } else if (g_d64_opts.emissive_on && !s_pip_pass && r->cloak_type == 0u) {
                    d64_fix spd_man = d64_fix_abs(r->vel.x) + d64_fix_abs(r->vel.y) + d64_fix_abs(r->vel.z);
                    if (r->awareness > 0u || spd_man > D64_I2F(6)) {
                        d64_fix rad_off = (d64_fix)((int32_t)(r->radius >= 3u ? r->radius : 5u) * 45875);
                        d64_vec3 gpos = {
                            rpos.x - d64_fix_mul(r->fwd.x, rad_off),
                            rpos.y - d64_fix_mul(r->fwd.y, rad_off),
                            rpos.z - d64_fix_mul(r->fwd.z, rad_off)
                        };
                        d64_gpu_set_xlu_alpha(108u);
                        draw_sprite_billboard_ex(sb, D64_SPR_SPARK_3, (unsigned)((gs->tick + i) & 3u),
                                                 cam, gpos, 3, 18000, D64_GPU_TRANSLUCENT);
                        d64_gpu_set_xlu_alpha(148u);
                    }
                }
            }
        }
    }

    /* Tumbling 3D exploding robot / reactor debris chunks in visible segments. */
    for (unsigned i = 0u; i < D64_MAX_DEBRIS; ++i) {
        const d64_debris_t *db = &gs->debris[i];
        d64_vec3 dpos;
        if (!db->active || db->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[db->seg])
            continue;
        dpos = interp_vel_pos(db->pos, db->vel);
        draw_entity_mesh_submodel(mb, (unsigned)db->mesh_id, (int)db->submodel,
                                  cam, dpos, &db->orient, 0xffffu);
    }

    /* Powerups, keys, and hostages in visible segments (animated multi-frame 32x32 CI4 billboards). */
    for (uint16_t i = 0; i < gs->nitems; ++i) {
        const d64_item_t *it = &gs->items[i];
        if (!it->active || it->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[it->seg])
            continue;
        unsigned slot = item_to_spr_slot(sb, it->ent_type, it->id);
        unsigned frame = 0u;
        if (sb && sb->loaded && slot < sb->hdr->count) {
            const d64_spr_slot_t *sl = &sb->slots[slot];
            uint32_t ft = sl->frame_ticks ? (uint32_t)sl->frame_ticks : 4u;
            if (sl->frame_count > 1u)
                frame = (unsigned)((gs->tick / ft) % (uint32_t)sl->frame_count);
        }
        draw_sprite_billboard_scaled(sb, slot, frame, cam, it->pos, 3, D64_FIX_ONE);
    }

    /* Active projectiles in visible segments (authentic D1 POFs, dual-core lasers/fusion, & VCLIP billboards). */
    for (unsigned i = 0u; i < D64_MAX_SHOTS; ++i) {
        const d64_shot_t *sh = &gs->shots[i];
        d64_mat3 sm;
        d64_vec3 spos;
        if (s_pip_skip_shot >= 0 && (int)i == s_pip_skip_shot)
            continue;
        if (!sh->active || sh->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[sh->seg])
            continue;
        if (sh->kind == D64_SHOT_VULCAN || sh->wp_id == 11u)
            continue; /* Authentic Descent 1 Vulcan render=NONE (impact sparks only). */

        spos = sh->stuck ? sh->pos : interp_vel_pos(sh->pos, sh->vel);
        if (sh->vel.x == 0 && sh->vel.y == 0 && sh->vel.z == 0)
            d64_mat3_identity(&sm);
        else
            d64_mat3_from_fwd(&sm, sh->vel);

        if (sh->kind == D64_SHOT_LASER) {
            uint16_t outer_col = 0xf801u, inner_col = 0xfde1u; /* L1 Red/Gold */
            if (sh->wp_id == 1u) {
                outer_col = 0xd01fu; inner_col = 0xfc3fu; /* L2 Magenta/Pink */
            } else if (sh->wp_id == 2u || sh->wp_id == 10u) {
                outer_col = 0x843fu; inner_col = 0xb5bfu; /* L3 Blue/LightBlue */
            } else if (sh->wp_id == 3u || sh->wp_id == 25u) {
                outer_col = 0x0721u; inner_col = 0xc7b9u; /* L4 Green/PaleGreen */
            } else if (sh->wp_id == 24u) {
                outer_col = 0xfa01u; inner_col = 0xffe1u; /* Red Hornet Red-Orange */
            } else if (sh->wp_id == 30u) {
                outer_col = 0x07f9u; inner_col = 0xdfffu; /* Super Laser L5 Vivid Green-Cyan */
            } else if (sh->wp_id == 31u) {
                outer_col = 0x07ffu; inner_col = 0xffffu; /* Super Laser L6 Electric Cyan */
            } else if (sh->wp_id == 41u) {
                outer_col = 0xaf21u; inner_col = 0xffe1u; /* PEST / ITSC TI Stream Yellow-Green */
            } else if (sh->wp_id == 43u) {
                outer_col = 0x05ffu; inner_col = 0xdfffu; /* PIG Xenon Cyan-Blue */
            }
            draw_entity_mesh_flags(mb, D64_MESH_LASER_INNER, -1, cam, spos, &sm, inner_col, 0u);
            draw_entity_mesh_flags(mb, D64_MESH_LASER,       -1, cam, spos, &sm, outer_col, D64_GPU_TRANSLUCENT);
        } else if (sh->kind == D64_SHOT_GAUSS) {
            draw_entity_mesh_flags(mb, D64_MESH_LASER_INNER, -1, cam, spos, &sm, 0xffe1u, 0u);
        } else if (sh->kind == D64_SHOT_HELIX) {
            unsigned sslot = spr_slot_or(sb, D64_SPR_D2_HELIX_BLOB, D64_SPR_PLASMA_BLOB);
            unsigned frame = spr_anim_frame(sb, sslot, (gs->tick >> 1) + i);
            draw_sprite_billboard_ex(sb, sslot, frame, cam, spos,
                                     3, 24576, D64_GPU_TRANSLUCENT); /* authentic D2 sprdblb3 */
        } else if (sh->kind == D64_SHOT_PHOENIX) {
            unsigned sslot = spr_slot_or(sb, D64_SPR_D2_PHOENIX_BLOB, D64_SPR_BLOB_03);
            unsigned frame = spr_anim_frame(sb, sslot, (gs->tick >> 1) + i);
            draw_sprite_billboard_ex(sb, sslot, frame, cam, spos,
                                     3, 28672, D64_GPU_TRANSLUCENT); /* authentic D2 phnxblob */
        } else if (sh->kind == D64_SHOT_FUSION) {
            draw_entity_mesh_flags(mb, D64_MESH_FUSION_INNER, -1, cam, spos, &sm, 0xf03fu, 0u);
            draw_entity_mesh_flags(mb, D64_MESH_FUSION,       -1, cam, spos, &sm, 0xb019u, D64_GPU_TRANSLUCENT);
        } else if (sh->kind == D64_SHOT_SPREAD) {
            draw_sprite_billboard_ex(sb, D64_SPR_SPREAD_BLOB, 0u, cam, spos,
                                     3, 21845, D64_GPU_TRANSLUCENT); /* ~1.5 u */
        } else if (sh->kind == D64_SHOT_PLASMA) {
            unsigned frame = spr_anim_frame(sb, D64_SPR_PLASMA_BLOB, (gs->tick >> 1) + i);
            draw_sprite_billboard_ex(sb, D64_SPR_PLASMA_BLOB, frame, cam, spos,
                                     3, 29127, D64_GPU_TRANSLUCENT);
        } else if (sh->kind == D64_SHOT_PROX || sh->kind == D64_SHOT_SMART_MINE) {
            unsigned sslot = (sh->kind == D64_SHOT_SMART_MINE)
                                 ? spr_slot_or(sb, D64_SPR_D2_SMART_MINE, D64_SPR_PROX_BOMB)
                                 : D64_SPR_PROX_BOMB;
            unsigned frame = spr_anim_frame(sb, sslot, (gs->tick >> 2) + i);
            draw_sprite_billboard_ex(sb, sslot, frame, cam, spos,
                                     3, 43691, 0u); /* ~3.0 u opaque cutout */
        } else if (sh->kind == D64_SHOT_CONCUSSION || sh->kind == D64_SHOT_HOMING ||
                   sh->kind == D64_SHOT_SMART || sh->kind == D64_SHOT_MEGA ||
                   sh->kind == D64_SHOT_FLASH || sh->kind == D64_SHOT_GUIDED ||
                   sh->kind == D64_SHOT_MERCURY || sh->kind == D64_SHOT_EARTHSHAKER) {
            unsigned mid = D64_MESH_MISSILE;
            d64_vec3 tail;
            d64_fix ex_sc;
            if (sh->kind == D64_SHOT_HOMING || sh->kind == D64_SHOT_GUIDED || sh->kind == D64_SHOT_MERCURY)
                mid = D64_MESH_HOMING;
            else if (sh->kind == D64_SHOT_SMART)
                mid = D64_MESH_SMART;
            else if (sh->kind == D64_SHOT_MEGA || sh->kind == D64_SHOT_EARTHSHAKER)
                mid = D64_MESH_MISSILE_HVY;
            draw_entity_mesh_flags(mb, mid, -1, cam, spos, &sm, 0xffffu, 0u);
            tail = (d64_vec3){
                spos.x - d64_fix_mul(sm.f.x, 117965), /* -1.8 u */
                spos.y - d64_fix_mul(sm.f.y, 117965),
                spos.z - d64_fix_mul(sm.f.z, 117965)
            };
            ex_sc = (sh->kind == D64_SHOT_MEGA || sh->kind == D64_SHOT_EARTHSHAKER)
                        ? (((gs->tick + i) & 1u) ? 43691 : 32768)
                        : (((gs->tick + i) & 1u) ? 26214 : 19661);
            draw_sprite_billboard_ex(sb, D64_SPR_MUZZLE, (unsigned)((gs->tick + i) % 3u),
                                     cam, tail, 3, ex_sc, D64_GPU_TRANSLUCENT);
        } else if (sh->kind == D64_SHOT_FLARE) {
            uint32_t f_int = 224u + (((gs->tick * 17u) + (i * 53u)) & 31u);
            d64_fix halo_sc;
            if (sh->ttl < 30u)
                f_int = (f_int * (uint32_t)sh->ttl) / 30u;
            halo_sc = (d64_fix)((52429u * f_int) >> 8);
            draw_entity_mesh_flags(mb, D64_MESH_FLARE, -1, cam, spos, &sm, 0xffffu, 0u);
            if (halo_sc > 4096)
                draw_sprite_billboard_ex(sb, D64_SPR_MUZZLE, (unsigned)((gs->tick + i) % 3u),
                                         cam, spos, 3, halo_sc, D64_GPU_TRANSLUCENT);
        } else {
            /* Robot energy blobs, Smart/Smart-Mine plasma, & Earthshaker submunitions. */
            unsigned bslot = (sh->kind == D64_SHOT_SMART_PLASMA) ? D64_SPR_PLASMA_BLOB : D64_SPR_BLOB_03;
            d64_fix bsc = (sh->kind == D64_SHOT_SHAKER_SUB) ? 34000 : 32040;
            if (sh->wp_id == 42u) {
                bslot = spr_slot_or(sb, D64_SPR_D2_DIM_BLOB, D64_SPR_BLOB_02);
                bsc = 26214;
            } else if (sh->wp_id == 46u) {
                bslot = spr_slot_or(sb, D64_SPR_D2_ICE_BLOB, D64_SPR_PLASMA_BLOB);
                bsc = 26214;
            } else if (sh->wp_id == 47u || sh->wp_id == 48u || sh->wp_id == 49u || sh->wp_id == 56u) {
                bslot = spr_slot_or(sb, D64_SPR_D2_SM_BLOB, D64_SPR_PLASMA_BLOB);
            } else if (sh->wp_id == 35u || sh->wp_id == 60u) {
                bslot = spr_slot_or(sb, D64_SPR_D2_OMEGA_BLOB, D64_SPR_BLOB_03);
            } else if (sh->wp_id == 4u) {
                bslot = D64_SPR_BLOB_01;
                bsc = 26214;
            } else if (sh->wp_id == 5u || sh->wp_id == 27u) {
                bslot = D64_SPR_BLOB_02;
                bsc = 26214;
            }
            draw_sprite_billboard_ex(sb, bslot, spr_anim_frame(sb, bslot, (gs->tick >> 1) + i),
                                     cam, spos, 3, bsc, D64_GPU_TRANSLUCENT);
        }
    }

    /* Omega Cannon segmented lightning bolt FX. */
    if (gs->omega_bolt_ttl > 0u) {
        for (int seg_k = 1; seg_k <= 5; ++seg_k) {
            int32_t jx = (((int32_t)((gs->tick * 37u + (uint32_t)seg_k * 13u) & 7u) - 3) * D64_FIX_ONE) >> 2;
            int32_t jy = (((int32_t)((gs->tick * 53u + (uint32_t)seg_k * 19u) & 7u) - 3) * D64_FIX_ONE) >> 2;
            d64_vec3 bp = {
                gs->omega_bolt_p0.x + ((gs->omega_bolt_p1.x - gs->omega_bolt_p0.x) * seg_k) / 6 + jx,
                gs->omega_bolt_p0.y + ((gs->omega_bolt_p1.y - gs->omega_bolt_p0.y) * seg_k) / 6 + jy,
                gs->omega_bolt_p0.z + ((gs->omega_bolt_p1.z - gs->omega_bolt_p0.z) * seg_k) / 6
            };
            draw_sprite_billboard_ex(sb, D64_SPR_SPARK_3, (unsigned)((gs->tick + (uint32_t)seg_k) & 3u),
                                     cam, bp, 3, 28000, D64_GPU_TRANSLUCENT);
        }
    }

    /* Active explosions, per-weapon impact sparks, & muzzle flashes (DSPR v2). */
    for (unsigned i = 0u; i < D64_MAX_FX; ++i) {
        const d64_fx_t *fx = &gs->fx[i];
        if (!fx->active || fx->seg >= lvl->hdr->nsegs || !s_seg_vis_flags[fx->seg])
            continue;
        if (skip_player_idx >= 0 && skip_player_idx < 4 &&
            (fx->flags & D64_FX_HIDE_VIEW((unsigned)skip_player_idx)) != 0u)
            continue;
        unsigned slot = fx->spr_slot;
        if (!sb || !sb->loaded || slot >= sb->hdr->count)
            slot = D64_SPR_EXPLOSION;
        uint32_t max_t      = fx->max_ttl ? (uint32_t)fx->max_ttl : 12u;
        uint32_t elapsed    = (fx->max_ttl > fx->ttl) ? (uint32_t)(fx->max_ttl - fx->ttl) : 0u;
        uint32_t elapsed_q8 = (elapsed << 8) + (uint32_t)s_interp_q8;
        uint32_t max_q8     = max_t << 8;
        if (elapsed_q8 > max_q8) elapsed_q8 = max_q8;
        uint32_t base_sz    = fx->size ? (uint32_t)fx->size : 10u;
        uint32_t rad        = (base_sz * (5u + (elapsed_q8 * 7u) / max_q8)) / 10u;
        if (rad < 2u) rad = 2u;
        if (rad > 36u) rad = 36u;
        unsigned frame = 0u;
        if (sb && sb->loaded && slot < sb->hdr->count) {
            unsigned fc = sb->slots[slot].frame_count;
            if (fc > 1u) {
                frame = (unsigned)((elapsed_q8 * fc) / max_q8);
                if (frame >= fc)
                    frame = fc - 1u;
            }
        }
        uint8_t extra_flags = (fx->flags & D64_FX_TRANSLUCENT) ? (uint8_t)D64_GPU_TRANSLUCENT : 0u;
        if (rad > 18u) {
            if (sb && sb->loaded && slot < sb->hdr->count && sb->hdr->nframes > 0u) {
                const d64_spr_slot_t *sl = &sb->slots[slot];
                uint32_t fi = (uint32_t)sl->frame_first +
                              (sl->frame_count > 1u ? (frame % (uint32_t)sl->frame_count) : 0u);
                if (fi >= sb->hdr->nframes) fi = 0u;
                const d64_spr_entry_t *e = &sb->entries[fi];
                d64_gpu_material_t emat;
                memset(&emat, 0, sizeof(emat));
                emat.texels = sb->base + e->texel_off;
                emat.tlut   = sb->base + e->tlut_off;
                emat.width  = e->width;
                emat.height = e->height;
                emat.format = e->format;
                emat.flags  = (uint8_t)(e->flags | D64_GPU_TWO_SIDED | extra_flags);
                emat.flat   = e->avg_color;
                draw_large_billboard(&emat, cam, fx->pos, (int32_t)rad);
            }
        } else {
            int32_t shift = (rad > 9u) ? 1 : ((rad > 4u) ? 2 : 3);
            int32_t max_r = (shift == 1) ? 18 : 9;
            d64_fix scale = (shift == 3)
                                ? (d64_fix)(((int64_t)rad * D64_FIX_ONE * 2) / 9)
                                : (d64_fix)(((int64_t)rad * D64_FIX_ONE) / max_r);
            draw_sprite_billboard_ex(sb, slot, frame, cam, fx->pos, shift, scale, extra_flags);
        }
    }

    /* Stage 2 (D64_EXIT_LOOKBACK): approaching 3D Pyro-GX & pulsing engine glow seen head-on! */
    if (gs->exit_seq_active && gs->exit_stage == D64_EXIT_LOOKBACK) {
        const d64_ship_t *p0 = &gs->players[0];
        d64_vec3 tail = {
            p0->pos.x - d64_fix_mul(p0->orient.f.x, 294912), /* -4.5 u */
            p0->pos.y - d64_fix_mul(p0->orient.f.y, 294912),
            p0->pos.z - d64_fix_mul(p0->orient.f.z, 294912)
        };
        d64_fix glow_scale = ((gs->tick & 1u) != 0u) ? 45875 : 32768;
        draw_entity_mesh(mb, D64_MESH_SHIP, cam, p0->pos, &p0->orient, 0xffffu);
        draw_sprite_billboard_scaled(sb, D64_SPR_EXPLOSION, (unsigned)(gs->tick & 3u),
                                     cam, tail, 3, glow_scale);
    } else if (!gs->exit_seq_active && gs->player_count >= 2u) {
        /* In multiplayer split-screen, render other alive ships with real Pyro-GX POF! */
        for (unsigned other = 0u; other < gs->player_count; ++other) {
            const d64_ship_t *osh;
            if ((int)other == skip_player_idx) continue;
            osh = &gs->players[other];
            if (osh->alive && osh->seg < lvl->hdr->nsegs && s_seg_vis_flags[osh->seg])
                draw_entity_mesh(mb, D64_MESH_SHIP, cam, osh->pos, &osh->orient,
                                 (other & 1u) ? 0xcfffu : 0xffffu);
        }
    }
}

void d64_render_world_ex(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                         const d64_ship_t *cam, const d64_gpu_viewport_t *vp,
                         d64_vis_set_t *vis_out)
{
    d64_ship_t interp_cam;
    if (!lvl || !lvl->loaded || !gs || !cam || !vp)
        return;
    if (s_pip_skip_shot >= 0 && s_interp_q8 > 0u) {
        interp_cam = *cam;
        interp_cam.pos = interp_vel_pos(cam->pos, cam->vel);
        cam = &interp_cam;
    }
    render_world_internal(lvl, gs, cam, -1, vp, vis_out);
}

void d64_render_view(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                     unsigned player_idx, const d64_gpu_viewport_t *vp,
                     d64_vis_set_t *vis_out)
{
    const d64_ship_t *cam;
    d64_ship_t exit_cam_ship;
    d64_ship_t shaken_cam;

    if (!lvl || !lvl->loaded || !gs || !vp || player_idx >= gs->player_count)
        return;
    cam = &gs->players[player_idx];

    if (gs->exit_seq_active && gs->exit_stage >= D64_EXIT_LOOKBACK) {
        memset(&exit_cam_ship, 0, sizeof(exit_cam_ship));
        exit_cam_ship.pos    = gs->exit_cam_pos;
        exit_cam_ship.orient = gs->exit_cam_orient;
        exit_cam_ship.seg    = gs->exit_cam_seg;
        exit_cam_ship.alive  = 1u;
        cam = &exit_cam_ship;
    }

    if (gs->shake_ticks > 0u) {
        uint32_t rng = gs->tick * 1103515245u + 12345u;
        d64_fix amp = (gs->shake_ticks > 15u) ? 49152 : 24576;
        d64_fix ox = (rng & (1u << 16)) ? amp : -amp;
        d64_fix oy = (rng & (1u << 17)) ? amp : -amp;
        shaken_cam = *cam;
        shaken_cam.pos.x += d64_fix_mul(cam->orient.r.x, ox) + d64_fix_mul(cam->orient.u.x, oy);
        shaken_cam.pos.y += d64_fix_mul(cam->orient.r.y, ox) + d64_fix_mul(cam->orient.u.y, oy);
        shaken_cam.pos.z += d64_fix_mul(cam->orient.r.z, ox) + d64_fix_mul(cam->orient.u.z, oy);
        cam = &shaken_cam;
    }

    /* Stages 3 & 4: Planet Surface Exterior Scene (stars, Earth/Sun, 16x16 terrain, exit POF, ship). */
    if (gs->exit_seq_active &&
        (gs->exit_stage == D64_EXIT_OUTSIDE || gs->exit_stage == D64_EXIT_STOPPED)) {
        render_exterior_scene(lvl, gs, cam, vp, vis_out);
        return;
    }

    render_world_internal(lvl, gs, cam, (int)player_idx, vp, vis_out);
}

void d64_render_hud_player_strip(const d64_ship_t *sh, int y_top, int height, const char *label)
{
    static const char *wp_names[D64_WP_COUNT]   = {
        "LSR", "VLC", "SPR", "PLS", "FUS", "GAU", "HLX", "PHX", "OMG"
    };
    static const char *sec_names[D64_SEC_COUNT] = {
        "CNC", "HMG", "PRX", "SMT", "MGA", "FLS", "GUI", "SMN", "MRC", "ESH"
    };
    int cx = 160;
    int cy = y_top + height / 2;

    /* Crisp center crosshair. */
    d64_gpu_2d_fill(cx - 5, cy, 4, 1, 0x07e1u);
    d64_gpu_2d_fill(cx + 2, cy, 4, 1, 0x07e1u);
    d64_gpu_2d_fill(cx, cy - 4, 1, 3, 0x07e1u);
    d64_gpu_2d_fill(cx, cy + 2, 1, 3, 0x07e1u);

    /* Damage flash / Fusion charge cockpit tint / invulnerability border. */
    if (sh->flash_ticks > 0) {
        d64_gpu_2d_fill(0, y_top, 320, 3, 0xf801u);
        d64_gpu_2d_fill(0, y_top + height - 3, 320, 3, 0xf801u);
    } else if (sh->fusion_charge > 0u) {
        int thick = (sh->fusion_charge >= 60u) ? 4 : ((sh->fusion_charge >= 30u) ? 3 : 2);
        uint16_t fcol = (sh->fusion_charge >= 60u)
                            ? (((sh->fusion_charge >> 1) & 1u) ? 0xf83fu : 0xf03fu)
                            : (((sh->fusion_charge >> 2) & 1u) ? 0xb019u : 0xf03fu);
        d64_gpu_2d_fill(0, y_top, 320, thick, fcol);
        d64_gpu_2d_fill(0, y_top + height - thick, 320, thick, fcol);
    } else if (sh->invuln_ticks > 0) {
        d64_gpu_2d_fill(0, y_top, 320, 2, 0xffe1u);
    }

    int bar_y = y_top + height - 14;
    /* Shield bar (bottom-left). */
    d64_gpu_2d_fill(6, bar_y - 2, 58, 12, 0x1083u);
    int sw = (sh->shields * 54) / 100;
    if (sw > 54) sw = 54;
    if (sw > 0) d64_gpu_2d_fill(8, bar_y, sw, 8, sh->shields > 30 ? 0x05ffu : 0xf801u);

    /* Energy bar (bottom-right). */
    d64_gpu_2d_fill(256, bar_y - 2, 58, 12, 0x1083u);
    int ew = (sh->energy * 54) / 100;
    if (ew > 54) ew = 54;
    if (ew > 0) d64_gpu_2d_fill(258, bar_y, ew, 8, 0xffc1u);

    /* Collected Key badges above shield bar! */
    int ky = bar_y - 12;
    d64_gpu_2d_fill(6,  ky, 10, 8, (sh->keys & D64_KEY_BLUE) ? 0x03ffu : 0x1083u);
    d64_gpu_2d_fill(18, ky, 10, 8, (sh->keys & D64_KEY_GOLD) ? 0xffe1u : 0x1083u);
    d64_gpu_2d_fill(30, ky, 10, 8, (sh->keys & D64_KEY_RED)  ? 0xf801u : 0x1083u);
    if (sh->keys & D64_KEY_BLUE) d64_font_draw(8,  ky, 1, 0x0001u, "B");
    if (sh->keys & D64_KEY_GOLD) d64_font_draw(20, ky, 1, 0x0001u, "G");
    if (sh->keys & D64_KEY_RED)  d64_font_draw(32, ky, 1, 0xffffu, "R");

    /* Descent 2 Afterburner gauge & Headlight indicator when owned. */
    if (sh->d2_flags & D64_D2_AFTERBURNER) {
        int abw = ((int)sh->afterburner_charge * 36) / 255;
        uint16_t ab_col = sh->ab_active ? 0xf801u : 0x07ffu;
        d64_gpu_2d_fill(46, ky, 40, 8, 0x1083u);
        if (abw > 0)
            d64_gpu_2d_fill(48, ky + 1, abw, 6, ab_col);
        d64_font_draw(88, ky, 1, ab_col, "AB");
    }
    if (sh->d2_flags & D64_D2_HEADLIGHT_ON)
        d64_font_draw(106, ky, 1, 0xffe1u, "HL");

    /* Fusion charge gauge bar (centered above ship readout when charging). */
    if (sh->fusion_charge > 0u) {
        int chg = sh->fusion_charge > 60u ? 60 : (int)sh->fusion_charge;
        int cw = (chg * 64) / 60;
        uint16_t ccol = (sh->fusion_charge > 60u)
                            ? (((sh->fusion_charge >> 1) & 1u) ? 0xf801u : 0xffe1u)
                            : 0xf83fu;
        d64_gpu_2d_fill(126, ky, 68, 8, 0x1083u);
        if (cw > 0)
            d64_gpu_2d_fill(128, ky + 1, cw, 6, ccol);
    }

    /* Weapon readout above energy bar! */
    char wbuf[36];
    const char *pn = sh->weapon < D64_WP_COUNT ? wp_names[sh->weapon] : "LSR";
    const char *sn = sh->sec_weapon < D64_SEC_COUNT ? sec_names[sh->sec_weapon] : "CNC";
    uint8_t sa = sh->sec_weapon < D64_SEC_COUNT ? sh->sec_ammo[sh->sec_weapon] : 0u;
    if (sh->weapon == D64_WP_LASER) {
        if (sh->laser_level >= 5u) {
            d64_snprintf(wbuf, sizeof(wbuf), "SL%u%s %s:%u",
                         (unsigned)sh->laser_level, sh->quad_lasers ? "Q" : "", sn, (unsigned)sa);
        } else {
            d64_snprintf(wbuf, sizeof(wbuf), "%s%u%s %s:%u",
                         pn, (unsigned)sh->laser_level, sh->quad_lasers ? "Q" : "", sn, (unsigned)sa);
        }
    } else if (sh->weapon == D64_WP_VULCAN || sh->weapon == D64_WP_GAUSS) {
        d64_snprintf(wbuf, sizeof(wbuf), "%s:%u %s:%u", pn, (unsigned)sh->vulcan_ammo, sn, (unsigned)sa);
    } else if (sh->weapon == D64_WP_OMEGA) {
        d64_snprintf(wbuf, sizeof(wbuf), "%s:%u %s:%u", pn, (unsigned)sh->omega_charge, sn, (unsigned)sa);
    } else {
        d64_snprintf(wbuf, sizeof(wbuf), "%s %s:%u", pn, sn, (unsigned)sa);
    }
    d64_font_draw(204, ky, 1, 0x2fe9u, wbuf);

    char info[44];
    d64_snprintf(info, sizeof(info), "%s SH:%d EN:%d L:%u",
                 label, (int)sh->shields, (int)sh->energy, (unsigned)sh->lives);
    d64_font_draw(70, bar_y, 1, 0xffffu, info);
}

void d64_render_hud_1p(const d64_game_state_t *gs, const d64_render_stats_t *st)
{
    char top[64];
    d64_gpu_2d_begin();

    if (gs->exit_seq_active) {
        if (gs->exit_stage == D64_EXIT_FLYTHROUGH) {
            d64_render_hud_player_strip(&gs->players[0], 0, 240, "P1");
            d64_font_draw_centered(160, 14, 1, 0xffe1u, "EXIT SEQUENCE");
        } else {
            /* Cinematic 24 px top & bottom black letterbox bars (LOOKBACK / OUTSIDE / STOPPED). */
            d64_gpu_2d_fill(0, 0, 320, 24, 0x0001u);
            d64_gpu_2d_fill(0, 216, 320, 24, 0x0001u);
        }
        (void)st;
        return;
    }

    d64_render_hud_player_strip(&gs->players[0], 0, 240, "P1");

    d64_snprintf(top, sizeof(top), "LVL%u SCR:%lu H:%u/%u %s",
                 (unsigned)(gs->level_index + 1u),
                 (unsigned long)gs->players[0].score,
                 (unsigned)gs->hostages_rescued,
                 (unsigned)gs->hostages_total,
                 sys_display_modes() > 1u ? "8MB" : "4MB");
    d64_font_draw(6, 6, 1, 0xffe1u, top);

    if (gs->reactor_destroyed && !gs->level_complete) {
        uint32_t sec = gs->countdown_ticks / D64_TICK_HZ;
        uint32_t dec = ((gs->countdown_ticks % D64_TICK_HZ) * 10u) / D64_TICK_HZ;
        char cbuf[36];
        uint16_t col = ((gs->tick >> 2) & 1u) ? 0xf801u : 0xffe1u;
        d64_snprintf(cbuf, sizeof(cbuf), "SELF-DESTRUCT: %lu.%lu SEC", (unsigned long)sec, (unsigned long)dec);
        d64_gpu_2d_fill(74, 18, 172, 12, 0x3001u);
        d64_font_draw(82, 20, 1, col, cbuf);
    }

    if (gs->hud_msg_ticks > 0u && gs->hud_msg[0]) {
        int y = gs->reactor_destroyed ? 34 : 18;
        d64_font_draw(10, y, 1, 0x2fe9u, gs->hud_msg);
    }
    (void)st;
}

static int seg_is_visited(const d64_game_state_t *gs, uint16_t seg)
{
    if (!gs || seg >= D64_MAX_SEGS)
        return 0;
    return (gs->visited_segs[seg >> 3] & (1u << (seg & 7u))) != 0u;
}

void d64_render_automap(const d64_level_view_t *lvl, const d64_game_state_t *gs)
{
    const int box_x = 16, box_y = 16, box_w = 288, box_h = 208;
    const int cx = 160, cy = 120;
    const int min_x = box_x + 8, max_x = box_x + box_w - 8;
    const int min_y = box_y + 18, max_y = box_y + box_h - 18;
    int32_t px, pz;
    uint16_t s, i;
    unsigned edge_budget = 240u;

    d64_gpu_2d_begin();
    d64_gpu_2d_fill(box_x, box_y, box_w, box_h, 0x0843u);
    d64_gpu_2d_fill(box_x, box_y, box_w, 2, 0x2fe9u);
    d64_gpu_2d_fill(box_x, box_y + box_h - 2, box_w, 2, 0x2fe9u);
    d64_gpu_2d_fill(box_x, box_y, 2, box_h, 0x2fe9u);
    d64_gpu_2d_fill(box_x + box_w - 2, box_y, 2, box_h, 0x2fe9u);

    d64_font_draw(box_x + 8, box_y + 5, 1, 0x2fe9u, "AUTOMAP");
    d64_font_draw(box_x + 124, box_y + 5, 1, 0xdedbu, "B:PAUSE  START:PLAY");

    if (!lvl || !lvl->loaded || !gs)
        return;

    px = D64_F2I(gs->players[0].pos.x);
    pz = D64_F2I(gs->players[0].pos.z);

    /* Visited segment connections (dark green dots) and centers (green / gold FUELCEN). */
    for (s = 0u; s < lvl->hdr->nsegs; ++s) {
        const d64_seg_t *seg = &lvl->segs[s];
        int sx, sy;
        if (!seg_is_visited(gs, s))
            continue;
        sx = cx + (seg->sphere_center[0] - px) / 3;
        sy = cy - (seg->sphere_center[2] - pz) / 3;
        if (sx < min_x || sx > max_x || sy < min_y || sy > max_y)
            continue;

        for (i = 0u; i < seg->portal_count && edge_budget > 0u; ++i) {
            const d64_portal_t *pt = &lvl->portals[seg->portal_first + i];
            int nx, ny, step;
            if (pt->neighbor_seg <= s || pt->neighbor_seg >= lvl->hdr->nsegs)
                continue;
            if (!seg_is_visited(gs, pt->neighbor_seg))
                continue;
            nx = cx + (lvl->segs[pt->neighbor_seg].sphere_center[0] - px) / 3;
            ny = cy - (lvl->segs[pt->neighbor_seg].sphere_center[2] - pz) / 3;
            for (step = 1; step <= 3; ++step) {
                int lx = sx + ((nx - sx) * step) / 4;
                int ly = sy + ((ny - sy) * step) / 4;
                if (lx >= min_x && lx <= max_x && ly >= min_y && ly <= max_y)
                    d64_gpu_2d_fill(lx, ly, 2, 2, 0x1545u);
            }
            edge_budget--;
        }

        if (seg->flags & D64_SEG_FLAG_FUELCEN)
            d64_gpu_2d_fill(sx - 2, sy - 2, 5, 5, 0xffe1u);
        else
            d64_gpu_2d_fill(sx - 1, sy - 1, 3, 3, 0x2fe9u);
    }

    /* Key-locked doors (Blue / Gold / Red) & Exit trigger marker. */
    uint16_t pulse_red = ((gs->tick >> 2) & 1u) ? 0xf801u : 0xffe1u;
    for (i = 0u; i < gs->ndoors; ++i) {
        const d64_door_t *dr = &gs->doors[i];
        int dx = cx + (dr->center[0] - px) / 3;
        int dy = cy - (dr->center[2] - pz) / 3;
        int vis = seg_is_visited(gs, dr->seg0) || seg_is_visited(gs, dr->seg1);
        if (dx < min_x || dx > max_x || dy < min_y || dy > max_y)
            continue;
        if (dr->trig_kind == D64_TRIG_EXIT && (vis || gs->reactor_destroyed)) {
            d64_gpu_2d_fill(dx - 3, dy - 3, 7, 7, pulse_red);
            continue;
        }
        if (!vis || !d64_door_blocks(gs, (uint8_t)i))
            continue;
        if (dr->key_flags & D64_KEY_BLUE)
            d64_gpu_2d_fill(dx - 2, dy - 2, 5, 5, 0x03ffu);
        else if (dr->key_flags & D64_KEY_GOLD)
            d64_gpu_2d_fill(dx - 2, dy - 2, 5, 5, 0xffe1u);
        else if (dr->key_flags & D64_KEY_RED)
            d64_gpu_2d_fill(dx - 2, dy - 2, 5, 5, 0xf801u);
    }

    /* Reactor / Boss marker (pulsing red when visited). */
    for (i = 0u; i < gs->nrobots; ++i) {
        const d64_robot_t *r = &gs->robots[i];
        int rx, ry;
        if (!r->active || (r->ent_type != D64_ENT_REACTOR && !r->is_boss))
            continue;
        if (!seg_is_visited(gs, r->seg))
            continue;
        rx = cx + (D64_F2I(r->pos.x) - px) / 3;
        ry = cy - (D64_F2I(r->pos.z) - pz) / 3;
        if (rx >= min_x && rx <= max_x && ry >= min_y && ry <= max_y)
            d64_gpu_2d_fill(rx - 3, ry - 3, 7, 7, pulse_red);
    }

    /* Player 1 ship marker & heading arrow (yellow) at center. */
    {
        const d64_ship_t *p1 = &gs->players[0];
        int hx = (int)(((int64_t)p1->orient.f.x * 7) >> 16);
        int hy = -(int)(((int64_t)p1->orient.f.z * 7) >> 16);
        d64_gpu_2d_fill(cx - 2, cy - 2, 5, 5, 0xffe1u);
        d64_gpu_2d_fill(cx + (hx / 2) - 1, cy + (hy / 2) - 1, 3, 3, 0xffe1u);
        d64_gpu_2d_fill(cx + hx - 1, cy + hy - 1, 3, 3, 0xffffu);
    }

    d64_font_draw(box_x + 8, box_y + box_h - 13, 1, 0x2fe9u, "MINE");
    d64_font_draw(box_x + 56, box_y + box_h - 13, 1, 0xffe1u, "FUEL");
    d64_font_draw(box_x + 104, box_y + box_h - 13, 1, 0x03ffu, "KEYS");
    d64_font_draw(box_x + 156, box_y + box_h - 13, 1, 0xf801u, "REACTOR/EXIT");
}

void d64_render_frame_1p(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                         d64_render_stats_t *stats)
{
    d64_render_stats_t local;
    memset(&local, 0, sizeof(local));
    d64_gpu_viewport_t vp = { 0, 0, (int16_t)sys_display_width(), (int16_t)sys_display_height() };
    d64_vis_set_t vis;
    memset(&vis, 0, sizeof(vis));

    uint16_t clear_col = (gs && gs->exit_seq_active &&
                          (gs->exit_stage == D64_EXIT_OUTSIDE || gs->exit_stage == D64_EXIT_STOPPED))
                             ? 0x0001u
                             : 0x0841u;
    d64_gpu_frame_begin(clear_col, 1);
    d64_render_view(lvl, gs, 0u, &vp, &vis);
    local.vis_segs = vis.count;
    local.portals_culled = vis.portals_culled;
    d64_render_hud_1p(gs, &local);
    d64_gpu_frame_end(&local.gpu);
    if (stats)
        *stats = local;
}

void d64_render_frame_split(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                            d64_render_stats_t *stats)
{
    g_split_lvl = lvl;
    g_split_gs = gs;
    (void)code_call("split", 0u);
    if (stats)
        *stats = g_split_stats;
}
