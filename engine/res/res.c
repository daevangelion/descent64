/* SPDX-License-Identifier: MIT */
/* Resident resource registry & material lookup; heavy loading runs in `load` TLB unit. */
#include <string.h>
#include "d64/code.h"
#include "d64/io.h"
#include "d64/limits.h"
#include "d64/mem.h"
#include "d64/res.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/res/res_internal.h"

d64_filetable_t g_res_ftab;
d64_manifest_hdr_t g_res_manifest;
d64_level_view_t g_res_level;
d64_mesh_bank_t g_res_meshes;
d64_objtex_bank_t g_res_objtex;
d64_sprite_bank_t g_res_sprites;
d64_robot_bank_t g_res_robots;
d64_weapon_bank_t g_res_weapons;
const uint8_t *g_res_ui_pixels;
const uint16_t *g_res_ui_tlut;
uint16_t g_res_ui_w;
uint16_t g_res_ui_h;
const d64_brf_page_t *g_res_brf_pages;
uint32_t g_res_brf_count;
const uint8_t *g_res_sfx_base;
const d64_sfx_hdr_t *g_res_sfx_hdr;

static uint8_t ftab_buf[D64_FILE_HEADER + D64_FILE_ENTRY * D64_FILE_MAX] __attribute__((aligned(16)));

static uint32_t run_load_unit(uint32_t op, uint32_t idx)
{
    int was_loaded = code_is_loaded("load");
    uint32_t res;
    if (!was_loaded) {
        code_loading_begin();
        code_load("load");
        code_loading_end();
    }
    res = code_call("load", (op << 16) | (idx & 0xffffu));
    if (!was_loaded) {
        code_loading_begin();
        code_unload("load");
        code_loading_end();
    }
    return res;
}

void d64_res_init(void)
{
    uint8_t hdr[32] __attribute__((aligned(16)));
    uint32_t ftab_bytes;
    d64_file_t f;

    memset(&g_res_ftab, 0, sizeof(g_res_ftab));
    memset(&g_res_manifest, 0, sizeof(g_res_manifest));
    memset(&g_res_level, 0, sizeof(g_res_level));
    memset(&g_res_meshes, 0, sizeof(g_res_meshes));
    memset(&g_res_objtex, 0, sizeof(g_res_objtex));
    memset(&g_res_sprites, 0, sizeof(g_res_sprites));
    memset(&g_res_robots, 0, sizeof(g_res_robots));
    memset(&g_res_weapons, 0, sizeof(g_res_weapons));

    if (d64_io_read_sync(hdr, 0u, 32u) != 0)
        sys_error("res: failed reading pack header");
    ftab_bytes = d64_be32(hdr + 12);
    if (d64_be32(hdr) != D64_FTAB_MAGIC || ftab_bytes < D64_FILE_HEADER ||
        ftab_bytes > sizeof(ftab_buf) || (ftab_bytes & 15u))
        sys_error("res: invalid D64F pack header");
    if (d64_io_read_sync(ftab_buf, 0u, ftab_bytes) != 0)
        sys_error("res: failed reading filetable");
    if (d64_filetable_open(&g_res_ftab, ftab_buf, ftab_bytes) != 0)
        sys_error("res: filetable CRC/format invalid");

    if (d64_file_find(&g_res_ftab, D64_FID_MANIFEST, &f) != 0 || f.size != sizeof(g_res_manifest))
        sys_error("res: missing pack manifest");
    {
        uint8_t mbuf[64] __attribute__((aligned(16)));
        if (d64_io_read_sync(mbuf, f.offset, f.size) != 0)
            sys_error("res: failed reading manifest");
        if (d64_crc32(0, mbuf, f.size) != f.crc)
            sys_error("res: manifest CRC mismatch");
        g_res_manifest.magic = d64_be32(mbuf + 0);
        g_res_manifest.version = d64_be32(mbuf + 4);
        g_res_manifest.level_count = d64_be32(mbuf + 8);
        g_res_manifest.ui_count = d64_be32(mbuf + 12);
        g_res_manifest.sfx_count = d64_be32(mbuf + 16);
        g_res_manifest.flags = d64_be32(mbuf + 20);
        g_res_manifest.reactor_mesh_base = d64_be32(mbuf + 24);
        memcpy(g_res_manifest.reactor_meshes, mbuf + 28, sizeof(g_res_manifest.reactor_meshes));
        g_res_manifest.main_level_count = mbuf[36];
        g_res_manifest.secret_count     = mbuf[37];
        memcpy(g_res_manifest.secret_entry_lvl, mbuf + 38, sizeof(g_res_manifest.secret_entry_lvl));
        if (g_res_manifest.main_level_count == 0u ||
            (uint32_t)g_res_manifest.main_level_count > g_res_manifest.level_count) {
            g_res_manifest.main_level_count = (uint8_t)g_res_manifest.level_count;
            g_res_manifest.secret_count     = 0u;
            memset(g_res_manifest.secret_entry_lvl, 0xff, sizeof(g_res_manifest.secret_entry_lvl));
        }
    }

    log_printf("res: D64F mounted files=%lu levels=%lu (main=%u secrets=%u) ui=%lu sfx=%lu data=%s\n",
               (unsigned long)g_res_ftab.count,
               (unsigned long)g_res_manifest.level_count,
               (unsigned)g_res_manifest.main_level_count,
               (unsigned)g_res_manifest.secret_count,
               (unsigned long)g_res_manifest.ui_count,
               (unsigned long)g_res_manifest.sfx_count,
               (g_res_manifest.flags & D64_GAME_FLAG_D2)
                   ? "D2"
                   : ((g_res_manifest.flags & D64_GAME_FLAG_D1) ? "D1" : "synth"));

    /* Load persistent entity mesh bank, object textures, sprite bank, robot/weapon tables, and SFX bank once at boot. */
    if (run_load_unit(D64_LOAD_OP_MESHES, 0u) != 0)
        sys_error("res: failed loading DMSH bank");
    if (run_load_unit(D64_LOAD_OP_OBJTEX, 0u) != 0)
        sys_error("res: failed loading DOBJ bank");
    if (run_load_unit(D64_LOAD_OP_SPRITES, 0u) != 0)
        sys_error("res: failed loading DSPR bank");
    if (run_load_unit(D64_LOAD_OP_ROBOTS, 0u) != 0)
        sys_error("res: failed loading DROB table");
    if (run_load_unit(D64_LOAD_OP_WEAPONS, 0u) != 0)
        sys_error("res: failed loading DWPN table");
    (void)run_load_unit(D64_LOAD_OP_SFX, 0u);
}

const d64_manifest_hdr_t *d64_res_manifest(void)
{
    return &g_res_manifest;
}

const d64_level_view_t *d64_res_level(void)
{
    return g_res_level.loaded ? &g_res_level : NULL;
}

const d64_mesh_bank_t *d64_res_meshes(void)
{
    return g_res_meshes.loaded ? &g_res_meshes : NULL;
}

const d64_objtex_bank_t *d64_res_objtex(void)
{
    return g_res_objtex.loaded ? &g_res_objtex : NULL;
}

const d64_sprite_bank_t *d64_res_sprites(void)
{
    return g_res_sprites.loaded ? &g_res_sprites : NULL;
}

const d64_robot_bank_t *d64_res_robot_defs(void)
{
    return g_res_robots.loaded ? &g_res_robots : NULL;
}

const d64_weapon_bank_t *d64_res_weapons(void)
{
    return g_res_weapons.loaded ? &g_res_weapons : NULL;
}

int d64_res_find(uint32_t file_id, d64_file_t *out)
{
    return d64_file_find(&g_res_ftab, file_id, out);
}

int d64_res_load_level(uint32_t level_index)
{
    g_res_ui_pixels = NULL;
    g_res_ui_tlut = NULL;
    g_res_brf_pages = NULL;
    g_res_brf_count = 0;
    return run_load_unit(D64_LOAD_OP_LEVEL, level_index) == 0 ? 0 : -1;
}

void d64_res_unload_level(void)
{
    memset(&g_res_level, 0, sizeof(g_res_level));
    d64_mem_reset(D64_MEM_level);
    d64_mem_reset(D64_MEM_tex);
}

#ifdef D64_HOST
static uint16_t res_sw16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t res_sw32(uint32_t v)
{
    return ((v & 0xff000000u) >> 24) | ((v & 0x00ff0000u) >> 8) |
           ((v & 0x0000ff00u) << 8)  | ((v & 0x000000ffu) << 24);
}
#endif

int d64_res_load_ui_backdrop(uint32_t ui_idx, const uint8_t **pixels, const uint16_t **tlut,
                             uint16_t *w, uint16_t *h)
{
    d64_file_t f;
    uint8_t *buf;
    if (g_res_level.loaded)
        sys_error("res: UI backdrop borrow requires unloaded level");
    if (d64_file_find(&g_res_ftab, D64_FID_UI_BASE + ui_idx, &f) != 0)
        return -1;
    d64_mem_reset(D64_MEM_tex);
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_tex, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0 || d64_crc32(0, buf, f.size) != f.crc)
        return -1;
#ifdef D64_HOST
    d64_ui_hdr_t *uh = (d64_ui_hdr_t *)buf;
    uh->magic = res_sw32(uh->magic);
    uh->version = res_sw32(uh->version);
    uh->width = res_sw16(uh->width);
    uh->height = res_sw16(uh->height);
    uh->tlut_off = res_sw32(uh->tlut_off);
    uh->pixel_off = res_sw32(uh->pixel_off);
    uh->total_bytes = res_sw32(uh->total_bytes);
#else
    const d64_ui_hdr_t *uh = (const d64_ui_hdr_t *)buf;
    sys_cache_writeback(buf, f.size);
#endif
    if (uh->magic != D64_UI_MAGIC)
        return -1;
    g_res_ui_pixels = buf + uh->pixel_off;
    g_res_ui_tlut = (const uint16_t *)(buf + uh->tlut_off);
    g_res_ui_w = uh->width;
    g_res_ui_h = uh->height;
    if (pixels) *pixels = g_res_ui_pixels;
    if (tlut)   *tlut = g_res_ui_tlut;
    if (w)      *w = g_res_ui_w;
    if (h)      *h = g_res_ui_h;
    return 0;
}

const d64_brf_page_t *d64_res_load_briefing(uint32_t *out_pages)
{
    d64_file_t f;
    uint8_t *buf;
    if (g_res_level.loaded)
        sys_error("res: briefing borrow requires unloaded level");
    if (d64_file_find(&g_res_ftab, D64_FID_BRIEFING, &f) != 0)
        goto fail;
    d64_mem_reset(D64_MEM_level);
    buf = (uint8_t *)d64_mem_alloc_aligned(D64_MEM_level, f.size, 16u);
    if (d64_io_read_sync(buf, f.offset, f.size) != 0 || d64_crc32(0, buf, f.size) != f.crc)
        goto fail;
#ifdef D64_HOST
    d64_brf_hdr_t *bh = (d64_brf_hdr_t *)buf;
    bh->magic = res_sw32(bh->magic);
    bh->version = res_sw32(bh->version);
    bh->page_count = res_sw32(bh->page_count);
    bh->total_bytes = res_sw32(bh->total_bytes);
#else
    const d64_brf_hdr_t *bh = (const d64_brf_hdr_t *)buf;
#endif
    if (bh->magic != D64_BRF_MAGIC)
        goto fail;
    g_res_brf_pages = (const d64_brf_page_t *)(buf + sizeof(*bh));
    g_res_brf_count = bh->page_count;
    if (out_pages) *out_pages = g_res_brf_count;
    return g_res_brf_pages;
fail:
    if (out_pages) *out_pages = 0;
    return NULL;
}

int d64_res_load_sfx(const uint8_t **base_out, const d64_sfx_hdr_t **hdr_out)
{
    if (!g_res_sfx_base || !g_res_sfx_hdr)
        return -1;
    if (base_out)
        *base_out = g_res_sfx_base;
    if (hdr_out)
        *hdr_out = g_res_sfx_hdr;
    return 0;
}

void d64_res_material(uint16_t material_id, d64_gpu_material_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!g_res_level.loaded || !g_res_level.tex_hdr || g_res_level.tex_hdr->count == 0) {
        out->format = D64_GPU_FLAT;
        out->flat = 0x7befu;
        return;
    }
    if (material_id >= g_res_level.tex_hdr->count)
        material_id = 0;
    const d64_tex_entry_t *e = &g_res_level.tex_entries[material_id];
    out->texels = g_res_level.tex_base + e->texel_off;
    out->tlut = g_res_level.tex_base + e->tlut_off;
    out->width = e->width;
    out->height = e->height;
    out->format = e->format;
    out->flags = (uint8_t)(e->flags & (uint8_t)~D64_TEX_MAT_MASK);
    out->flat = e->avg_color;
}

void d64_res_material_anim(uint16_t material_id, uint32_t tick, d64_gpu_material_t *out)
{
    if (g_res_level.loaded && g_res_level.tex_hdr && material_id < g_res_level.tex_hdr->count) {
        const d64_tex_entry_t *e = &g_res_level.tex_entries[material_id];
        if (e->anim_count > 1u) {
            uint32_t ticks = e->anim_ticks ? (uint32_t)e->anim_ticks : 4u;
            uint32_t frame = (tick / ticks) % (uint32_t)e->anim_count;
            if (material_id + frame < g_res_level.tex_hdr->count)
                material_id = (uint16_t)(material_id + frame);
        }
    }
    d64_res_material(material_id, out);
}

void d64_res_obj_material(uint16_t tex_id, d64_gpu_material_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!g_res_objtex.loaded || !g_res_objtex.hdr || tex_id >= g_res_objtex.hdr->count) {
        out->format = D64_GPU_FLAT;
        out->flat = 0xffffu;
        return;
    }
    const d64_tex_entry_t *e = &g_res_objtex.entries[tex_id];
    out->texels = g_res_objtex.base + e->texel_off;
    out->tlut = g_res_objtex.base + e->tlut_off;
    out->width = e->width;
    out->height = e->height;
    out->format = e->format;
    out->flags = (uint8_t)(e->flags & (uint8_t)~D64_TEX_MAT_MASK);
    out->flat = e->avg_color;
}
