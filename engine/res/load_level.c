/* SPDX-License-Identifier: MIT */
/* TLB code unit `load`: zero-parse-pass cart DMA loader for DLVL/DTEX/DMSH/DUI8/DBRF/DSFX.
 * On big-endian N64 cart, DMA'd buffers map directly to native C structs with zero conversion.
 * On little-endian host builds (D64_HOST=1), performs in-place big-endian -> native swaps. */
#include <string.h>
#include "d64/io.h"
#include "d64/mem.h"
#include "d64/pack.h"
#include "d64/res.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/res/res_internal.h"

#ifdef D64_HOST
static uint16_t sw16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t sw32(uint32_t v)
{
    return ((v & 0xff000000u) >> 24) | ((v & 0x00ff0000u) >> 8) |
           ((v & 0x0000ff00u) << 8)  | ((v & 0x000000ffu) << 24);
}
static int16_t sws16(int16_t v) { return (int16_t)sw16((uint16_t)v); }
static int32_t sws32(int32_t v) { return (int32_t)sw32((uint32_t)v); }

static void swap_vtx_array(d64_gpu_vtx_t *v, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) {
        v[i].x = sws16(v[i].x);
        v[i].y = sws16(v[i].y);
        v[i].z = sws16(v[i].z);
        v[i].pad = sws16(v[i].pad);
        v[i].s = sws16(v[i].s);
        v[i].t = sws16(v[i].t);
        v[i].rg = sw16(v[i].rg);
        v[i].ba = sw16(v[i].ba);
    }
}

static void swap_part_array(d64_gpu_part_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) {
        p[i].vtx_first = sw16(p[i].vtx_first);
        p[i].vtx_count = sw16(p[i].vtx_count);
        p[i].idx_first = sw16(p[i].idx_first);
        p[i].tri_count = sw16(p[i].tri_count);
    }
}

static void fixup_level_endian(uint8_t *buf)
{
    d64_lvl_hdr_t *h = (d64_lvl_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->level_index = sw16(h->level_index);
    h->nsegs = sw16(h->nsegs);
    h->nbatches = sw16(h->nbatches);
    h->nparts = sw16(h->nparts);
    h->nverts = sw32(h->nverts);
    h->nindices = sw32(h->nindices);
    h->nportals = sw16(h->nportals);
    h->ncoll_tris = sw16(h->ncoll_tris);
    h->nrobots = sw16(h->nrobots);
    h->nitems = sw16(h->nitems);
    h->ndoors = sw16(h->ndoors);
    h->nmaterials = sw16(h->nmaterials);
    h->spawn_seg = sw16(h->spawn_seg);
    h->flags = sw16(h->flags);
    for (int i = 0; i < 3; ++i) h->spawn_pos[i] = sws32(h->spawn_pos[i]);
    for (int i = 0; i < 9; ++i) h->spawn_orient[i] = sws32(h->spawn_orient[i]);
    for (int i = 0; i < 3; ++i) h->aabb_min[i] = sws16(h->aabb_min[i]);
    for (int i = 0; i < 3; ++i) h->aabb_max[i] = sws16(h->aabb_max[i]);
    h->off_segs = sw32(h->off_segs);
    h->off_batches = sw32(h->off_batches);
    h->off_parts = sw32(h->off_parts);
    h->off_verts = sw32(h->off_verts);
    h->off_indices = sw32(h->off_indices);
    h->off_portals = sw32(h->off_portals);
    h->off_coll = sw32(h->off_coll);
    h->off_robots = sw32(h->off_robots);
    h->off_items = sw32(h->off_items);
    h->off_doors = sw32(h->off_doors);
    h->total_bytes = sw32(h->total_bytes);
    h->nmatcens = sw16(h->nmatcens);
    h->npanels = sw16(h->npanels);
    h->off_matcens = sw32(h->off_matcens);
    h->off_panels = sw32(h->off_panels);
    h->ntriggers = sw16(h->ntriggers);
    h->off_triggers = sw32(h->off_triggers);
    {
        d64_exit_exterior_t *ex = &h->exit_ext;
        ex->valid = sw16(ex->valid);
        ex->exit_seg = sw16(ex->exit_seg);
        for (int i = 0; i < 3; ++i) {
            ex->exit_point[i]        = sws32(ex->exit_point[i]);
            ex->exit_side_point[i]   = sws32(ex->exit_side_point[i]);
            ex->exit_ground_point[i] = sws32(ex->exit_ground_point[i]);
            ex->sat_dir[i]           = sws32(ex->sat_dir[i]);
            ex->station_dir[i]       = sws32(ex->station_dir[i]);
        }
        for (int i = 0; i < 9; ++i) {
            ex->exit_orient[i]    = sws32(ex->exit_orient[i]);
            ex->surface_orient[i] = sws32(ex->surface_orient[i]);
        }
        ex->sat_size        = sw16(ex->sat_size);
        ex->terrain_mat     = sw16(ex->terrain_mat);
        ex->sat_mat         = sw16(ex->sat_mat);
        ex->terr_part_first = sw16(ex->terr_part_first);
        ex->terr_part_count = sw16(ex->terr_part_count);
    }

    d64_seg_t *segs = (d64_seg_t *)(buf + h->off_segs);
    for (uint32_t i = 0; i < h->nsegs; ++i) {
        for (int k = 0; k < 3; ++k) {
            segs[i].sphere_center[k] = sws16(segs[i].sphere_center[k]);
            segs[i].aabb_min[k] = sws16(segs[i].aabb_min[k]);
            segs[i].aabb_max[k] = sws16(segs[i].aabb_max[k]);
        }
        segs[i].sphere_radius = sw16(segs[i].sphere_radius);
        for (int k = 0; k < 6; ++k) segs[i].children[k] = sw16(segs[i].children[k]);
        segs[i].batch_first = sw16(segs[i].batch_first);
        segs[i].batch_count = sw16(segs[i].batch_count);
        segs[i].portal_first = sw16(segs[i].portal_first);
        segs[i].portal_count = sw16(segs[i].portal_count);
        segs[i].coll_first = sw16(segs[i].coll_first);
        segs[i].coll_count = sw16(segs[i].coll_count);
        segs[i].static_light = sws16(segs[i].static_light);
        segs[i].flags = sw16(segs[i].flags);
    }

    d64_seg_batch_t *b = (d64_seg_batch_t *)(buf + h->off_batches);
    for (uint32_t i = 0; i < h->nbatches; ++i) {
        b[i].material_id = sw16(b[i].material_id);
        b[i].part_first = sw16(b[i].part_first);
        b[i].part_count = sw16(b[i].part_count);
        b[i].flags = sw16(b[i].flags);
    }

    swap_part_array((d64_gpu_part_t *)(buf + h->off_parts), h->nparts);
    swap_vtx_array((d64_gpu_vtx_t *)(buf + h->off_verts), h->nverts);

    d64_portal_t *pt = (d64_portal_t *)(buf + h->off_portals);
    for (uint32_t i = 0; i < h->nportals; ++i) {
        pt[i].neighbor_seg = sw16(pt[i].neighbor_seg);
        for (int k = 0; k < 3; ++k) pt[i].plane_n[k] = sws16(pt[i].plane_n[k]);
        pt[i].plane_d = sws32(pt[i].plane_d);
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 3; ++k)
                pt[i].verts[c][k] = sws16(pt[i].verts[c][k]);
    }

    d64_coll_tri_t *ct = (d64_coll_tri_t *)(buf + h->off_coll);
    for (uint32_t i = 0; i < h->ncoll_tris; ++i) {
        for (int k = 0; k < 3; ++k) {
            ct[i].v0[k] = sws16(ct[i].v0[k]);
            ct[i].v1[k] = sws16(ct[i].v1[k]);
            ct[i].v2[k] = sws16(ct[i].v2[k]);
            ct[i].n[k] = sws16(ct[i].n[k]);
        }
        ct[i].d = sws32(ct[i].d);
        ct[i].radius_pad = sws16(ct[i].radius_pad);
        ct[i].side_flags = sw16(ct[i].side_flags);
    }

    d64_entity_spawn_t *rb = (d64_entity_spawn_t *)(buf + h->off_robots);
    for (uint32_t i = 0; i < h->nrobots; ++i) {
        rb[i].segnum = sw16(rb[i].segnum);
        for (int k = 0; k < 3; ++k) {
            rb[i].pos[k] = sws32(rb[i].pos[k]);
            rb[i].fwd[k] = sws16(rb[i].fwd[k]);
            rb[i].up[k]  = sws16(rb[i].up[k]);
        }
    }

    d64_entity_spawn_t *it = (d64_entity_spawn_t *)(buf + h->off_items);
    for (uint32_t i = 0; i < h->nitems; ++i) {
        it[i].segnum = sw16(it[i].segnum);
        for (int k = 0; k < 3; ++k) {
            it[i].pos[k] = sws32(it[i].pos[k]);
            it[i].fwd[k] = sws16(it[i].fwd[k]);
            it[i].up[k]  = sws16(it[i].up[k]);
        }
    }

    d64_door_spawn_t *dr = (d64_door_spawn_t *)(buf + h->off_doors);
    for (uint32_t i = 0; i < h->ndoors; ++i) {
        dr[i].seg0 = sw16(dr[i].seg0);
        dr[i].seg1 = sw16(dr[i].seg1);
        for (int k = 0; k < 3; ++k) {
            dr[i].center[k] = sws16(dr[i].center[k]);
            dr[i].half_extents[k] = sws16(dr[i].half_extents[k]);
        }
        dr[i].material_id = sw16(dr[i].material_id);
        dr[i].hp = sws16(dr[i].hp);
        dr[i].trig_mask = sw16(dr[i].trig_mask);
        dr[i].unlock_mask = sw16(dr[i].unlock_mask);
        dr[i].part_idx = sw16(dr[i].part_idx);
        for (int c = 0; c < 4; ++c) {
            for (int k = 0; k < 3; ++k)
                dr[i].verts[c][k] = sws16(dr[i].verts[c][k]);
            dr[i].uv[c][0] = sws16(dr[i].uv[c][0]);
            dr[i].uv[c][1] = sws16(dr[i].uv[c][1]);
        }
        for (unsigned k = 0u; k < D64_DOOR_MAX_FRAMES; ++k)
            dr[i].anim_mats[k] = sw16(dr[i].anim_mats[k]);
    }

    if (h->nmatcens > 0u) {
        d64_matcen_spawn_t *mc = (d64_matcen_spawn_t *)(buf + h->off_matcens);
        for (uint32_t i = 0; i < h->nmatcens; ++i) {
            mc[i].robot_flags = sw32(mc[i].robot_flags);
            mc[i].robot_flags_hi = sw32(mc[i].robot_flags_hi);
            mc[i].segnum = sw16(mc[i].segnum);
        }
    }

    if (h->npanels > 0u) {
        d64_panel_t *pn = (d64_panel_t *)(buf + h->off_panels);
        for (uint32_t i = 0; i < h->npanels; ++i) {
            pn[i].seg = sw16(pn[i].seg);
            pn[i].batch_idx = sw16(pn[i].batch_idx);
            pn[i].dest_mat = sw16(pn[i].dest_mat);
            for (int k = 0; k < 3; ++k)
                pn[i].center[k] = sws16(pn[i].center[k]);
        }
    }

    if (h->ntriggers > 0u) {
        d64_trig_spawn_t *tr = (d64_trig_spawn_t *)(buf + h->off_triggers);
        for (uint32_t i = 0; i < h->ntriggers; ++i) {
            tr[i].src_seg       = sw16(tr[i].src_seg);
            tr[i].src_door_idx  = sw16(tr[i].src_door_idx);
            tr[i].src_panel_idx = sw16(tr[i].src_panel_idx);
            tr[i].dest_mat      = sw16(tr[i].dest_mat);
            for (int k = 0; k < 3; ++k)
                tr[i].src_center[k] = sws16(tr[i].src_center[k]);
            for (unsigned k = 0u; k < D64_MAX_TRIG_LINKS; ++k)
                tr[i].targets[k] = sw16(tr[i].targets[k]);
        }
    }
}

static void fixup_tex_endian(uint8_t *buf)
{
    d64_tex_hdr_t *h = (d64_tex_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw16(h->count);
    h->total_bytes = sw32(h->total_bytes);
    d64_tex_entry_t *e = (d64_tex_entry_t *)(buf + sizeof(*h));
    for (uint32_t i = 0; i < h->count; ++i) {
        e[i].texel_off = sw32(e[i].texel_off);
        e[i].tlut_off = sw32(e[i].tlut_off);
        e[i].width = sw16(e[i].width);
        e[i].height = sw16(e[i].height);
        e[i].avg_color = sw16(e[i].avg_color);
    }
}

static void fixup_mesh_endian(uint8_t *buf)
{
    d64_mesh_hdr_t *h = (d64_mesh_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw16(h->count);
    h->nparts = sw16(h->nparts);
    h->off_entries = sw32(h->off_entries);
    h->off_parts = sw32(h->off_parts);
    h->off_part_meta = sw32(h->off_part_meta);
    h->off_verts = sw32(h->off_verts);
    h->off_indices = sw32(h->off_indices);
    h->total_bytes = sw32(h->total_bytes);
    h->nrigs = sw16(h->nrigs);
    h->off_rigs = sw32(h->off_rigs);
    d64_mesh_entry_t *e = (d64_mesh_entry_t *)(buf + h->off_entries);
    uint32_t max_parts = h->nparts;
    for (uint32_t i = 0; i < h->count; ++i) {
        e[i].part_first = sw16(e[i].part_first);
        e[i].part_count = sw16(e[i].part_count);
        e[i].flat_color = sw16(e[i].flat_color);
        if ((uint32_t)e[i].part_first + e[i].part_count > max_parts)
            max_parts = (uint32_t)e[i].part_first + e[i].part_count;
    }
    swap_part_array((d64_gpu_part_t *)(buf + h->off_parts), max_parts);
    d64_mesh_part_meta_t *pm = (d64_mesh_part_meta_t *)(buf + h->off_part_meta);
    for (uint32_t i = 0; i < max_parts; ++i)
        pm[i].tex_id = sw16(pm[i].tex_id);
    uint32_t nverts = (h->off_indices - h->off_verts) / (uint32_t)sizeof(d64_gpu_vtx_t);
    swap_vtx_array((d64_gpu_vtx_t *)(buf + h->off_verts), nverts);
    if (h->nrigs > 0u && h->off_rigs > 0u && h->off_rigs < h->total_bytes) {
        d64_mesh_rig_t *rigs = (d64_mesh_rig_t *)(buf + h->off_rigs);
        for (uint32_t i = 0u; i < h->nrigs; ++i) {
            for (int s = 0; s < 10; ++s) {
                for (int k = 0; k < 3; ++k)
                    rigs[i].offset[s][k] = sws16(rigs[i].offset[s][k]);
            }
        }
    }
}

static void fixup_sprites_endian(uint8_t *buf)
{
    d64_spr_hdr_t *h = (d64_spr_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw16(h->count);
    h->nframes = sw16(h->nframes);
    h->total_bytes = sw32(h->total_bytes);
    d64_spr_slot_t *sl = (d64_spr_slot_t *)(buf + sizeof(*h));
    for (uint32_t i = 0; i < h->count; ++i) {
        sl[i].frame_first = sw16(sl[i].frame_first);
        sl[i].avg_color = sw16(sl[i].avg_color);
    }
    d64_spr_entry_t *e = (d64_spr_entry_t *)(buf + sizeof(*h) + (size_t)h->count * sizeof(d64_spr_slot_t));
    for (uint32_t i = 0; i < h->nframes; ++i) {
        e[i].texel_off = sw32(e[i].texel_off);
        e[i].tlut_off = sw32(e[i].tlut_off);
        e[i].width = sw16(e[i].width);
        e[i].height = sw16(e[i].height);
        e[i].avg_color = sw16(e[i].avg_color);
    }
}

static void fixup_robots_endian(uint8_t *buf)
{
    d64_rob_hdr_t *h = (d64_rob_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw16(h->count);
    h->total_bytes = sw32(h->total_bytes);
    h->njoints = sw16(h->njoints);
    h->off_joints = sw32(h->off_joints);
    d64_rob_def_t *d = (d64_rob_def_t *)(buf + sizeof(*h));
    for (uint32_t i = 0; i < h->count; ++i) {
        d[i].hp = sw16(d[i].hp);
        d[i].score = sw16(d[i].score);
        for (int k = 0; k < 5; ++k) {
            d[i].fov_q14[k] = sws16(d[i].fov_q14[k]);
            d[i].fire_wait_ticks[k] = sw16(d[i].fire_wait_ticks[k]);
            d[i].anim_off[k] = sw16(d[i].anim_off[k]);
        }
        for (int g = 0; g < 2; ++g) {
            for (int k = 0; k < 3; ++k)
                d[i].gun_pts[g][k] = sws16(d[i].gun_pts[g][k]);
        }
    }
    if (h->njoints > 0u && h->off_joints > 0u && h->off_joints < h->total_bytes) {
        d64_rob_joint_t *j = (d64_rob_joint_t *)(buf + h->off_joints);
        for (uint32_t i = 0u; i < h->njoints; ++i) {
            j[i].p = sws16(j[i].p);
            j[i].b = sws16(j[i].b);
            j[i].h = sws16(j[i].h);
        }
    }
}

static void fixup_weapons_endian(uint8_t *buf)
{
    d64_wpn_hdr_t *h = (d64_wpn_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw16(h->count);
    h->total_bytes = sw32(h->total_bytes);
    d64_wpn_def_t *w = (d64_wpn_def_t *)(buf + sizeof(*h));
    for (uint32_t i = 0; i < h->count; ++i) {
        w[i].fire_wait_ticks = sw16(w[i].fire_wait_ticks);
        w[i].lifetime_ticks = sw16(w[i].lifetime_ticks);
        for (int k = 0; k < 5; ++k) {
            w[i].damage[k] = sw16(w[i].damage[k]);
            w[i].speed[k] = sw16(w[i].speed[k]);
        }
    }
}
#endif

static uint32_t load_level(uint32_t idx)
{
    d64_file_t flvl, ftex;
    uint8_t *lvl_buf, *tex_buf;

    if (d64_file_find(&g_res_ftab, D64_FID_LVL_BASE + idx, &flvl) != 0)
        return 1u;
    if (d64_file_find(&g_res_ftab, D64_FID_TEX_BASE + idx, &ftex) != 0)
        return 2u;

    memset(&g_res_level, 0, sizeof(g_res_level));
    d64_mem_reset(D64_MEM_level);
    d64_mem_reset(D64_MEM_tex);

    lvl_buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_level, flvl.size, 16u);
    if (d64_io_read_sync(lvl_buf, flvl.offset, flvl.size) != 0)
        return 3u;
    if (d64_crc32(0, lvl_buf, flvl.size) != flvl.crc)
        sys_error("load: level %lu CRC mismatch", (unsigned long)idx);

    tex_buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_tex, ftex.size, 16u);
    if (d64_io_read_sync(tex_buf, ftex.offset, ftex.size) != 0)
        return 4u;
    if (d64_crc32(0, tex_buf, ftex.size) != ftex.crc)
        sys_error("load: tex %lu CRC mismatch", (unsigned long)idx);

#ifdef D64_HOST
    fixup_level_endian(lvl_buf);
    fixup_tex_endian(tex_buf);
#else
    /* Ensure RSP/RDP sees cooked buffers in RDRAM. */
    sys_cache_writeback(lvl_buf, flvl.size);
    sys_cache_writeback(tex_buf, ftex.size);
#endif

    const d64_lvl_hdr_t *h = (const d64_lvl_hdr_t *)lvl_buf;
    const d64_tex_hdr_t *th = (const d64_tex_hdr_t *)tex_buf;
    if (h->magic != D64_LVL_MAGIC || h->version != D64_PACK_VERSION)
        sys_error("load: invalid DLVL header");
    if (th->magic != D64_TEX_MAGIC || th->version != D64_PACK_VERSION)
        sys_error("load: invalid DTEX header");

    g_res_level.hdr = h;
    g_res_level.segs = (const d64_seg_t *)(lvl_buf + h->off_segs);
    g_res_level.batches = (const d64_seg_batch_t *)(lvl_buf + h->off_batches);
    g_res_level.parts = (const d64_gpu_part_t *)(lvl_buf + h->off_parts);
    g_res_level.verts = (const d64_gpu_vtx_t *)(lvl_buf + h->off_verts);
    g_res_level.indices = (const uint8_t *)(lvl_buf + h->off_indices);
    g_res_level.portals = (const d64_portal_t *)(lvl_buf + h->off_portals);
    g_res_level.coll = (const d64_coll_tri_t *)(lvl_buf + h->off_coll);
    g_res_level.robots = (const d64_entity_spawn_t *)(lvl_buf + h->off_robots);
    g_res_level.items = (const d64_entity_spawn_t *)(lvl_buf + h->off_items);
    g_res_level.doors = (const d64_door_spawn_t *)(lvl_buf + h->off_doors);
    g_res_level.matcens = (h->nmatcens > 0u) ? (const d64_matcen_spawn_t *)(lvl_buf + h->off_matcens) : NULL;
    g_res_level.panels = (h->npanels > 0u) ? (const d64_panel_t *)(lvl_buf + h->off_panels) : NULL;
    g_res_level.triggers = (h->ntriggers > 0u) ? (const d64_trig_spawn_t *)(lvl_buf + h->off_triggers) : NULL;
    g_res_level.tex_hdr = th;
    g_res_level.tex_entries = (const d64_tex_entry_t *)(tex_buf + sizeof(*th));
    g_res_level.tex_base = tex_buf;
    g_res_level.level_index = (uint16_t)idx;
    g_res_level.loaded = 1;

    log_printf("load: level=%lu segs=%u parts=%u verts=%lu mats=%u bots=%u items=%u doors=%u lvl=%luB tex=%luB\n",
               (unsigned long)idx, (unsigned)h->nsegs, (unsigned)h->nparts,
               (unsigned long)h->nverts, (unsigned)th->count,
               (unsigned)h->nrobots, (unsigned)h->nitems, (unsigned)h->ndoors,
               (unsigned long)flvl.size, (unsigned long)ftex.size);
    return 0u;
}

static uint32_t load_ui(uint32_t idx)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_UI_BASE + idx, &f) != 0)
        return 1u;
    /* Borrow tex pool cleanly while no level is loaded; keep briefing if at top of level pool. */
    d64_mem_reset(D64_MEM_tex);
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_tex, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    d64_ui_hdr_t *h = (d64_ui_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->width = sw16(h->width);
    h->height = sw16(h->height);
    h->tlut_off = sw32(h->tlut_off);
    h->pixel_off = sw32(h->pixel_off);
    h->total_bytes = sw32(h->total_bytes);
#else
    const d64_ui_hdr_t *h = (const d64_ui_hdr_t *)buf;
    sys_cache_writeback(buf, f.size);
#endif
    if (h->magic != D64_UI_MAGIC)
        return 4u;
    g_res_ui_pixels = buf + h->pixel_off;
    g_res_ui_tlut = (const uint16_t *)(buf + h->tlut_off);
    g_res_ui_w = h->width;
    g_res_ui_h = h->height;
    return 0u;
}

static uint32_t load_briefing(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_BRIEFING, &f) != 0)
        return 1u;
    /* Borrow level pool while in frontend (no level loaded). */
    d64_mem_reset(D64_MEM_level);
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_level, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    d64_brf_hdr_t *h = (d64_brf_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->page_count = sw32(h->page_count);
    h->total_bytes = sw32(h->total_bytes);
#else
    const d64_brf_hdr_t *h = (const d64_brf_hdr_t *)buf;
#endif
    if (h->magic != D64_BRF_MAGIC)
        return 4u;
    g_res_brf_pages = (const d64_brf_page_t *)(buf + sizeof(*h));
    g_res_brf_count = h->page_count;
    return 0u;
}

static uint32_t load_meshes(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_MESHES, &f) != 0)
        return 1u;
    /* Persistent POF mesh bank lives in state pool (192 KiB budget) so io stays < 64 KiB. */
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_state, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    fixup_mesh_endian(buf);
#else
    sys_cache_writeback(buf, f.size);
#endif
    const d64_mesh_hdr_t *h = (const d64_mesh_hdr_t *)buf;
    if (h->magic != D64_MESH_MAGIC || h->version != D64_MESH_VERSION ||
        h->count < D64_MESH_COUNT || h->count > D64_MESH_MAX)
        return 4u;
    g_res_meshes.hdr = h;
    g_res_meshes.entries = (const d64_mesh_entry_t *)(buf + h->off_entries);
    g_res_meshes.parts = (const d64_gpu_part_t *)(buf + h->off_parts);
    g_res_meshes.part_meta = (const d64_mesh_part_meta_t *)(buf + h->off_part_meta);
    g_res_meshes.verts = (const d64_gpu_vtx_t *)(buf + h->off_verts);
    g_res_meshes.indices = (const uint8_t *)(buf + h->off_indices);
    g_res_meshes.rigs = (h->nrigs > 0u && h->off_rigs > 0u && h->off_rigs < f.size)
                            ? (const d64_mesh_rig_t *)(buf + h->off_rigs) : NULL;
    g_res_meshes.loaded = 1;
    log_printf("load: DMSH v2 slots=%u rigs=%u parts=%u bytes=%lu\n",
               (unsigned)h->count, (unsigned)h->nrigs, (unsigned)h->nparts, (unsigned long)f.size);
    return 0u;
}

static uint32_t load_objtex(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_OBJTEX, &f) != 0)
        return 1u;
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_state, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    fixup_tex_endian(buf);
#else
    sys_cache_writeback(buf, f.size);
#endif
    const d64_tex_hdr_t *h = (const d64_tex_hdr_t *)buf;
    if (h->magic != D64_OBJTEX_MAGIC)
        return 4u;
    g_res_objtex.hdr = h;
    g_res_objtex.entries = (const d64_tex_entry_t *)(buf + sizeof(*h));
    g_res_objtex.base = buf;
    g_res_objtex.loaded = 1;
    log_printf("load: DOBJ tex=%u bytes=%lu\n", (unsigned)h->count, (unsigned long)f.size);
    return 0u;
}

static uint32_t load_sprites(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_SPRITES, &f) != 0)
        return 1u;
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_state, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    fixup_sprites_endian(buf);
#else
    sys_cache_writeback(buf, f.size);
#endif
    const d64_spr_hdr_t *h = (const d64_spr_hdr_t *)buf;
    if (h->magic != D64_SPR_MAGIC || h->version != D64_SPR_VERSION ||
        h->count < D64_SPR_COUNT || h->count > D64_SPR_D2_COUNT)
        return 4u;
    g_res_sprites.hdr = h;
    g_res_sprites.slots = (const d64_spr_slot_t *)(buf + sizeof(*h));
    g_res_sprites.entries = (const d64_spr_entry_t *)(buf + sizeof(*h) + (size_t)h->count * sizeof(d64_spr_slot_t));
    g_res_sprites.base = buf;
    g_res_sprites.loaded = 1;
    log_printf("load: DSPR v2 slots=%u frames=%u bytes=%lu\n",
               (unsigned)h->count, (unsigned)h->nframes, (unsigned long)f.size);
    return 0u;
}

static uint32_t load_robots(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_ROBOTS, &f) != 0)
        return 1u;
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_state, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    fixup_robots_endian(buf);
#endif
    const d64_rob_hdr_t *h = (const d64_rob_hdr_t *)buf;
    if (h->magic != D64_ROB_MAGIC || h->version != D64_ROB_VERSION ||
        h->count < 1u || h->count > D64_ROB_MAX)
        return 4u;
    g_res_robots.hdr = h;
    g_res_robots.defs = (const d64_rob_def_t *)(buf + sizeof(*h));
    g_res_robots.joints = (h->njoints > 0u && h->off_joints > 0u && h->off_joints < f.size)
                              ? (const d64_rob_joint_t *)(buf + h->off_joints) : NULL;
    g_res_robots.loaded = 1;
    log_printf("load: DROB v3 defs=%u joints=%u bytes=%lu\n",
               (unsigned)h->count, (unsigned)h->njoints, (unsigned long)f.size);
    return 0u;
}

static uint32_t load_weapons(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_WEAPONS, &f) != 0)
        return 1u;
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_state, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    fixup_weapons_endian(buf);
#endif
    const d64_wpn_hdr_t *h = (const d64_wpn_hdr_t *)buf;
    if (h->magic != D64_WPN_MAGIC)
        return 4u;
    g_res_weapons.hdr = h;
    g_res_weapons.defs = (const d64_wpn_def_t *)(buf + sizeof(*h));
    g_res_weapons.loaded = 1;
    log_printf("load: DWPN defs=%u bytes=%lu\n", (unsigned)h->count, (unsigned long)f.size);
    return 0u;
}

static uint32_t load_sfx(void)
{
    d64_file_t f;
    uint8_t *buf;
    if (d64_file_find(&g_res_ftab, D64_FID_SFX, &f) != 0)
        return 1u;
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_io, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0)
        return 2u;
    if (d64_crc32(0, buf, f.size) != f.crc)
        return 3u;
#ifdef D64_HOST
    d64_sfx_hdr_t *h = (d64_sfx_hdr_t *)buf;
    h->magic = sw32(h->magic);
    h->version = sw32(h->version);
    h->count = sw32(h->count);
    h->total_bytes = sw32(h->total_bytes);
    d64_sfx_entry_t *e = (d64_sfx_entry_t *)(buf + sizeof(*h));
    for (uint32_t i = 0; i < h->count; ++i) {
        e[i].data_off = sw32(e[i].data_off);
        e[i].sample_count = sw32(e[i].sample_count);
        e[i].rate_hz = sw32(e[i].rate_hz);
        e[i].flags = sw32(e[i].flags);
    }
#else
    const d64_sfx_hdr_t *h = (const d64_sfx_hdr_t *)buf;
#endif
    if (h->magic != D64_SFX_MAGIC)
        return 4u;
    g_res_sfx_base = buf;
    g_res_sfx_hdr = h;
    return 0u;
}

uint32_t d64_unit_load(uint32_t arg)
{
    uint32_t op = arg >> 16;
    uint32_t idx = arg & 0xffffu;
    switch (op) {
    case D64_LOAD_OP_LEVEL:
        return load_level(idx);
    case D64_LOAD_OP_UI:
        return load_ui(idx);
    case D64_LOAD_OP_BRIEFING:
        return load_briefing();
    case D64_LOAD_OP_MESHES:
        return load_meshes();
    case D64_LOAD_OP_SFX:
        return load_sfx();
    case D64_LOAD_OP_SPRITES:
        return load_sprites();
    case D64_LOAD_OP_ROBOTS:
        return load_robots();
    case D64_LOAD_OP_WEAPONS:
        return load_weapons();
    case D64_LOAD_OP_OBJTEX:
        return load_objtex();
    default:
        return 99u;
    }
}
