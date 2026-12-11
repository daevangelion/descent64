/* SPDX-License-Identifier: MIT */
/* 32 KiB N64 SRAM Save System & Pilot Roster:
 * - Power-loss-safe double-buffered 1 KiB Pilot Roster (Copy A @ 0x0000, Copy B @ 0x0400)
 * - 5 compact delta-encoded mid-level save slots (5 KiB each @ 0x0800..0x6BFF)
 * - Canonical big-endian serialization + IEEE 802.3 CRC32 verification
 * - Zero post-boot heap allocations (static 16-byte-aligned staging buffer in .bss). */
#include <string.h>
#include "d64/gpu.h"
#include "d64/save.h"
#include "engine/core/sys.h"

typedef struct {
    uint32_t    seq;
    uint8_t     active_pilot;
    uint8_t     music_on;
    uint8_t     music_source;
    uint8_t     sfx_on;
    uint8_t     invert_pitch;
    uint8_t     tex_filter;
    uint8_t     vi_filter;
    uint8_t     rdp_dither;
    uint8_t     rdp_aa;
    uint8_t     fog_on;
    uint8_t     widescreen;
    uint8_t     decals_on;
    uint8_t     emissive_on;
    uint8_t     pip_mode;
    uint8_t     display_mode;
    uint8_t     last_copy; /* 0 = Copy A, 1 = Copy B */
    d64_pilot_t pilots[D64_SAVE_MAX_PILOTS];
} d64_roster_ram_t;

static d64_roster_ram_t s_roster;
static d64_save_slot_info_t s_slots[D64_SAVE_MAX_SLOTS];
static uint8_t s_stage[D64_SAVE_SLOT_SIZE] __attribute__((aligned(16)));

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xffu);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static uint8_t popcount32(uint32_t v)
{
    uint8_t c = 0u;
    while (v) {
        c = (uint8_t)(c + (uint8_t)(v & 1u));
        v >>= 1;
    }
    return c;
}

static void sanitize_pilot_name(char out[D64_PILOT_NAME_LEN + 1u], const char *in, uint8_t slot_idx)
{
    unsigned len = 0u;
    if (in) {
        for (unsigned i = 0u; in[i] && len < D64_PILOT_NAME_LEN; ++i) {
            char c = in[i];
            if (c >= 'a' && c <= 'z')
                c = (char)(c - 'a' + 'A');
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == ' ')
                out[len++] = c;
        }
    }
    while (len > 0u && out[len - 1u] == ' ')
        len--;
    if (len == 0u) {
        static const char k_prefix[7] = "PILOT ";
        memcpy(out, k_prefix, 6u);
        out[6] = (char)('1' + (slot_idx % 4u));
        out[7] = '\0';
        out[8] = '\0';
        return;
    }
    out[len] = '\0';
    for (unsigned i = len + 1u; i <= D64_PILOT_NAME_LEN; ++i)
        out[i] = '\0';
}

static void init_default_pilot(d64_pilot_t *p, uint8_t idx, const char *name)
{
    memset(p, 0, sizeof(*p));
    p->used          = 1u;
    p->difficulty    = 1u;
    p->highest_level = 0u;
    p->unlocked_mask = 0x00000001u;
    p->cleared_mask  = 0u;
    p->lives         = 3u;
    p->primary_mask  = (uint8_t)(1u << D64_WP_LASER);
    p->laser_level   = 1u;
    p->shields       = 100;
    p->energy        = 100;
    sanitize_pilot_name(p->name, name, idx);
}

static void init_default_roster(void)
{
    memset(&s_roster, 0, sizeof(s_roster));
    s_roster.seq          = 1u;
    s_roster.active_pilot = 0u;
    s_roster.music_on     = 1u;
    s_roster.music_source = D64_MUSIC_SRC_AUTO;
    s_roster.sfx_on       = 1u;
    s_roster.invert_pitch = 0u;
    s_roster.tex_filter   = 1u;
    s_roster.vi_filter    = 0u;
    s_roster.rdp_dither   = 0u;
    s_roster.rdp_aa       = 0u;
    s_roster.fog_on       = 0u;
    s_roster.widescreen   = 0u;
    s_roster.decals_on    = 1u;
    s_roster.emissive_on  = 1u;
    s_roster.pip_mode     = 1u;
    s_roster.display_mode = 0u;
    s_roster.last_copy    = 0u;
    init_default_pilot(&s_roster.pilots[0], 0u, "PILOT 1");
}

static void pack_roster_record(uint8_t dst[D64_SAVE_ROSTER_SIZE])
{
    uint8_t opt_flags;
    uint32_t crc;

    memset(dst, 0, D64_SAVE_ROSTER_SIZE);
    put_be32(dst + 0, D64_SAVE_ROSTER_MAGIC);
    put_be16(dst + 4, (uint16_t)D64_SAVE_VERSION);
    dst[6] = (uint8_t)(s_roster.active_pilot & 3u);
    opt_flags = (uint8_t)((s_roster.music_on ? 1u : 0u) |
                          ((s_roster.sfx_on ? 1u : 0u) << 1) |
                          ((s_roster.invert_pitch ? 1u : 0u) << 2) |
                          (((s_roster.display_mode > 2u ? 0u : s_roster.display_mode) & 3u) << 3) |
                          (((s_roster.music_source <= D64_MUSIC_SRC_SD_MIDI ? s_roster.music_source : 0u) & 3u) << 5) |
                          ((s_roster.tex_filter ? 0u : 1u) << 7));
    dst[7] = opt_flags;
    put_be32(dst + 8, s_roster.seq);
    dst[12] = 0xA5u;
    dst[13] = s_roster.vi_filter <= 2u ? s_roster.vi_filter : 0u;
    dst[14] = s_roster.rdp_dither <= 2u ? s_roster.rdp_dither : 0u;
    dst[15] = s_roster.rdp_aa ? 1u : 0u;
    dst[16] = s_roster.fog_on ? 1u : 0u;
    dst[17] = s_roster.widescreen ? 1u : 0u;
    dst[18] = s_roster.decals_on ? 1u : 0u;
    dst[19] = s_roster.emissive_on ? 1u : 0u;
    dst[20] = s_roster.pip_mode <= 2u ? s_roster.pip_mode : 1u;
    dst[21] = s_roster.display_mode < SYS_DISPLAY_MODES ? s_roster.display_mode : 0u;

    for (uint8_t i = 0u; i < D64_SAVE_MAX_PILOTS; ++i) {
        const d64_pilot_t *p = &s_roster.pilots[i];
        uint8_t *b = dst + 32u + (uint32_t)i * 240u;
        memcpy(b + 0, p->name, D64_PILOT_NAME_LEN + 1u);
        b[8]  = '\0';
        b[9]  = p->used ? 1u : 0u;
        b[10] = p->difficulty <= 4u ? p->difficulty : 1u;
        b[11] = p->highest_level < D64_SAVE_MAX_LEVELS ? p->highest_level : (uint8_t)(D64_SAVE_MAX_LEVELS - 1u);
        put_be32(b + 12, p->used ? (p->unlocked_mask | 1u) : 0u);
        put_be32(b + 16, p->cleared_mask);
        put_be32(b + 20, p->total_score);
        put_be32(b + 24, p->total_kills);
        put_be16(b + 28, p->total_hostages);
        b[30] = p->levels_cleared;
        b[31] = 0u;

        b[32] = p->carry_valid ? 1u : 0u;
        b[33] = p->carry_level;
        b[34] = p->lives;
        b[35] = (uint8_t)(p->primary_mask & 0xffu);
        b[36] = p->laser_level;
        b[37] = p->quad_lasers;
        b[38] = p->weapon;
        b[39] = p->sec_weapon;
        for (unsigned s = 0u; s < D64_SEC_D1_COUNT; ++s)
            b[40u + s] = p->sec_ammo[s];
        b[45] = (uint8_t)((p->primary_mask >> 8) & 0xffu);
        put_be16(b + 46, p->vulcan_ammo);
        put_be16(b + 48, (uint16_t)p->shields);
        put_be16(b + 50, (uint16_t)p->energy);
        put_be32(b + 52, p->carry_score);

        for (unsigned l = 0u; l < D64_SAVE_MAX_LEVELS; ++l) {
            put_be16(b + 56u + l * 2u, p->best_score_x100[l]);
            put_be16(b + 110u + l * 2u, p->best_time_sec[l]);
        }
        for (unsigned s = D64_SEC_D1_COUNT; s < D64_SEC_COUNT; ++s)
            b[164u + (s - D64_SEC_D1_COUNT)] = p->sec_ammo[s];
        b[169] = p->d2_flags;
    }

    crc = d64_crc32(0u, dst, D64_SAVE_ROSTER_SIZE - 4u);
    put_be32(dst + D64_SAVE_ROSTER_SIZE - 4u, crc);
}

static int validate_roster_record(const uint8_t src[D64_SAVE_ROSTER_SIZE], uint32_t *seq_out)
{
    uint32_t magic = d64_be32(src + 0);
    uint16_t ver   = d64_be16(src + 4);
    uint32_t want_crc, got_crc;

    if (magic != D64_SAVE_ROSTER_MAGIC || ver != (uint16_t)D64_SAVE_VERSION)
        return 0;
    want_crc = d64_be32(src + D64_SAVE_ROSTER_SIZE - 4u);
    got_crc  = d64_crc32(0u, src, D64_SAVE_ROSTER_SIZE - 4u);
    if (got_crc != want_crc)
        return 0;
    if (seq_out)
        *seq_out = d64_be32(src + 8);
    return 1;
}

static void unpack_roster_record(const uint8_t src[D64_SAVE_ROSTER_SIZE])
{
    uint8_t opt_flags = src[7];

    memset(&s_roster, 0, sizeof(s_roster));
    s_roster.active_pilot = src[6] < D64_SAVE_MAX_PILOTS ? src[6] : 0u;
    s_roster.music_on     = (opt_flags & 1u) ? 1u : 0u;
    s_roster.music_source = (uint8_t)((opt_flags >> 5) & 3u);
    if (s_roster.music_source > D64_MUSIC_SRC_SD_MIDI)
        s_roster.music_source = D64_MUSIC_SRC_AUTO;
    s_roster.sfx_on       = (opt_flags & 2u) ? 1u : 0u;
    s_roster.invert_pitch = (opt_flags & 4u) ? 1u : 0u;
    s_roster.tex_filter   = (opt_flags & 0x80u) ? 0u : 1u;
    s_roster.display_mode = (uint8_t)((opt_flags >> 3) & 3u);
    if (s_roster.display_mode > 2u)
        s_roster.display_mode = 0u;
    s_roster.seq = d64_be32(src + 8);
    if (src[12] == 0xA5u) {
        s_roster.vi_filter    = src[13] <= 2u ? src[13] : 0u;
        s_roster.rdp_dither   = src[14] <= 2u ? src[14] : 0u;
        s_roster.rdp_aa       = src[15] ? 1u : 0u;
        s_roster.fog_on       = src[16] ? 1u : 0u;
        s_roster.widescreen   = src[17] ? 1u : 0u;
        s_roster.decals_on    = src[18] ? 1u : 0u;
        s_roster.emissive_on  = src[19] ? 1u : 0u;
        s_roster.pip_mode     = src[20] <= 2u ? src[20] : 1u;
        s_roster.display_mode = src[21] < SYS_DISPLAY_MODES ? src[21] : 0u;
    } else {
        s_roster.vi_filter    = 0u;
        s_roster.rdp_dither   = 0u;
        s_roster.rdp_aa       = 0u;
        s_roster.fog_on       = 0u;
        s_roster.widescreen   = 0u;
        s_roster.decals_on    = 1u;
        s_roster.emissive_on  = 1u;
        s_roster.pip_mode     = 1u;
    }

    for (uint8_t i = 0u; i < D64_SAVE_MAX_PILOTS; ++i) {
        d64_pilot_t *p = &s_roster.pilots[i];
        const uint8_t *b = src + 32u + (uint32_t)i * 240u;
        char raw_name[D64_PILOT_NAME_LEN + 1u];

        memcpy(raw_name, b + 0, D64_PILOT_NAME_LEN);
        raw_name[D64_PILOT_NAME_LEN] = '\0';
        p->used = b[9] ? 1u : 0u;
        if (!p->used) {
            memset(p, 0, sizeof(*p));
            continue;
        }
        sanitize_pilot_name(p->name, raw_name, i);
        p->difficulty     = b[10] <= 4u ? b[10] : 1u;
        p->highest_level  = b[11] < D64_SAVE_MAX_LEVELS ? b[11] : (uint8_t)(D64_SAVE_MAX_LEVELS - 1u);
        p->unlocked_mask  = d64_be32(b + 12) | 1u;
        p->cleared_mask   = d64_be32(b + 16);
        p->total_score    = d64_be32(b + 20);
        p->total_kills    = d64_be32(b + 24);
        p->total_hostages = d64_be16(b + 28);
        p->levels_cleared = popcount32(p->cleared_mask);

        p->carry_valid  = b[32] ? 1u : 0u;
        p->carry_level  = b[33] < D64_SAVE_MAX_LEVELS ? b[33] : 0u;
        p->lives        = b[34];
        p->primary_mask = (uint16_t)((uint16_t)b[35] | ((uint16_t)b[45] << 8));
        p->laser_level  = b[36];
        p->quad_lasers  = b[37];
        p->weapon       = b[38];
        p->sec_weapon   = b[39];
        for (unsigned s = 0u; s < D64_SEC_D1_COUNT; ++s)
            p->sec_ammo[s] = b[40u + s];
        for (unsigned s = D64_SEC_D1_COUNT; s < D64_SEC_COUNT; ++s)
            p->sec_ammo[s] = b[164u + (s - D64_SEC_D1_COUNT)];
        p->d2_flags    = b[169];
        p->vulcan_ammo = d64_be16(b + 46);
        p->shields     = (int16_t)d64_be16(b + 48);
        p->energy      = (int16_t)d64_be16(b + 50);
        p->carry_score = d64_be32(b + 52);

        for (unsigned l = 0u; l < D64_SAVE_MAX_LEVELS; ++l) {
            p->best_score_x100[l] = d64_be16(b + 56u + l * 2u);
            p->best_time_sec[l]   = d64_be16(b + 110u + l * 2u);
        }
    }
}

static void ensure_valid_active_pilot(void)
{
    if (s_roster.active_pilot < D64_SAVE_MAX_PILOTS &&
        s_roster.pilots[s_roster.active_pilot].used)
        return;
    for (uint8_t i = 0u; i < D64_SAVE_MAX_PILOTS; ++i) {
        if (s_roster.pilots[i].used) {
            s_roster.active_pilot = i;
            return;
        }
    }
    init_default_pilot(&s_roster.pilots[0], 0u, "PILOT 1");
    s_roster.active_pilot = 0u;
}

static int parse_slot_meta_from_stage(d64_save_slot_info_t *out)
{
    uint32_t magic = d64_be32(s_stage + 0);
    uint16_t ver   = d64_be16(s_stage + 4);
    uint16_t plen  = d64_be16(s_stage + 46);
    uint32_t want_crc, got_crc;

    memset(out, 0, sizeof(*out));
    if (magic != D64_SAVE_SLOT_MAGIC || ver != (uint16_t)D64_SAVE_VERSION)
        return -1;
    if (plen < 64u || plen > D64_SAVE_SLOT_SIZE - 4u)
        return -1;
    want_crc = d64_be32(s_stage + D64_SAVE_SLOT_SIZE - 4u);
    got_crc  = d64_crc32(0u, s_stage, D64_SAVE_SLOT_SIZE - 4u);
    if (got_crc != want_crc)
        return -1;

    out->valid           = 1u;
    out->pilot_idx       = s_stage[6] < D64_SAVE_MAX_PILOTS ? s_stage[6] : 0u;
    out->level_index     = s_stage[7];
    out->difficulty      = s_stage[8] <= 4u ? s_stage[8] : 1u;
    out->mp_mode         = s_stage[9] <= 1u ? s_stage[9] : 0u;
    out->player_count    = s_stage[10] >= 2u ? 2u : 1u;
    out->tick            = d64_be32(s_stage + 12);
    out->summary_score   = d64_be32(s_stage + 40);
    out->summary_shields = (int16_t)d64_be16(s_stage + 44);
    out->payload_bytes   = plen;
    memcpy(out->pilot_name, s_stage + 48, D64_PILOT_NAME_LEN);
    out->pilot_name[D64_PILOT_NAME_LEN] = '\0';
    return 0;
}

int d64_save_flush_roster(void)
{
    uint8_t next_copy = (uint8_t)(s_roster.last_copy ^ 1u);
    uint32_t off = (next_copy == 0u) ? D64_SAVE_ROSTER_OFF_A : D64_SAVE_ROSTER_OFF_B;

    ensure_valid_active_pilot();
    s_roster.seq++;
    if (!sys_save_present())
        return -1;

    pack_roster_record(s_stage);
    if (sys_save_write(s_stage, off, D64_SAVE_ROSTER_SIZE) != 0)
        return -1;
    s_roster.last_copy = next_copy;
    return 0;
}

uint32_t d64_save_last_roster_offset(void)
{
    return (s_roster.last_copy == 0u) ? D64_SAVE_ROSTER_OFF_A : D64_SAVE_ROSTER_OFF_B;
}

void d64_save_init(void)
{
    int present = sys_save_init();
    int valid_a = 0, valid_b = 0;
    uint32_t seq_a = 0u, seq_b = 0u;

    memset(s_slots, 0, sizeof(s_slots));

    if (present) {
        if (sys_save_read(s_stage, D64_SAVE_ROSTER_OFF_A, D64_SAVE_ROSTER_SIZE) == 0 &&
            validate_roster_record(s_stage, &seq_a)) {
            valid_a = 1;
            unpack_roster_record(s_stage);
            s_roster.last_copy = 0u;
        }
        if (sys_save_read(s_stage, D64_SAVE_ROSTER_OFF_B, D64_SAVE_ROSTER_SIZE) == 0 &&
            validate_roster_record(s_stage, &seq_b)) {
            valid_b = 1;
            if (!valid_a || (int32_t)(seq_b - seq_a) > 0) {
                unpack_roster_record(s_stage);
                s_roster.last_copy = 1u;
            }
        }
    }

    if (!valid_a && !valid_b) {
        init_default_roster();
        if (present) {
            pack_roster_record(s_stage);
            (void)sys_save_write(s_stage, D64_SAVE_ROSTER_OFF_A, D64_SAVE_ROSTER_SIZE);
            s_roster.last_copy = 0u;
        }
    }

    ensure_valid_active_pilot();

    /* Apply persisted global gameplay options. */
    g_d64_opts.music_on     = s_roster.music_on;
    g_d64_opts.music_source = s_roster.music_source;
    g_d64_opts.sfx_on       = s_roster.sfx_on;
    g_d64_opts.invert_pitch = s_roster.invert_pitch;
    g_d64_opts.tex_filter   = s_roster.tex_filter;
    g_d64_opts.vi_filter    = s_roster.vi_filter;
    g_d64_opts.rdp_dither   = s_roster.rdp_dither;
    g_d64_opts.rdp_aa       = s_roster.rdp_aa;
    g_d64_opts.fog_on       = s_roster.fog_on;
    g_d64_opts.widescreen   = s_roster.widescreen;
    g_d64_opts.decals_on    = s_roster.decals_on;
    g_d64_opts.emissive_on  = s_roster.emissive_on;
    g_d64_opts.pip_mode     = s_roster.pip_mode;
    d64_gpu_set_filter(g_d64_opts.tex_filter);
    d64_gpu_set_dither(g_d64_opts.rdp_dither);
    d64_gpu_set_aa(g_d64_opts.rdp_aa);
    d64_gpu_set_fog(g_d64_opts.fog_on);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        if (mut)
            mut->opts = g_d64_opts;
    }

    /* Scan all 5 save slots into lightweight RAM cache. */
    for (uint8_t slot = 0u; slot < D64_SAVE_MAX_SLOTS; ++slot)
        (void)d64_save_read_slot_meta(slot, &s_slots[slot]);
}

int d64_save_available(void)
{
    return sys_save_present();
}

const d64_pilot_t *d64_save_pilot(uint8_t idx)
{
    if (idx >= D64_SAVE_MAX_PILOTS)
        return NULL;
    return &s_roster.pilots[idx];
}

const d64_pilot_t *d64_save_active_pilot(void)
{
    ensure_valid_active_pilot();
    return &s_roster.pilots[s_roster.active_pilot];
}

uint8_t d64_save_active_pilot_idx(void)
{
    ensure_valid_active_pilot();
    return s_roster.active_pilot;
}

int d64_save_select_pilot(uint8_t idx)
{
    if (idx >= D64_SAVE_MAX_PILOTS || !s_roster.pilots[idx].used)
        return -1;
    s_roster.active_pilot = idx;
    (void)d64_save_flush_roster();
    return 0;
}

int d64_save_create_or_rename_pilot(uint8_t idx, const char *name)
{
    d64_pilot_t *p;
    if (idx >= D64_SAVE_MAX_PILOTS)
        return -1;
    p = &s_roster.pilots[idx];
    if (!p->used) {
        init_default_pilot(p, idx, name);
    } else {
        sanitize_pilot_name(p->name, name, idx);
        p->unlocked_mask |= 1u;
    }
    s_roster.active_pilot = idx;
    (void)d64_save_flush_roster();
    return 0;
}

int d64_save_delete_pilot(uint8_t idx)
{
    if (idx >= D64_SAVE_MAX_PILOTS)
        return -1;
    memset(&s_roster.pilots[idx], 0, sizeof(s_roster.pilots[idx]));
    ensure_valid_active_pilot();
    (void)d64_save_flush_roster();
    return 0;
}

int d64_save_pilot_level_unlocked(const d64_pilot_t *p, uint8_t level_index)
{
    if (level_index == 0u)
        return 1;
    if (!p || !p->used || level_index >= 32u)
        return 0;
    return ((p->unlocked_mask & (1u << level_index)) != 0u) ? 1 : 0;
}

void d64_save_set_pilot_difficulty(uint8_t difficulty)
{
    ensure_valid_active_pilot();
    s_roster.pilots[s_roster.active_pilot].difficulty = difficulty <= 4u ? difficulty : 1u;
}

void d64_save_sync_options(uint8_t display_mode)
{
    s_roster.music_on     = g_d64_opts.music_on ? 1u : 0u;
    s_roster.music_source = (g_d64_opts.music_source <= D64_MUSIC_SRC_SD_MIDI)
                                ? g_d64_opts.music_source : D64_MUSIC_SRC_AUTO;
    s_roster.sfx_on       = g_d64_opts.sfx_on ? 1u : 0u;
    s_roster.invert_pitch = g_d64_opts.invert_pitch ? 1u : 0u;
    s_roster.tex_filter   = g_d64_opts.tex_filter ? 1u : 0u;
    s_roster.vi_filter    = g_d64_opts.vi_filter <= 2u ? g_d64_opts.vi_filter : 0u;
    s_roster.rdp_dither   = g_d64_opts.rdp_dither <= 2u ? g_d64_opts.rdp_dither : 0u;
    s_roster.rdp_aa       = g_d64_opts.rdp_aa ? 1u : 0u;
    s_roster.fog_on       = g_d64_opts.fog_on ? 1u : 0u;
    s_roster.widescreen   = g_d64_opts.widescreen ? 1u : 0u;
    s_roster.decals_on    = g_d64_opts.decals_on ? 1u : 0u;
    s_roster.emissive_on  = g_d64_opts.emissive_on ? 1u : 0u;
    s_roster.pip_mode     = g_d64_opts.pip_mode <= 2u ? g_d64_opts.pip_mode : 1u;
    s_roster.display_mode = display_mode < SYS_DISPLAY_MODES ? display_mode : 0u;
    d64_gpu_set_filter(g_d64_opts.tex_filter);
    d64_gpu_set_dither(g_d64_opts.rdp_dither);
    d64_gpu_set_aa(g_d64_opts.rdp_aa);
    d64_gpu_set_fog(g_d64_opts.fog_on);
    {
        d64_game_state_t *mut = d64_game_state_mut();
        if (mut)
            mut->opts = g_d64_opts;
    }
    (void)d64_save_flush_roster();
}

uint8_t d64_save_saved_display_mode(void)
{
    return s_roster.display_mode < SYS_DISPLAY_MODES ? s_roster.display_mode : 0u;
}

int d64_save_record_level_clear(uint8_t level_index, uint32_t score, uint16_t kills,
                                uint16_t hostages, uint32_t ticks,
                                const d64_ship_t *carry_ship, uint32_t max_levels)
{
    d64_pilot_t *p;
    int unlocked_new = 0;

    ensure_valid_active_pilot();
    p = &s_roster.pilots[s_roster.active_pilot];

    if (level_index < 32u) {
        p->cleared_mask  |= (1u << level_index);
        p->unlocked_mask |= (1u << level_index);
    }
    if ((uint32_t)level_index + 1u < max_levels && (uint32_t)level_index + 1u < 32u) {
        uint32_t next_bit = 1u << (uint32_t)(level_index + 1u);
        if ((p->unlocked_mask & next_bit) == 0u)
            unlocked_new = 1;
        p->unlocked_mask |= next_bit;
        if ((uint8_t)(level_index + 1u) > p->highest_level)
            p->highest_level = (uint8_t)(level_index + 1u);
    }
    p->levels_cleared = popcount32(p->cleared_mask);
    p->total_kills   += (uint32_t)kills;
    {
        uint32_t nh = (uint32_t)p->total_hostages + (uint32_t)hostages;
        p->total_hostages = (nh > 65535u) ? 65535u : (uint16_t)nh;
    }
    if (score > p->total_score)
        p->total_score = score;

    if (level_index < D64_SAVE_MAX_LEVELS) {
        uint32_t sx100 = score / 100u;
        uint32_t sec   = ticks / D64_TICK_HZ;
        if (sx100 > 65535u) sx100 = 65535u;
        if ((uint16_t)sx100 > p->best_score_x100[level_index])
            p->best_score_x100[level_index] = (uint16_t)sx100;
        if (sec < 1u) sec = 1u;
        if (sec > 65535u) sec = 65535u;
        if (p->best_time_sec[level_index] == 0u || (uint16_t)sec < p->best_time_sec[level_index])
            p->best_time_sec[level_index] = (uint16_t)sec;
    }

    if (carry_ship) {
        p->carry_valid  = 1u;
        p->carry_level  = ((uint32_t)level_index + 1u < D64_SAVE_MAX_LEVELS)
                              ? (uint8_t)(level_index + 1u) : level_index;
        p->lives        = carry_ship->lives;
        p->primary_mask = carry_ship->primary_mask;
        p->laser_level  = carry_ship->laser_level;
        p->quad_lasers  = carry_ship->quad_lasers;
        p->weapon       = carry_ship->weapon;
        p->sec_weapon   = carry_ship->sec_weapon;
        memcpy(p->sec_ammo, carry_ship->sec_ammo, D64_SEC_COUNT);
        p->d2_flags     = carry_ship->d2_flags;
        p->vulcan_ammo  = carry_ship->vulcan_ammo;
        p->shields      = carry_ship->shields;
        p->energy       = carry_ship->energy;
        p->carry_score  = score;
    }

    (void)d64_save_flush_roster();
    return unlocked_new;
}

const d64_save_slot_info_t *d64_save_slot_info(uint8_t slot)
{
    if (slot >= D64_SAVE_MAX_SLOTS)
        return NULL;
    return &s_slots[slot];
}

int d64_save_read_slot_meta(uint8_t slot, d64_save_slot_info_t *out)
{
    uint32_t off;
    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (slot >= D64_SAVE_MAX_SLOTS || !sys_save_present())
        return -1;
    off = D64_SAVE_SLOT_BASE + (uint32_t)slot * D64_SAVE_SLOT_SIZE;
    if (sys_save_read(s_stage, off, D64_SAVE_SLOT_SIZE) != 0)
        return -1;
    return parse_slot_meta_from_stage(out);
}

int d64_save_write_slot(uint8_t slot, const d64_level_view_t *lvl, const d64_game_state_t *gs)
{
    uint32_t payload_len = 0u;
    uint32_t off, crc;
    const d64_pilot_t *ap;

    if (slot >= D64_SAVE_MAX_SLOTS || !lvl || !gs || !sys_save_present())
        return -1;
    if (d64_game_save_pack(lvl, gs, s_stage, D64_SAVE_SLOT_SIZE, &payload_len) != 0)
        return -1;
    if (payload_len < 64u || payload_len > D64_SAVE_SLOT_SIZE - 4u)
        return -1;

    ap = d64_save_active_pilot();
    s_stage[6] = s_roster.active_pilot;
    memset(s_stage + 48, 0, D64_PILOT_NAME_LEN + 1u);
    if (ap)
        memcpy(s_stage + 48, ap->name, D64_PILOT_NAME_LEN);
    s_stage[48u + D64_PILOT_NAME_LEN] = '\0';

    if (payload_len < D64_SAVE_SLOT_SIZE - 4u)
        memset(s_stage + payload_len, 0, (D64_SAVE_SLOT_SIZE - 4u) - payload_len);

    crc = d64_crc32(0u, s_stage, D64_SAVE_SLOT_SIZE - 4u);
    put_be32(s_stage + D64_SAVE_SLOT_SIZE - 4u, crc);

    off = D64_SAVE_SLOT_BASE + (uint32_t)slot * D64_SAVE_SLOT_SIZE;
    if (sys_save_write(s_stage, off, D64_SAVE_SLOT_SIZE) != 0)
        return -1;

    (void)parse_slot_meta_from_stage(&s_slots[slot]);
    return 0;
}

int d64_save_load_slot(uint8_t slot, const d64_level_view_t *lvl)
{
    uint32_t off;
    d64_save_slot_info_t meta;

    if (slot >= D64_SAVE_MAX_SLOTS || !lvl || !lvl->loaded || !sys_save_present())
        return -1;
    off = D64_SAVE_SLOT_BASE + (uint32_t)slot * D64_SAVE_SLOT_SIZE;
    if (sys_save_read(s_stage, off, D64_SAVE_SLOT_SIZE) != 0)
        return -1;
    if (parse_slot_meta_from_stage(&meta) != 0)
        return -1;

    s_slots[slot] = meta;
    return d64_game_save_unpack(lvl, s_stage, meta.payload_bytes);
}
