/* SPDX-License-Identifier: MIT */
/* Clean-room C99 Q16.16 fixed-point Descent 1/2 simulation.
 * Multiplayer-first (1..8 players, Solo, Co-op, Anarchy & Team Anarchy, split-screen & QW net).
 * Full Descent 1 demo gameplay: 6-DOF flight, primary/secondary weapons, keys, locked & blastable
 * doors, triggers, energy centers, hostages, reactor & boss destruction, countdown & mine exit.
 * Zero floating point, zero post-boot malloc, deterministic host == cart. */
#include <string.h>
#include "d64/fixed.h"
#include "d64/game.h"
#include "d64/mem.h"
#include "d64/net.h"
#include "engine/core/sys.h"

#define SHIP_RADIUS_FIX      308019        /* 4.7 in Q16.16 */
#define SHIP_DRAG_Q16        2162          /* 0.0330 per 60 Hz sub-step */
#define SHIP_ACCEL_SUB_FIX   127795        /* 1.95 u/s per 60 Hz sub-step */
#define SHIP_DIAG_MAX_Q16    88474         /* 1.35x single-axis diagonal cap */
#define SHIP_MAX_SPEED_FIX   D64_I2F(65)
#define SHIP_WIGGLE_AMP_Q16  9830          /* 0.15 in Q16.16 */
#define SHIP_WIGGLE_SPD_FIX  D64_I2F(6)
#define SHIP_ROT_ACCEL       115           /* angle units / 60 Hz sub-step */
#define SHIP_ROT_MAX         1024
#define SHIP_MASS            4
#define FUSION_RECOIL_FIX    D64_I2F(14)
#define MEGA_RECOIL_FIX      D64_I2F(18)
#define SHOT_SPEED_FIX       D64_I2F(150)
#define MISSILE_SPEED_FIX    D64_I2F(110)
#define SHOT_OWNER_ROBOT     0xffu

const d64_qw_capture_t *g_d64_qw_capture;
d64_options_t g_d64_opts = {
    0u, /* invert_pitch */
    1u, /* music_on */
    1u, /* sfx_on */
    0u, /* music_source */
    1u, /* tex_filter */
    0u, /* vi_filter */
    0u, /* rdp_dither */
    0u, /* rdp_aa */
    0u, /* fog_on */
    0u, /* widescreen */
    1u, /* decals_on */
    1u, /* emissive_on */
    1u  /* pip_mode */
};
static d64_game_state_t *gs;

void d64_game_init(void)
{
    if (!gs)
        gs = (d64_game_state_t *)d64_mem_alloc_aligned(D64_MEM_state, (uint32_t)sizeof(*gs), 16u);
    memset(gs, 0, sizeof(*gs));
    gs->opts = g_d64_opts;
}

const d64_game_state_t *d64_game_state(void)
{
    return gs;
}

d64_game_state_t *d64_game_state_mut(void)
{
    return gs;
}

int d64_door_blocks_vis(const d64_game_state_t *st, uint8_t door_idx)
{
    const d64_door_t *d;
    if (!st || door_idx == 0xffu || door_idx >= st->ndoors)
        return 0;
    d = &st->doors[door_idx];
    if (d->wall_type == D64_WALL_OPEN || d->wall_type == D64_WALL_ILLUSION ||
        d->wall_type == D64_WALL_OVERLAY)
        return 0;
    if (d->see_through != 0u)
        return 0;
    return (d->state == 0u && d->open_frac == 0u) ? 1 : 0;
}

static inline int is_active_forcefield(const d64_door_t *d)
{
    return ((d->d2_flags & D64_DOOR_FLAG_FORCEFIELD) != 0u &&
            d->wall_type == D64_WALL_CLOSED && d->state == 0u);
}

static void update_door_see_through(const d64_level_view_t *lvl, d64_door_t *d)
{
    int has_cutout = (lvl && lvl->tex_hdr && lvl->tex_entries &&
                      d->material_id < lvl->tex_hdr->count &&
                      (lvl->tex_entries[d->material_id].flags & D64_GPU_CUTOUT) != 0u);
    if (d->wall_type == D64_WALL_ILLUSION) {
        d->see_through = 1u;
    } else if (d->wall_type == D64_WALL_OPEN || d->wall_type == D64_WALL_OVERLAY) {
        d->see_through = 0u;
    } else {
        d->see_through = ((d->d2_flags & (D64_DOOR_FLAG_FORCEFIELD | D64_DOOR_FLAG_CLOAKED)) != 0u ||
                          has_cutout) ? 1u : 0u;
    }
}

void d64_game_notify(const char *msg)
{
    size_t i;
    if (!gs || !msg)
        return;
    for (i = 0u; i + 1u < sizeof(gs->hud_msg) && msg[i]; ++i)
        gs->hud_msg[i] = msg[i];
    gs->hud_msg[i] = '\0';
    gs->hud_msg_ticks = 75u; /* 2.5 seconds @ 30 Hz */
}

void d64_pad_to_input(const d64_pad_t *pad, uint32_t seq, d64_input_t *out)
{
    int sx, sy, roll = 0, thrust = 0, strafe_x = 0, strafe_y = 0;
    int pitch_sign = g_d64_opts.invert_pitch ? 1 : -1;
    memset(out, 0, sizeof(*out));
    out->seq = seq;
    if (!pad)
        return;
    out->buttons = pad->buttons;
    sx = pad->stick_x;
    sy = pad->stick_y;
    if (sx > -8 && sx < 8) sx = 0;
    if (sy > -8 && sy < 8) sy = 0;
    if (pad->buttons & D64_BTN_L)       roll -= 127;
    if (pad->buttons & D64_BTN_A)       thrust += 127;
    if (pad->buttons & D64_BTN_B)       thrust -= 127;
    if (pad->buttons & D64_BTN_C_LEFT)  strafe_x -= 127;
    if (pad->buttons & D64_BTN_C_RIGHT) strafe_x += 127;
    if (pad->buttons & D64_BTN_C_DOWN)  strafe_y -= 127;
    if (pad->buttons & D64_BTN_C_UP)    strafe_y += 127;
    out->yaw      = (int8_t)sx;
    out->pitch    = (int8_t)(sy * pitch_sign);
    out->roll     = (int8_t)roll;
    out->thrust   = (int8_t)thrust;
    out->strafe_x = (int8_t)strafe_x;
    out->strafe_y = (int8_t)strafe_y;
}

static int32_t plane_dist_q14(const int16_t n[3], int32_t d, d64_vec3 pos)
{
    int64_t dot = (int64_t)n[0] * pos.x +
                  (int64_t)n[1] * pos.y +
                  (int64_t)n[2] * pos.z;
    return (int32_t)(dot >> 16) - d;
}

static int32_t seg_min_plane_dist(const d64_level_view_t *lvl, uint16_t seg, d64_vec3 pos)
{
    const d64_seg_t *s = &lvl->segs[seg];
    int32_t min_d = INT32_MAX;
    uint16_t i;
    int any = 0;

    for (i = 0u; i < s->portal_count; ++i) {
        const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
        int32_t d = plane_dist_q14(pt->plane_n, pt->plane_d, pos);
        if (!any || d < min_d) {
            min_d = d;
            any = 1;
        }
    }
    for (i = 0u; i < s->coll_count; ++i) {
        const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + i];
        int32_t d = plane_dist_q14(ct->n, ct->d, pos);
        if (!any || d < min_d) {
            min_d = d;
            any = 1;
        }
    }
    return any ? min_d : INT32_MIN;
}

typedef struct {
    uint16_t seg[8];
    uint8_t  side[8];
    uint8_t  count;
} d64_cross_log_t;

static uint16_t track_segment_log(const d64_level_view_t *lvl, uint16_t seg, d64_vec3 pos,
                                  d64_cross_log_t *log)
{
    int hop;
    if (!lvl || !lvl->loaded || seg >= lvl->hdr->nsegs)
        return 0u;

    for (hop = 0; hop < 4; ++hop) {
        const d64_seg_t *s = &lvl->segs[seg];
        int32_t cur_score = seg_min_plane_dist(lvl, seg, pos);
        int32_t best_score = cur_score;
        uint16_t best_seg = seg;
        uint8_t best_side = 0u;
        uint16_t i;

        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            int32_t dist, nb_score;
            if (d64_door_blocks(gs, pt->door_idx) || pt->neighbor_seg >= lvl->hdr->nsegs)
                continue;
            dist = plane_dist_q14(pt->plane_n, pt->plane_d, pos);
            if (dist >= 0)
                continue;
            nb_score = seg_min_plane_dist(lvl, pt->neighbor_seg, pos);
            if (nb_score > best_score) {
                best_score = nb_score;
                best_seg = pt->neighbor_seg;
                best_side = pt->side;
            }
        }
        if (best_seg == seg)
            break;
        if (log && log->count < 8u) {
            log->seg[log->count]  = seg;
            log->side[log->count] = best_side;
            log->count++;
        }
        seg = best_seg;
    }
    return seg;
}

static uint16_t track_segment(const d64_level_view_t *lvl, uint16_t seg, d64_vec3 pos)
{
    return track_segment_log(lvl, seg, pos, NULL);
}

static int64_t seg_dist_sq_q8(const int32_t p[3], const int32_t a[3], const int32_t b[3])
{
    int64_t abx = (int64_t)b[0] - a[0];
    int64_t aby = (int64_t)b[1] - a[1];
    int64_t abz = (int64_t)b[2] - a[2];
    int64_t apx = (int64_t)p[0] - a[0];
    int64_t apy = (int64_t)p[1] - a[1];
    int64_t apz = (int64_t)p[2] - a[2];
    int64_t len2 = abx * abx + aby * aby + abz * abz;
    int64_t dx, dy, dz;
    if (len2 > 0) {
        int64_t dot = apx * abx + apy * aby + apz * abz;
        if (dot <= 0) {
            dx = apx; dy = apy; dz = apz;
        } else if (dot >= len2) {
            dx = (int64_t)p[0] - b[0];
            dy = (int64_t)p[1] - b[1];
            dz = (int64_t)p[2] - b[2];
        } else {
            int64_t cx = a[0] + (abx * dot) / len2;
            int64_t cy = a[1] + (aby * dot) / len2;
            int64_t cz = a[2] + (abz * dot) / len2;
            dx = p[0] - cx; dy = p[1] - cy; dz = p[2] - cz;
        }
    } else {
        dx = apx; dy = apy; dz = apz;
    }
    return dx * dx + dy * dy + dz * dz;
}

static int point_in_tri_q8(d64_vec3 q_pos, const int16_t a[3], const int16_t b[3],
                           const int16_t c[3], int32_t pad_i)
{
    int32_t qx = D64_F2I(q_pos.x), qy = D64_F2I(q_pos.y), qz = D64_F2I(q_pos.z);
    int16_t minx = a[0], maxx = a[0];
    int16_t miny = a[1], maxy = a[1];
    int16_t minz = a[2], maxz = a[2];
    int32_t q[3], v0[3], v1[3], v2[3];
    int64_t e0[3], e1[3], e2[3], f0[3], tn[3];
    int64_t w0[3], w1[3], w2[3], c0[3], c1[3], c2[3];
    int64_t s0, s1, s2;
    int k;

    if (b[0] < minx) minx = b[0];
    if (b[0] > maxx) maxx = b[0];
    if (c[0] < minx) minx = c[0];
    if (c[0] > maxx) maxx = c[0];
    if (b[1] < miny) miny = b[1];
    if (b[1] > maxy) maxy = b[1];
    if (c[1] < miny) miny = c[1];
    if (c[1] > maxy) maxy = c[1];
    if (b[2] < minz) minz = b[2];
    if (b[2] > maxz) maxz = b[2];
    if (c[2] < minz) minz = c[2];
    if (c[2] > maxz) maxz = c[2];
    if (qx < minx - pad_i || qx > maxx + pad_i ||
        qy < miny - pad_i || qy > maxy + pad_i ||
        qz < minz - pad_i || qz > maxz + pad_i)
        return 0;

    q[0] = q_pos.x >> 8; q[1] = q_pos.y >> 8; q[2] = q_pos.z >> 8;
    for (k = 0; k < 3; ++k) {
        v0[k] = (int32_t)a[k] << 8;
        v1[k] = (int32_t)b[k] << 8;
        v2[k] = (int32_t)c[k] << 8;
        e0[k] = (int64_t)v1[k] - v0[k];
        e1[k] = (int64_t)v2[k] - v1[k];
        e2[k] = (int64_t)v0[k] - v2[k];
        f0[k] = (int64_t)v2[k] - v0[k];
        w0[k] = (int64_t)q[k] - v0[k];
        w1[k] = (int64_t)q[k] - v1[k];
        w2[k] = (int64_t)q[k] - v2[k];
    }
    tn[0] = (e0[1] * f0[2] - e0[2] * f0[1]) >> 10;
    tn[1] = (e0[2] * f0[0] - e0[0] * f0[2]) >> 10;
    tn[2] = (e0[0] * f0[1] - e0[1] * f0[0]) >> 10;

    c0[0] = (e0[1] * w0[2] - e0[2] * w0[1]) >> 10;
    c0[1] = (e0[2] * w0[0] - e0[0] * w0[2]) >> 10;
    c0[2] = (e0[0] * w0[1] - e0[1] * w0[0]) >> 10;
    c1[0] = (e1[1] * w1[2] - e1[2] * w1[1]) >> 10;
    c1[1] = (e1[2] * w1[0] - e1[0] * w1[2]) >> 10;
    c1[2] = (e1[0] * w1[1] - e1[1] * w1[0]) >> 10;
    c2[0] = (e2[1] * w2[2] - e2[2] * w2[1]) >> 10;
    c2[1] = (e2[2] * w2[0] - e2[0] * w2[2]) >> 10;
    c2[2] = (e2[0] * w2[1] - e2[1] * w2[0]) >> 10;

    s0 = c0[0] * tn[0] + c0[1] * tn[1] + c0[2] * tn[2];
    s1 = c1[0] * tn[0] + c1[1] * tn[1] + c1[2] * tn[2];
    s2 = c2[0] * tn[0] + c2[1] * tn[1] + c2[2] * tn[2];
    return (s0 >= 0 && s1 >= 0 && s2 >= 0);
}

static int point_in_portal_q8(d64_vec3 q_pos, const int16_t verts[4][3])
{
    int32_t qx = D64_F2I(q_pos.x), qy = D64_F2I(q_pos.y), qz = D64_F2I(q_pos.z);
    int16_t minx = verts[0][0], maxx = verts[0][0];
    int16_t miny = verts[0][1], maxy = verts[0][1];
    int16_t minz = verts[0][2], maxz = verts[0][2];
    int32_t q[3], v[4][3];
    int64_t tol2 = 256LL * 256LL; /* 1.0 world unit seam tolerance in Q8 */
    int c, k;

    for (c = 1; c < 4; ++c) {
        if (verts[c][0] < minx) minx = verts[c][0];
        if (verts[c][0] > maxx) maxx = verts[c][0];
        if (verts[c][1] < miny) miny = verts[c][1];
        if (verts[c][1] > maxy) maxy = verts[c][1];
        if (verts[c][2] < minz) minz = verts[c][2];
        if (verts[c][2] > maxz) maxz = verts[c][2];
    }
    if (qx < minx - 2 || qx > maxx + 2 ||
        qy < miny - 2 || qy > maxy + 2 ||
        qz < minz - 2 || qz > maxz + 2)
        return 0;

    if (point_in_tri_q8(q_pos, verts[0], verts[1], verts[2], 2) ||
        point_in_tri_q8(q_pos, verts[0], verts[2], verts[3], 2))
        return 1;

    q[0] = q_pos.x >> 8; q[1] = q_pos.y >> 8; q[2] = q_pos.z >> 8;
    for (c = 0; c < 4; ++c)
        for (k = 0; k < 3; ++k)
            v[c][k] = (int32_t)verts[c][k] << 8;
    for (c = 0; c < 4; ++c) {
        if (seg_dist_sq_q8(q, v[c], v[(c + 1) & 3]) <= tol2)
            return 1;
    }
    return 0;
}

static int ray_hits_seg_solid(const d64_level_view_t *lvl, uint16_t seg,
                              d64_vec3 pos_a, d64_vec3 pos_b, d64_vec3 ray,
                              int32_t t_min_q16, int32_t t_max_q16)
{
    const d64_seg_t *s = &lvl->segs[seg];
    uint16_t i;
    if (t_max_q16 <= t_min_q16)
        return 0;
    for (i = 0u; i < s->coll_count; ++i) {
        const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + i];
        int32_t da = plane_dist_q14(ct->n, ct->d, pos_a);
        int32_t db = plane_dist_q14(ct->n, ct->d, pos_b);
        int64_t denom = (int64_t)da - (int64_t)db;
        int32_t t_q16;
        d64_vec3 q;
        if (da < 0 || db >= 0 || denom <= 0)
            continue;
        t_q16 = (int32_t)(((int64_t)da << 16) / denom);
        if (t_q16 <= t_min_q16 || t_q16 >= t_max_q16)
            continue;
        q.x = pos_a.x + d64_fix_mul(ray.x, t_q16);
        q.y = pos_a.y + d64_fix_mul(ray.y, t_q16);
        q.z = pos_a.z + d64_fix_mul(ray.z, t_q16);
        if (point_in_tri_q8(q, ct->v0, ct->v1, ct->v2, 1))
            return 1;
    }
    return 0;
}

/* Portal-walked segment-to-segment line-of-sight (up to 12 hops, <= 240 u). */
int d64_los_clear(const d64_level_view_t *lvl, const d64_game_state_t *st,
                  uint16_t seg_a, d64_vec3 pos_a, uint16_t seg_b, d64_vec3 pos_b)
{
    d64_vec3 ray;
    int32_t dx, dy, dz;
    int64_t dist_sq;
    uint16_t cur_seg = seg_a;
    uint16_t trail[13];
    int32_t cur_t = 0;
    int hop;

    if (!lvl || !lvl->loaded || seg_a >= lvl->hdr->nsegs || seg_b >= lvl->hdr->nsegs)
        return 0;

    ray.x = pos_b.x - pos_a.x;
    ray.y = pos_b.y - pos_a.y;
    ray.z = pos_b.z - pos_a.z;
    dx = D64_F2I(ray.x);
    dy = D64_F2I(ray.y);
    dz = D64_F2I(ray.z);
    dist_sq = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
    if (dist_sq > 240LL * 240LL)
        return 0;
    if (dist_sq == 0)
        return (seg_a == seg_b) ? 1 : 0;

    for (hop = 0; hop <= 12; ++hop) {
        const d64_seg_t *s = &lvl->segs[cur_seg];
        const d64_portal_t *best_pt = NULL;
        int32_t best_t = 131072;
        uint16_t i;

        trail[hop] = cur_seg;
        if (cur_seg == seg_b)
            return !ray_hits_seg_solid(lvl, cur_seg, pos_a, pos_b, ray, cur_t, 65536);
        if (hop == 12)
            return 0;

        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            int32_t da, db, t_q16, t_eval;
            int64_t denom;
            d64_vec3 q;
            int seen = 0, k;

            if (pt->neighbor_seg >= lvl->hdr->nsegs)
                continue;
            for (k = 0; k <= hop; ++k) {
                if (trail[k] == pt->neighbor_seg) { seen = 1; break; }
            }
            if (seen)
                continue;

            da = plane_dist_q14(pt->plane_n, pt->plane_d, pos_a);
            db = plane_dist_q14(pt->plane_n, pt->plane_d, pos_b);
            denom = (int64_t)da - (int64_t)db;
            if (denom <= 0)
                continue;
            t_q16 = (int32_t)(((int64_t)da << 16) / denom);
            if (t_q16 < cur_t - 2048 || t_q16 > 65536 + 2048)
                continue;
            t_eval = t_q16 < 0 ? 0 : (t_q16 > 65536 ? 65536 : t_q16);
            q.x = pos_a.x + d64_fix_mul(ray.x, t_eval);
            q.y = pos_a.y + d64_fix_mul(ray.y, t_eval);
            q.z = pos_a.z + d64_fix_mul(ray.z, t_eval);
            if (!point_in_portal_q8(q, pt->verts))
                continue;
            if (t_q16 < best_t) {
                best_t = t_q16;
                best_pt = pt;
            }
        }

        if (!best_pt)
            return 0;
        if (d64_door_blocks(st, best_pt->door_idx))
            return 0;
        if (best_t > cur_t + 256 &&
            ray_hits_seg_solid(lvl, cur_seg, pos_a, pos_b, ray, cur_t, best_t - 256))
            return 0;
        cur_seg = best_pt->neighbor_seg;
        if (best_t > cur_t)
            cur_t = best_t;
    }
    return 0;
}

static int sphere_hits_tri(d64_vec3 pos, const d64_coll_tri_t *ct, int32_t dist_q14, d64_fix radius_fix)
{
    int32_t p[3], q[3], v0[3], v1[3], v2[3];
    int64_t e0[3], e1[3], e2[3], f0[3], tn[3];
    int64_t w0[3], w1[3], w2[3], c0[3], c1[3], c2[3];
    int64_t s0, s1, s2, r_q8, r2_q8;
    int k;

    /* Project pos onto triangle plane in Q8 (1 u = 256). */
    p[0] = pos.x >> 8; p[1] = pos.y >> 8; p[2] = pos.z >> 8;
    for (k = 0; k < 3; ++k) {
        v0[k] = (int32_t)ct->v0[k] << 8;
        v1[k] = (int32_t)ct->v1[k] << 8;
        v2[k] = (int32_t)ct->v2[k] << 8;
    }
    q[0] = (pos.x - (int32_t)(((int64_t)ct->n[0] * dist_q14) >> 12)) >> 8;
    q[1] = (pos.y - (int32_t)(((int64_t)ct->n[1] * dist_q14) >> 12)) >> 8;
    q[2] = (pos.z - (int32_t)(((int64_t)ct->n[2] * dist_q14) >> 12)) >> 8;

    for (k = 0; k < 3; ++k) {
        e0[k] = (int64_t)v1[k] - v0[k];
        e1[k] = (int64_t)v2[k] - v1[k];
        e2[k] = (int64_t)v0[k] - v2[k];
        f0[k] = (int64_t)v2[k] - v0[k];
    }
    tn[0] = (e0[1] * f0[2] - e0[2] * f0[1]) >> 10;
    tn[1] = (e0[2] * f0[0] - e0[0] * f0[2]) >> 10;
    tn[2] = (e0[0] * f0[1] - e0[1] * f0[0]) >> 10;

    for (k = 0; k < 3; ++k) {
        w0[k] = (int64_t)q[k] - v0[k];
        w1[k] = (int64_t)q[k] - v1[k];
        w2[k] = (int64_t)q[k] - v2[k];
    }
    c0[0] = (e0[1] * w0[2] - e0[2] * w0[1]) >> 10;
    c0[1] = (e0[2] * w0[0] - e0[0] * w0[2]) >> 10;
    c0[2] = (e0[0] * w0[1] - e0[1] * w0[0]) >> 10;
    c1[0] = (e1[1] * w1[2] - e1[2] * w1[1]) >> 10;
    c1[1] = (e1[2] * w1[0] - e1[0] * w1[2]) >> 10;
    c1[2] = (e1[0] * w1[1] - e1[1] * w1[0]) >> 10;
    c2[0] = (e2[1] * w2[2] - e2[2] * w2[1]) >> 10;
    c2[1] = (e2[2] * w2[0] - e2[0] * w2[2]) >> 10;
    c2[2] = (e2[0] * w2[1] - e2[1] * w2[0]) >> 10;

    s0 = c0[0] * tn[0] + c0[1] * tn[1] + c0[2] * tn[2];
    s1 = c1[0] * tn[0] + c1[1] * tn[1] + c1[2] * tn[2];
    s2 = c2[0] * tn[0] + c2[1] * tn[1] + c2[2] * tn[2];
    if (s0 >= 0 && s1 >= 0 && s2 >= 0)
        return 1;

    r_q8 = (int64_t)(radius_fix >> 8);
    r2_q8 = r_q8 * r_q8;
    if (seg_dist_sq_q8(p, v0, v1) < r2_q8) return 1;
    if (seg_dist_sq_q8(p, v1, v2) < r2_q8) return 1;
    if (seg_dist_sq_q8(p, v2, v0) < r2_q8) return 1;
    return 0;
}

static int collide_sphere_segment(const d64_level_view_t *lvl, uint16_t cur_seg,
                                  d64_vec3 prev_pos, d64_vec3 *pos, d64_vec3 *vel,
                                  d64_fix radius_fix, int restitution_num,
                                  uint32_t *wall_hits_out, int *hit_lava_out)
{
    uint16_t test_segs[7];
    uint16_t ntest = 0u, si_idx, i;
    int32_t radius_q14 = (int32_t)(radius_fix >> 2);
    int32_t rad_pad = (radius_fix >> 16) + 2;
    int hit = 0;

    if (!lvl || !lvl->loaded || cur_seg >= lvl->hdr->nsegs)
        return 0;

    test_segs[ntest++] = cur_seg;
    {
        const d64_seg_t *cs = &lvl->segs[cur_seg];
        for (i = 0u; i < cs->portal_count && ntest < 7u; ++i) {
            const d64_portal_t *pt = &lvl->portals[cs->portal_first + i];
            int32_t pdist;
            uint16_t k;
            int dup = 0;
            if (d64_door_blocks(gs, pt->door_idx) || pt->neighbor_seg >= lvl->hdr->nsegs)
                continue;
            pdist = plane_dist_q14(pt->plane_n, pt->plane_d, *pos);
            if (pdist >= radius_q14 + (3 * 16384))
                continue;
            for (k = 0u; k < ntest; ++k) {
                if (test_segs[k] == pt->neighbor_seg) { dup = 1; break; }
            }
            if (!dup)
                test_segs[ntest++] = pt->neighbor_seg;
        }
    }

    for (si_idx = 0u; si_idx < ntest; ++si_idx) {
        const d64_seg_t *s = &lvl->segs[test_segs[si_idx]];

        for (i = 0u; i < s->coll_count; ++i) {
            const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + i];
            int32_t dist_q14 = plane_dist_q14(ct->n, ct->d, *pos);
            int32_t prev_q14;
            if (dist_q14 >= radius_q14)
                continue;
            prev_q14 = plane_dist_q14(ct->n, ct->d, prev_pos);
            if (prev_q14 <= -radius_q14 * 2)
                continue;
            if (prev_q14 < 0 && dist_q14 <= -radius_q14 * 4)
                continue;
            {
                int32_t px = D64_F2I(pos->x);
                int32_t py = D64_F2I(pos->y);
                int32_t pz = D64_F2I(pos->z);
                int16_t minx = ct->v0[0], maxx = ct->v0[0];
                int16_t miny = ct->v0[1], maxy = ct->v0[1];
                int16_t minz = ct->v0[2], maxz = ct->v0[2];
                int32_t push_q14;
                d64_vec3 n_fix;
                d64_fix vn;

                if (ct->v1[0] < minx) minx = ct->v1[0];
                if (ct->v1[0] > maxx) maxx = ct->v1[0];
                if (ct->v2[0] < minx) minx = ct->v2[0];
                if (ct->v2[0] > maxx) maxx = ct->v2[0];
                if (ct->v1[1] < miny) miny = ct->v1[1];
                if (ct->v1[1] > maxy) maxy = ct->v1[1];
                if (ct->v2[1] < miny) miny = ct->v2[1];
                if (ct->v2[1] > maxy) maxy = ct->v2[1];
                if (ct->v1[2] < minz) minz = ct->v1[2];
                if (ct->v1[2] > maxz) maxz = ct->v1[2];
                if (ct->v2[2] < minz) minz = ct->v2[2];
                if (ct->v2[2] > maxz) maxz = ct->v2[2];
                if (px < minx - rad_pad || px > maxx + rad_pad ||
                    py < miny - rad_pad || py > maxy + rad_pad ||
                    pz < minz - rad_pad || pz > maxz + rad_pad)
                    continue;
                if (si_idx > 0u && !sphere_hits_tri(*pos, ct, dist_q14, radius_fix))
                    continue;

                push_q14 = (radius_q14 - dist_q14) + 32;
                pos->x += (d64_fix)(((int64_t)ct->n[0] * push_q14) >> 12);
                pos->y += (d64_fix)(((int64_t)ct->n[1] * push_q14) >> 12);
                pos->z += (d64_fix)(((int64_t)ct->n[2] * push_q14) >> 12);

                n_fix.x = (d64_fix)ct->n[0] << 2;
                n_fix.y = (d64_fix)ct->n[1] << 2;
                n_fix.z = (d64_fix)ct->n[2] << 2;
                vn = d64_vec3_dot(*vel, n_fix);
                if (vn < 0) {
                    d64_fix bounce = (d64_fix)(((int64_t)vn * restitution_num) >> 3);
                    vel->x -= d64_fix_mul(n_fix.x, bounce);
                    vel->y -= d64_fix_mul(n_fix.y, bounce);
                    vel->z -= d64_fix_mul(n_fix.z, bounce);
                }
                if ((ct->side_flags & D64_COLL_FLAG_LAVA) && hit_lava_out)
                    *hit_lava_out |= 1;
                if (wall_hits_out)
                    (*wall_hits_out)++;
                hit = 1;
            }
        }

        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            int32_t dist_q14, prev_q14;
            int16_t minx, maxx, miny, maxy, minz, maxz;
            int32_t px, py, pz, push_q14;
            d64_vec3 n_fix;
            d64_fix vn;
            int c, is_ff = 0;
            if (!d64_door_blocks(gs, pt->door_idx))
                continue;
            if (pt->door_idx < gs->ndoors && is_active_forcefield(&gs->doors[pt->door_idx]))
                is_ff = 1;
            dist_q14 = plane_dist_q14(pt->plane_n, pt->plane_d, *pos);
            if (dist_q14 >= radius_q14)
                continue;
            prev_q14 = plane_dist_q14(pt->plane_n, pt->plane_d, prev_pos);
            if (prev_q14 <= -radius_q14 * 2)
                continue;
            if (prev_q14 < 0 && dist_q14 <= -radius_q14 * 4)
                continue;
            minx = maxx = pt->verts[0][0];
            miny = maxy = pt->verts[0][1];
            minz = maxz = pt->verts[0][2];
            for (c = 1; c < 4; ++c) {
                if (pt->verts[c][0] < minx) minx = pt->verts[c][0];
                if (pt->verts[c][0] > maxx) maxx = pt->verts[c][0];
                if (pt->verts[c][1] < miny) miny = pt->verts[c][1];
                if (pt->verts[c][1] > maxy) maxy = pt->verts[c][1];
                if (pt->verts[c][2] < minz) minz = pt->verts[c][2];
                if (pt->verts[c][2] > maxz) maxz = pt->verts[c][2];
            }
            px = D64_F2I(pos->x); py = D64_F2I(pos->y); pz = D64_F2I(pos->z);
            if (px < minx - rad_pad || px > maxx + rad_pad ||
                py < miny - rad_pad || py > maxy + rad_pad ||
                pz < minz - rad_pad || pz > maxz + rad_pad)
                continue;
            push_q14 = (radius_q14 - dist_q14) + (is_ff ? 1024 : 32);
            pos->x += (d64_fix)(((int64_t)pt->plane_n[0] * push_q14) >> 12);
            pos->y += (d64_fix)(((int64_t)pt->plane_n[1] * push_q14) >> 12);
            pos->z += (d64_fix)(((int64_t)pt->plane_n[2] * push_q14) >> 12);
            n_fix.x = (d64_fix)pt->plane_n[0] << 2;
            n_fix.y = (d64_fix)pt->plane_n[1] << 2;
            n_fix.z = (d64_fix)pt->plane_n[2] << 2;
            vn = d64_vec3_dot(*vel, n_fix);
            if (vn < 0) {
                int eff_rest = is_ff ? 16 : restitution_num;
                d64_fix bounce = (d64_fix)(((int64_t)vn * eff_rest) >> 3);
                vel->x -= d64_fix_mul(n_fix.x, bounce);
                vel->y -= d64_fix_mul(n_fix.y, bounce);
                vel->z -= d64_fix_mul(n_fix.z, bounce);
            }
            if (is_ff) {
                d64_fix min_push = D64_I2F(18);
                if (d64_vec3_dot(*vel, n_fix) < min_push) {
                    vel->x += d64_fix_mul(n_fix.x, min_push);
                    vel->y += d64_fix_mul(n_fix.y, min_push);
                    vel->z += d64_fix_mul(n_fix.z, min_push);
                }
                if (hit_lava_out)
                    *hit_lava_out |= 2;
            }
            if (wall_hits_out)
                (*wall_hits_out)++;
            hit = 1;
        }
    }
    return hit;
}

static void emit_sfx(uint32_t sfx_id, uint32_t owner, d64_vec3 pos)
{
    uint8_t vol = 255u;
    int8_t pan = 0;
    uint8_t i;
    int is_world_pos;

    if (!gs || sfx_id >= D64_SFX_COUNT)
        return;

    if (g_d64_qw_capture && g_d64_qw_capture->snd_play)
        g_d64_qw_capture->snd_play(sfx_id, owner, pos.x, pos.y, pos.z, 255u);

    is_world_pos = (owner >= gs->player_count) ||
                   (sfx_id == D64_SFX_HIT) ||
                   (sfx_id == D64_SFX_EXPLODE) ||
                   (sfx_id == D64_SFX_DOOR) ||
                   (sfx_id == D64_SFX_DOOR_CLOSE) ||
                   (sfx_id == D64_SFX_MONITOR) ||
                   (sfx_id == D64_SFX_MATCEN) ||
                   (sfx_id == D64_SFX_ROBOT_LASER) ||
                   (sfx_id == D64_SFX_ROBOT_SEE);

    if (is_world_pos) {
        d64_vec3 cam_pos = gs->exit_seq_active ? gs->exit_cam_pos : gs->players[0].pos;
        d64_vec3 cam_r   = gs->exit_seq_active ? gs->exit_cam_orient.r : gs->players[0].orient.r;
        d64_fix dx = pos.x - cam_pos.x;
        d64_fix dy = pos.y - cam_pos.y;
        d64_fix dz = pos.z - cam_pos.z;
        int32_t dxi = D64_F2I(dx);
        int32_t dyi = D64_F2I(dy);
        int32_t dzi = D64_F2I(dz);
        int64_t d2 = (int64_t)dxi * dxi + (int64_t)dyi * dyi + (int64_t)dzi * dzi;
        uint32_t dist_u;
        if (d2 >= 240LL * 240LL)
            return;
        dist_u = (uint32_t)d64_isqrt64((uint64_t)d2);
        if (dist_u >= 240u)
            return;
        vol = (uint8_t)(255u - (dist_u * 235u) / 240u);
        if (dx != 0 || dy != 0 || dz != 0) {
            d64_vec3 nd = d64_vec3_norm((d64_vec3){ dx, dy, dz });
            d64_fix dot_r = d64_vec3_dot(nd, cam_r);
            int32_t pan_i = (int32_t)(((int64_t)dot_r * 127) >> 16);
            if (pan_i < -127) pan_i = -127;
            else if (pan_i > 127) pan_i = 127;
            pan = (int8_t)pan_i;
        }
    }

    gs->sfx_events |= (1u << sfx_id);

    /* Deduplicate same sfx_id within the same tick, keeping the louder instance. */
    for (i = 0u; i < gs->sfx_qcount; ++i) {
        if (gs->sfx_queue[i].id == (uint8_t)sfx_id) {
            if (vol > gs->sfx_queue[i].vol) {
                gs->sfx_queue[i].vol = vol;
                gs->sfx_queue[i].pan = pan;
            }
            return;
        }
    }

    if (gs->sfx_qcount < D64_MAX_SFX_EVENTS) {
        d64_sfx_ev_t *ev = &gs->sfx_queue[gs->sfx_qcount++];
        ev->id  = (uint8_t)sfx_id;
        ev->vol = vol;
        ev->pan = pan;
        ev->pad = 0u;
    } else {
        uint8_t min_i = 0u;
        for (i = 1u; i < D64_MAX_SFX_EVENTS; ++i) {
            if (gs->sfx_queue[i].vol < gs->sfx_queue[min_i].vol)
                min_i = i;
        }
        if (vol > gs->sfx_queue[min_i].vol) {
            gs->sfx_queue[min_i].id  = (uint8_t)sfx_id;
            gs->sfx_queue[min_i].vol = vol;
            gs->sfx_queue[min_i].pan = pan;
            gs->sfx_queue[min_i].pad = 0u;
        }
    }
}

static void place_player_spawn(const d64_level_view_t *lvl, unsigned p, int is_respawn)
{
    d64_ship_t *sh = &gs->players[p];
    uint16_t spawn_seg = lvl->hdr->spawn_seg;
    sh->vel = (d64_vec3){ 0, 0, 0 };
    sh->rotvel = (d64_vec3){ 0, 0, 0 };
    sh->lava_cd = 0u;
    sh->bump_sfx_cd = 0u;
    sh->fuel_sfx_cd = 0u;
    sh->fusion_sfx_cd = 0u;
    sh->missile_toggle = 0u;
    sh->orient.r = (d64_vec3){ lvl->hdr->spawn_orient[0], lvl->hdr->spawn_orient[1], lvl->hdr->spawn_orient[2] };
    sh->orient.u = (d64_vec3){ lvl->hdr->spawn_orient[3], lvl->hdr->spawn_orient[4], lvl->hdr->spawn_orient[5] };
    sh->orient.f = (d64_vec3){ lvl->hdr->spawn_orient[6], lvl->hdr->spawn_orient[7], lvl->hdr->spawn_orient[8] };
    d64_mat3_orthonormalize(&sh->orient);

    if (gs->match.mode == D64_MODE_ANARCHY || gs->match.mode == D64_MODE_TEAM_ANARCHY) {
        uint32_t stride = (lvl->hdr->nsegs > 8u) ? (lvl->hdr->nsegs / 8u) : 1u;
        uint32_t idx = (p + (is_respawn ? (gs->tick / 7u) : 0u)) % lvl->hdr->nsegs;
        spawn_seg = (uint16_t)((idx * stride) % lvl->hdr->nsegs);
        sh->pos.x = D64_I2F(lvl->segs[spawn_seg].sphere_center[0]);
        sh->pos.y = D64_I2F(lvl->segs[spawn_seg].sphere_center[1]);
        sh->pos.z = D64_I2F(lvl->segs[spawn_seg].sphere_center[2]);
    } else {
        sh->pos.x = lvl->hdr->spawn_pos[0];
        sh->pos.y = lvl->hdr->spawn_pos[1];
        sh->pos.z = lvl->hdr->spawn_pos[2];
        if (p > 0u) {
            int32_t side_off = (p & 1u) ? 7 : -7;
            int32_t up_off   = (p >= 2u) ? 4 : 0;
            sh->pos.x += d64_fix_mul(sh->orient.r.x, D64_I2F(side_off)) + d64_fix_mul(sh->orient.u.x, D64_I2F(up_off));
            sh->pos.y += d64_fix_mul(sh->orient.r.y, D64_I2F(side_off)) + d64_fix_mul(sh->orient.u.y, D64_I2F(up_off));
            sh->pos.z += d64_fix_mul(sh->orient.r.z, D64_I2F(side_off)) + d64_fix_mul(sh->orient.u.z, D64_I2F(up_off));
        }
    }
    sh->seg           = spawn_seg;
    sh->shields       = 100;
    sh->energy        = 100;
    sh->alive         = 1u;
    sh->respawn_ticks = 0u;
    sh->invuln_ticks  = is_respawn ? 60u : 0u;
    sh->cloak_ticks   = 0u;
    sh->fire_cd       = 0u;
    sh->sec_cd        = 0u;
    sh->fusion_charge = 0u;
    sh->spread_phase  = 0u;
    sh->energy_half   = 0u;
    sh->flare_cd      = 0u;
    sh->omega_charge  = 100u;
    sh->helix_phase   = 0u;
    sh->ab_active     = 0u;
    sh->ab_en_accum   = 0u;
    sh->hl_tick       = 0u;
    if (!is_respawn) {
        uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
        sh->lives              = 3u;
        sh->primary_mask       = (uint16_t)(1u << D64_WP_LASER);
        sh->weapon             = D64_WP_LASER;
        sh->laser_level        = 1u;
        sh->quad_lasers        = 0u;
        sh->vulcan_ammo        = 0u;
        sh->sec_weapon         = D64_SEC_CONCUSSION;
        sh->d2_flags           = 0u;
        sh->afterburner_charge = 0u;
        memset(sh->sec_ammo, 0, sizeof(sh->sec_ammo));
        sh->sec_ammo[D64_SEC_CONCUSSION] = (uint8_t)(2u + 5u - diff);
    }
}

void d64_game_carry_players(const d64_ship_t *prev, uint8_t count)
{
    unsigned p;
    if (!gs || !prev)
        return;
    for (p = 0u; p < gs->player_count && p < count; ++p) {
        d64_ship_t *dst = &gs->players[p];
        const d64_ship_t *src = &prev[p];
        dst->score              = src->score;
        dst->lives              = src->lives > 0u ? src->lives : 3u;
        dst->shields            = src->shields < 100 ? 100 : src->shields;
        dst->energy             = src->energy < 100 ? 100 : src->energy;
        dst->primary_mask       = src->primary_mask ? src->primary_mask : (uint16_t)(1u << D64_WP_LASER);
        dst->weapon             = src->weapon < D64_WP_COUNT ? src->weapon : D64_WP_LASER;
        dst->laser_level        = src->laser_level ? src->laser_level : 1u;
        dst->quad_lasers        = src->quad_lasers;
        dst->vulcan_ammo        = src->vulcan_ammo;
        dst->sec_weapon         = src->sec_weapon < D64_SEC_COUNT ? src->sec_weapon : D64_SEC_CONCUSSION;
        dst->omega_charge       = src->omega_charge ? src->omega_charge : 100u;
        dst->helix_phase        = src->helix_phase;
        dst->d2_flags           = src->d2_flags;
        dst->afterburner_charge = (src->d2_flags & D64_D2_AFTERBURNER) ? 255u : src->afterburner_charge;
        memcpy(dst->sec_ammo, src->sec_ammo, sizeof(dst->sec_ammo));
        if (dst->sec_ammo[D64_SEC_CONCUSSION] < 3u)
            dst->sec_ammo[D64_SEC_CONCUSSION] = 3u;
    }
}

static d64_shot_t *spawn_shot_ex(uint8_t owner, uint8_t kind, uint8_t wp_id, d64_vec3 pos,
                                 d64_vec3 dir, uint16_t seg, int16_t dmg, d64_fix speed,
                                 uint16_t ttl, uint8_t splash, uint8_t homing)
{
    unsigned i;
    for (i = 0u; i < D64_MAX_SHOTS; ++i) {
        if (!gs->shots[i].active) {
            d64_shot_t *sh = &gs->shots[i];
            sh->active     = 1u;
            sh->owner      = owner;
            sh->kind       = kind;
            sh->wp_id      = wp_id;
            sh->splash     = splash;
            sh->homing     = homing;
            sh->arm_ticks  = 0u;
            sh->stuck      = 0u;
            sh->persistent   = 0u;
            sh->last_hit_r   = 0xffu;
            sh->bounces_left = 0u;
            sh->is_matter    = 0u;
            sh->src_rob_type = 0xffu;
            sh->seg          = seg;
            sh->pos        = pos;
            sh->vel.x      = d64_fix_mul(dir.x, speed) / (int32_t)D64_TICK_HZ;
            sh->vel.y      = d64_fix_mul(dir.y, speed) / (int32_t)D64_TICK_HZ;
            sh->vel.z      = d64_fix_mul(dir.z, speed) / (int32_t)D64_TICK_HZ;
            sh->ttl        = ttl;
            sh->damage     = dmg;
            return sh;
        }
    }
    return NULL;
}

static void spawn_fx_ex(d64_vec3 pos, uint16_t seg, uint8_t ttl, uint8_t size,
                        uint8_t spr_slot, uint8_t flags)
{
    unsigned i, pick = 0u;
    uint8_t min_ttl = 255u;
    for (i = 0u; i < D64_MAX_FX; ++i) {
        if (!gs->fx[i].active) {
            pick = i;
            break;
        }
        if (gs->fx[i].ttl < min_ttl) {
            min_ttl = gs->fx[i].ttl;
            pick = i;
        }
    }
    gs->fx[pick].pos      = pos;
    gs->fx[pick].seg      = seg;
    gs->fx[pick].active   = 1u;
    gs->fx[pick].ttl      = ttl;
    gs->fx[pick].max_ttl  = ttl;
    gs->fx[pick].size     = size;
    gs->fx[pick].spr_slot = spr_slot;
    gs->fx[pick].flags    = flags;
}

static void spawn_fx(d64_vec3 pos, uint16_t seg, uint8_t ttl, uint8_t size)
{
    spawn_fx_ex(pos, seg, ttl, size, D64_SPR_EXPLOSION, 0u);
}

static void spawn_decal(d64_vec3 pos, d64_vec3 normal, uint16_t seg, uint8_t radius, uint8_t kind)
{
    d64_decal_t *dc;
    int32_t px, py, pz, nx, ny, nz;
    if (!gs)
        return;
    dc = &gs->decals[gs->decal_head % D64_MAX_DECALS];
    gs->decal_head = (uint8_t)((gs->decal_head + 1u) % D64_MAX_DECALS);
    px = D64_F2I(pos.x + D64_FIX_HALF);
    py = D64_F2I(pos.y + D64_FIX_HALF);
    pz = D64_F2I(pos.z + D64_FIX_HALF);
    if (px < -32768) px = -32768; else if (px > 32767) px = 32767;
    if (py < -32768) py = -32768; else if (py > 32767) py = 32767;
    if (pz < -32768) pz = -32768; else if (pz > 32767) pz = 32767;
    nx = (int32_t)(((int64_t)normal.x * 127) >> 16);
    ny = (int32_t)(((int64_t)normal.y * 127) >> 16);
    nz = (int32_t)(((int64_t)normal.z * 127) >> 16);
    if (nx < -127) nx = -127; else if (nx > 127) nx = 127;
    if (ny < -127) ny = -127; else if (ny > 127) ny = 127;
    if (nz < -127) nz = -127; else if (nz > 127) nz = 127;
    if (radius < 2u) radius = 2u;
    if (radius > 6u) radius = 6u;
    dc->pos[0]    = (int16_t)px;
    dc->pos[1]    = (int16_t)py;
    dc->pos[2]    = (int16_t)pz;
    dc->normal[0] = (int8_t)nx;
    dc->normal[1] = (int8_t)ny;
    dc->normal[2] = (int8_t)nz;
    dc->radius    = radius;
    dc->seg       = seg;
    dc->ttl       = 900u;
    dc->active    = 1u;
    dc->kind      = kind;
}

static void spawn_weapon_impact_fx(uint8_t wp_id, uint8_t kind, uint8_t splash,
                                   d64_vec3 pos, uint16_t seg)
{
    if (kind == D64_SHOT_MEGA || kind == D64_SHOT_EARTHSHAKER || wp_id == 18u || wp_id == 28u) {
        spawn_fx_ex(pos, seg, 20u, 32u, D64_SPR_EXP_BIG, 0u);
    } else if (kind == D64_SHOT_FLASH) {
        spawn_fx_ex(pos, seg, 14u, 22u, D64_SPR_EXP_BIG, D64_FX_TRANSLUCENT);
    } else if (kind == D64_SHOT_FUSION || wp_id == 14u) {
        spawn_fx_ex(pos, seg, 12u, 6u, D64_SPR_FUSION_HIT, D64_FX_TRANSLUCENT);
    } else if (kind == D64_SHOT_GAUSS) {
        spawn_fx_ex(pos, seg, 10u, 6u, D64_SPR_SPARK_2, D64_FX_TRANSLUCENT);
    } else if (kind == D64_SHOT_HELIX) {
        spawn_fx_ex(pos, seg, 8u, 4u, D64_SPR_SPARK_4, D64_FX_TRANSLUCENT);
    } else if (kind == D64_SHOT_PHOENIX) {
        spawn_fx_ex(pos, seg, 8u, 4u, D64_SPR_SPARK_1, D64_FX_TRANSLUCENT);
    } else if (splash > 0u || kind == D64_SHOT_CONCUSSION || kind == D64_SHOT_HOMING ||
               kind == D64_SHOT_PROX || kind == D64_SHOT_SMART || kind == D64_SHOT_GUIDED ||
               kind == D64_SHOT_SMART_MINE || kind == D64_SHOT_MERCURY || kind == D64_SHOT_SHAKER_SUB) {
        spawn_fx_ex(pos, seg, 14u, (uint8_t)(splash >= 30u ? 14u : 10u), D64_SPR_EXP_BIG, 0u);
    } else if (wp_id == 1u) {
        spawn_fx_ex(pos, seg, 8u, 3u, D64_SPR_SPARK_2, D64_FX_TRANSLUCENT);
    } else if (wp_id == 2u || wp_id == 10u || wp_id == 20u || wp_id == 23u ||
               kind == D64_SHOT_SPREAD) {
        spawn_fx_ex(pos, seg, 8u, 3u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
    } else if (wp_id == 3u || wp_id == 25u || wp_id == 13u || wp_id == 26u ||
               wp_id == 19u || wp_id == 29u || kind == D64_SHOT_PLASMA ||
               kind == D64_SHOT_SMART_PLASMA) {
        spawn_fx_ex(pos, seg, 8u, 4u, D64_SPR_SPARK_4, D64_FX_TRANSLUCENT);
    } else {
        spawn_fx_ex(pos, seg, 8u, 3u, D64_SPR_SPARK_1, D64_FX_TRANSLUCENT);
    }
}

static void mark_seg_bit(uint16_t seg)
{
    if (seg < D64_MAX_SEGS)
        gs->visited_segs[seg >> 3] |= (uint8_t)(1u << (seg & 7u));
}

static void mark_seg_neighborhood(const d64_level_view_t *lvl, uint16_t seg)
{
    uint16_t i, j;
    const d64_seg_t *s;
    if (!lvl || !lvl->loaded || seg >= lvl->hdr->nsegs)
        return;
    mark_seg_bit(seg);
    s = &lvl->segs[seg];
    for (i = 0u; i < s->portal_count; ++i) {
        const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
        const d64_seg_t *ns;
        if (pt->neighbor_seg >= lvl->hdr->nsegs || d64_door_blocks(gs, pt->door_idx))
            continue;
        mark_seg_bit(pt->neighbor_seg);
        ns = &lvl->segs[pt->neighbor_seg];
        for (j = 0u; j < ns->portal_count; ++j) {
            const d64_portal_t *pt2 = &lvl->portals[ns->portal_first + j];
            if (pt2->neighbor_seg < lvl->hdr->nsegs && !d64_door_blocks(gs, pt2->door_idx))
                mark_seg_bit(pt2->neighbor_seg);
        }
    }
}

static uint8_t classify_item_kind(uint8_t ent_type, uint8_t id)
{
    if (ent_type == D64_ENT_HOSTAGE)
        return 3u; /* hostage */
    if (id == 4u || id == 5u || id == 6u)
        return 2u; /* blue/gold/red key */
    if (id == 1u)
        return 0u; /* energy */
    if (id == 2u)
        return 1u; /* shield */
    if (id == 3u || (id >= 12u && id <= 16u) || (id >= 28u && id <= 32u))
        return 4u; /* primary weapon / laser / quad / D2 primary */
    if (id == 10u || id == 11u || (id >= 17u && id <= 21u) || (id >= 38u && id <= 45u))
        return 5u; /* secondary missiles / prox bombs / D2 secondary */
    return 6u;     /* extra life / vulcan ammo / cloak / invuln / D2 equipment */
}

/* Bounded BFS over open portals to propagate noise / hit awareness to robots. */
static void alert_robots_by_hops(const d64_level_view_t *lvl, uint16_t origin_seg,
                                 d64_vec3 origin_pos, uint8_t max_hops, int32_t max_dist_i,
                                 uint8_t min_awareness, uint16_t last_seen_seg)
{
    static const uint8_t k_alert_hops[5] = { 1u, 1u, 2u, 3u, 3u };
    static const int32_t k_alert_dist[5] = { 45, 60, 75, 90, 90 };
    uint16_t q_seg[32];
    uint8_t  q_dep[32];
    unsigned head = 0u, tail = 0u;
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    int64_t max_d2;
    uint16_t r_idx;

    if (!lvl || !lvl->loaded || origin_seg >= lvl->hdr->nsegs)
        return;

    if (max_hops > k_alert_hops[diff])
        max_hops = k_alert_hops[diff];
    if (max_dist_i <= 0 || max_dist_i > k_alert_dist[diff])
        max_dist_i = k_alert_dist[diff];
    max_d2 = (int64_t)max_dist_i * (int64_t)max_dist_i;

    q_seg[tail] = origin_seg;
    q_dep[tail] = 0u;
    tail++;

    while (head < tail) {
        uint16_t cur = q_seg[head];
        uint8_t dep = q_dep[head];
        head++;
        if (dep >= max_hops)
            continue;
        const d64_seg_t *s = &lvl->segs[cur];
        uint16_t i;
        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            unsigned k;
            int seen = 0;
            if (pt->neighbor_seg >= lvl->hdr->nsegs || d64_door_blocks(gs, pt->door_idx))
                continue;
            for (k = 0u; k < tail; ++k) {
                if (q_seg[k] == pt->neighbor_seg) { seen = 1; break; }
            }
            if (!seen && tail < 32u) {
                q_seg[tail] = pt->neighbor_seg;
                q_dep[tail] = (uint8_t)(dep + 1u);
                tail++;
            }
        }
    }

    for (r_idx = 0u; r_idx < gs->nrobots; ++r_idx) {
        d64_robot_t *r = &gs->robots[r_idx];
        unsigned k;
        int in_range = 0;
        if (!r->active || r->ent_type == D64_ENT_REACTOR)
            continue;
        for (k = 0u; k < tail; ++k) {
            if (q_seg[k] == r->seg) { in_range = 1; break; }
        }
        if (!in_range)
            continue;
        if (max_dist_i > 0) {
            int32_t dx = D64_F2I(r->pos.x - origin_pos.x);
            int32_t dy = D64_F2I(r->pos.y - origin_pos.y);
            int32_t dz = D64_F2I(r->pos.z - origin_pos.z);
            if ((int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz > max_d2)
                continue;
        }
        if (r->awareness < min_awareness)
            r->awareness = min_awareness;
        if (r->aware_decay < 300u)
            r->aware_decay = 300u;
        if (last_seen_seg < lvl->hdr->nsegs)
            r->last_seen_seg = last_seen_seg;
    }
}

/* Bounded BFS (max 24 visited segs) returning immediate open neighbor toward goal_seg. */
static uint16_t bfs_next_seg(const d64_level_view_t *lvl, uint16_t start_seg, uint16_t goal_seg)
{
    uint16_t q_seg[24];
    uint16_t q_first[24];
    unsigned head = 0u, tail = 0u, k;
    uint16_t best_first = start_seg;
    int64_t best_d2 = INT64_MAX;

    if (!lvl || !lvl->loaded || start_seg >= lvl->hdr->nsegs || goal_seg >= lvl->hdr->nsegs)
        return start_seg;
    if (start_seg == goal_seg)
        return goal_seg;

    q_seg[0]   = start_seg;
    q_first[0] = start_seg;
    tail = 1u;

    while (head < tail) {
        uint16_t cur = q_seg[head];
        uint16_t fhop = q_first[head];
        const d64_seg_t *s = &lvl->segs[cur];
        uint16_t i;
        head++;
        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            uint16_t nseg = pt->neighbor_seg;
            uint16_t nhop;
            int seen = 0;
            if (nseg >= lvl->hdr->nsegs || d64_door_blocks(gs, pt->door_idx))
                continue;
            nhop = (cur == start_seg) ? nseg : fhop;
            if (nseg == goal_seg)
                return nhop;
            for (k = 0u; k < tail; ++k) {
                if (q_seg[k] == nseg) { seen = 1; break; }
            }
            if (!seen && tail < 24u) {
                q_seg[tail]   = nseg;
                q_first[tail] = nhop;
                tail++;
            }
        }
    }

    /* Goal beyond 24-seg horizon: pick visited seg closest to goal_seg center. */
    for (k = 1u; k < tail; ++k) {
        int32_t dx = lvl->segs[q_seg[k]].sphere_center[0] - lvl->segs[goal_seg].sphere_center[0];
        int32_t dy = lvl->segs[q_seg[k]].sphere_center[1] - lvl->segs[goal_seg].sphere_center[1];
        int32_t dz = lvl->segs[q_seg[k]].sphere_center[2] - lvl->segs[goal_seg].sphere_center[2];
        int64_t d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_first = q_first[k];
        }
    }
    return best_first;
}

/* Bounded BFS for Level 7 Boss teleportation to an open segment 2..6 portal hops away. */
static uint16_t bfs_find_teleport_seg(const d64_level_view_t *lvl, uint16_t boss_seg, uint32_t seed)
{
    uint16_t q_seg[48];
    uint8_t  q_dep[48];
    uint16_t cands[48];
    uint16_t fallback[48];
    unsigned head = 0u, tail = 0u, ncand = 0u, nfb = 0u, k;

    if (!lvl || !lvl->loaded || boss_seg >= lvl->hdr->nsegs)
        return boss_seg;

    q_seg[0] = boss_seg;
    q_dep[0] = 0u;
    tail = 1u;

    while (head < tail) {
        uint16_t cur = q_seg[head];
        uint8_t dep = q_dep[head];
        head++;
        if (dep >= 6u)
            continue;
        const d64_seg_t *s = &lvl->segs[cur];
        uint16_t i;
        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            uint16_t nseg = pt->neighbor_seg;
            int seen = 0;
            if (nseg >= lvl->hdr->nsegs || d64_door_blocks(gs, pt->door_idx))
                continue;
            for (k = 0u; k < tail; ++k) {
                if (q_seg[k] == nseg) { seen = 1; break; }
            }
            if (!seen && tail < 48u) {
                uint8_t ndep = (uint8_t)(dep + 1u);
                q_seg[tail] = nseg;
                q_dep[tail] = ndep;
                tail++;
                if (ndep >= 2u && ndep <= 6u)
                    cands[ncand++] = nseg;
                else if (ndep == 1u)
                    fallback[nfb++] = nseg;
            }
        }
    }

    if (ncand > 0u)
        return cands[seed % ncand];
    if (nfb > 0u)
        return fallback[seed % nfb];
    return boss_seg;
}

static void init_robot_from_def(d64_robot_t *r, uint8_t ent_type, uint8_t type_id,
                                uint16_t ent_flags, uint8_t c_type, uint8_t c_id, uint8_t c_count,
                                uint16_t seg, d64_vec3 pos, d64_vec3 fwd, d64_vec3 up, uint16_t idx)
{
    static const uint16_t k_diff_hp_pct[5]   = { 75u, 90u, 100u, 115u, 130u };
    static const int16_t  k_boss_hp[5]       = { 1200, 1500, 2000, 2400, 2800 };
    static const uint16_t k_d2_boss_hp[6]    = { 2750u, 3250u, 3750u, 3250u, 4750u, 5500u };
    static const uint8_t  k_d2_boss_scale[5] = { 50u, 75u, 100u, 125u, 150u };
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    d64_mat3 rm;

    memset(r, 0, sizeof(*r));
    if (up.x == 0 && up.y == 0 && up.z == 0)
        up = (d64_vec3){ 0, D64_FIX_ONE, 0 };
    d64_mat3_from_fwd_up(&rm, fwd, up);
    r->active        = 1u;
    r->type          = type_id;
    r->ent_type      = ent_type;
    r->seg           = seg;
    r->pos           = pos;
    r->fwd           = rm.f;
    r->up            = rm.u;
    r->ai_state      = D64_AI_STILL;
    r->awareness     = 0u;
    r->aware_decay   = 0u;
    r->last_seen_seg = 0xffffu;
    r->path_seg      = 0xffffu;
    r->evade_dir     = (idx & 1u) ? 1 : -1;
    r->evade_timer   = (uint8_t)(30u + (idx & 15u));
    r->anim_state    = D64_AS_REST;
    r->anim_prev     = D64_AS_REST;
    r->anim_t        = 255u;
    r->anim_hold     = 0u;

    if (ent_type == D64_ENT_REACTOR) {
        r->hp          = (int16_t)(180 + gs->difficulty * 40);
        r->score_value = 5000u;
        r->radius      = 16u;
        gs->has_reactor = 1u;
    } else {
        const d64_rob_def_t *def = (rb && rb->loaded && rb->hdr && type_id < rb->hdr->count)
                                       ? &rb->defs[type_id]
                                       : NULL;
        if (def) {
            int32_t scaled_hp = ((int32_t)def->hp * (int32_t)k_diff_hp_pct[diff]) / 100;
            if (scaled_hp < 15) scaled_hp = 15;
            if (scaled_hp > 30000) scaled_hp = 30000;
            r->d2_flags       = def->d2_flags;
            r->boss_flag      = def->boss_flag;
            r->energy_blobs   = def->energy_blobs;
            r->badass         = def->badass;
            r->is_boss        = (((ent_flags & D64_ENT_FLAG_BOSS) || def->boss_flag != 0u) &&
                                 !(def->d2_flags & D64_ROB_D2_COMPANION)) ? 1u : 0u;
            if (def->boss_flag >= 21u && def->boss_flag <= 26u) {
                uint8_t bidx = (uint8_t)(def->boss_flag - 21u);
                int32_t bhp = ((int32_t)k_d2_boss_hp[bidx] * (int32_t)k_d2_boss_scale[diff]) / 100;
                if (bhp > 30000) bhp = 30000;
                r->hp = (int16_t)bhp;
            } else {
                r->hp = (def->boss_flag == 1u) ? k_boss_hp[diff] : (int16_t)scaled_hp;
            }
            r->score_value    = def->score ? def->score : (r->is_boss ? 5000u : 500u);
            r->radius         = def->radius >= 3u ? def->radius : (r->is_boss ? 24u : 8u);
            r->cloak_type     = r->is_boss ? 0u : def->cloak_type;
            r->attack_type    = def->attack_type;
            r->contains_type  = def->contains_type;
            r->contains_id    = def->contains_id;
            r->contains_count = def->contains_count;
            r->contains_prob  = def->contains_prob;
        } else {
            r->is_boss     = (ent_flags & D64_ENT_FLAG_BOSS) ? 1u : 0u;
            r->hp          = r->is_boss
                                 ? k_boss_hp[diff]
                                 : (int16_t)(28 + (type_id & 3) * 14 + gs->difficulty * 6);
            r->score_value = r->is_boss ? 5000u : 500u;
            r->radius      = r->is_boss ? 24u : 10u;
        }
        r->still_guard = ((ent_flags & D64_ENT_FLAG_STILL) != 0u && !r->is_boss &&
                          !(r->d2_flags & D64_ROB_D2_COMPANION)) ? 1u : 0u;
        if (ent_flags & D64_ENT_FLAG_HAS_CONTAINS) {
            r->contains_type     = c_type;
            r->contains_id       = c_id;
            r->contains_count    = c_count;
            r->contains_prob     = 16u;
            r->explicit_contains = 1u;
        }
        if (r->is_boss) {
            gs->has_boss       = 1u;
            r->cloak_type      = 0u; /* Starts visible for 180 ticks */
            r->boss_cloak_timer = (r->boss_flag >= 21u) ? 300u : 180u;
            r->boss_gate_cd    = 240u;
            r->boss_tp_cd      = 0u;
            r->boss_hit_accum  = 0u;
        }
        r->guide_goal_seg = 0xffffu;
        if (!(r->d2_flags & D64_ROB_D2_COMPANION))
            gs->robots_total++;
    }
    r->max_hp  = r->hp;
    r->fire_cd = (uint16_t)(30 + (idx * 11) % 45);
}

static uint32_t prng_next(uint32_t *state)
{
    *state = (*state) * 1664525u + 1013904223u;
    return *state;
}

static d64_vec3 rand_unit_dir(uint32_t *seed)
{
    int32_t rx = (int32_t)((prng_next(seed) >> 16) & 255u) - 128;
    int32_t ry = (int32_t)((prng_next(seed) >> 16) & 255u) - 128;
    int32_t rz = (int32_t)((prng_next(seed) >> 16) & 255u) - 128;
    if (rx == 0 && ry == 0 && rz == 0)
        ry = 64;
    return d64_vec3_norm((d64_vec3){ rx << 9, ry << 9, rz << 9 });
}

static void spawn_robot_debris(const d64_robot_t *r, uint32_t seed)
{
    const d64_mesh_bank_t *mb = d64_res_meshes();
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    const d64_manifest_hdr_t *mf = d64_res_manifest();
    uint8_t mesh_id = 0u;
    uint8_t n_submodels = 1u;
    uint8_t count, k;

    if (r->ent_type == D64_ENT_REACTOR) {
        mesh_id = (uint8_t)D64_MESH_REACTOR;
        if (mf && (mf->flags & D64_GAME_FLAG_D2) && r->type < 8u && mf->reactor_meshes[r->type] > 0u)
            mesh_id = mf->reactor_meshes[r->type];
    } else if (rb && rb->loaded && rb->hdr && r->type < rb->hdr->count) {
        mesh_id = rb->defs[r->type].mesh_id;
    } else if (r->type < D64_ROB_COUNT) {
        mesh_id = r->type;
    }
    if (mb && mb->loaded && mb->hdr && mesh_id >= mb->hdr->count)
        mesh_id = 0u;

    if (mb && mb->loaded && mb->hdr && mesh_id < mb->hdr->count &&
        mb->entries[mesh_id].n_submodels > 0u) {
        n_submodels = mb->entries[mesh_id].n_submodels;
    }
    count = (n_submodels > 1u) ? (n_submodels > 6u ? 6u : n_submodels) : 3u;

    for (k = 0u; k < count; ++k) {
        unsigned i, pick = 0u;
        uint8_t min_ttl = 255u;
        d64_debris_t *d;
        d64_vec3 dir;
        int32_t spd_u, rvx, rvy, rvz;
        uint8_t life;

        for (i = 0u; i < D64_MAX_DEBRIS; ++i) {
            if (!gs->debris[i].active) {
                pick = i;
                break;
            }
            if (gs->debris[i].ttl < min_ttl) {
                min_ttl = gs->debris[i].ttl;
                pick = i;
            }
        }

        d = &gs->debris[pick];
        dir = rand_unit_dir(&seed);
        spd_u = 12 + (int32_t)((prng_next(&seed) >> 16) % 27u); /* 12..38 u/s */

        d->pos = r->pos;
        if (n_submodels <= 1u) {
            d->pos.x += d64_fix_mul(dir.x, D64_I2F(2));
            d->pos.y += d64_fix_mul(dir.y, D64_I2F(2));
            d->pos.z += d64_fix_mul(dir.z, D64_I2F(2));
        }

        d->vel.x = r->vel.x + d64_fix_mul(dir.x, D64_I2F(spd_u));
        d->vel.y = r->vel.y + d64_fix_mul(dir.y, D64_I2F(spd_u));
        d->vel.z = r->vel.z + d64_fix_mul(dir.z, D64_I2F(spd_u));

        rvx = 300 + (int32_t)((prng_next(&seed) >> 16) % 601u);
        if (seed & (1u << 15)) rvx = -rvx;
        rvy = 300 + (int32_t)((prng_next(&seed) >> 16) % 601u);
        if (seed & (1u << 15)) rvy = -rvy;
        rvz = 300 + (int32_t)((prng_next(&seed) >> 16) % 601u);
        if (seed & (1u << 15)) rvz = -rvz;
        d->rotvel = (d64_vec3){ rvx, rvy, rvz };

        if (r->fwd.x == 0 && r->fwd.y == 0 && r->fwd.z == 0)
            d64_mat3_identity(&d->orient);
        else
            d64_mat3_from_fwd_up(&d->orient, r->fwd, r->up);

        life = (uint8_t)(45u + ((prng_next(&seed) >> 16) % 30u));
        d->seg      = r->seg;
        d->mesh_id  = mesh_id;
        d->submodel = (n_submodels > 1u) ? k : 0u;
        d->active   = 1u;
        d->ttl      = life;
        d->max_ttl  = life;
        d->pad      = 0u;
    }
}

static void spawn_dropped_powerup(uint16_t seg, d64_vec3 pos, d64_vec3 parent_vel,
                                  uint8_t id, uint32_t seed)
{
    uint16_t k;
    for (k = 0u; k < D64_MAX_ITEMS; ++k) {
        if (!gs->items[k].active) {
            d64_item_t *it = &gs->items[k];
            d64_vec3 dir = rand_unit_dir(&seed);
            int32_t spd_u = 12 + (int32_t)((prng_next(&seed) >> 16) % 21u); /* 12..32 u/s */
            it->active   = 1u;
            it->seg      = seg;
            it->ent_type = D64_ENT_POWERUP;
            it->id       = id;
            it->kind     = classify_item_kind(D64_ENT_POWERUP, id);
            it->pos      = pos;
            it->vel.x    = parent_vel.x + d64_fix_mul(dir.x, D64_I2F(spd_u));
            it->vel.y    = parent_vel.y + d64_fix_mul(dir.y, D64_I2F(spd_u));
            it->vel.z    = parent_vel.z + d64_fix_mul(dir.z, D64_I2F(spd_u));
            if (k >= gs->nitems)
                gs->nitems = (uint16_t)(k + 1u);
            return;
        }
    }
}

void d64_game_start_match(const d64_level_view_t *lvl, const d64_match_t *match)
{
    static const uint8_t k_mc_types[6] = { 3u, 4u, 1u, 0u, 5u, 11u };
    unsigned p;
    uint16_t i;
    int spawn_bots;

    if (!gs)
        d64_game_init();
    memset(gs, 0, sizeof(*gs));
    gs->opts = g_d64_opts;
    if (match) {
        gs->match = *match;
    } else {
        gs->match.mode = D64_MODE_SOLO;
        gs->match.players = 1u;
        gs->match.local_players = 1u;
        gs->match.difficulty = 1u;
    }
    if (gs->match.players < 1u)
        gs->match.players = 1u;
    if (gs->match.players > D64_MAX_PLAYERS)
        gs->match.players = D64_MAX_PLAYERS;
    gs->player_count = gs->match.players;
    gs->difficulty   = gs->match.difficulty;
    gs->demo_mode    = (gs->match.flags & D64_MATCH_DEMO) ? 1u : 0u;
    if (!lvl || !lvl->loaded)
        return;

    gs->level_index = lvl->level_index;
    for (p = 0u; p < gs->player_count; ++p) {
        gs->players[p].team = (uint8_t)(p & 1u);
        place_player_spawn(lvl, p, 0);
    }

    spawn_bots = (gs->match.mode == D64_MODE_SOLO || gs->match.mode == D64_MODE_COOP ||
                  (gs->match.flags & D64_MATCH_ROBOTS));
    gs->nrobots = spawn_bots ? (lvl->hdr->nrobots > D64_MAX_ROBOTS ? D64_MAX_ROBOTS : lvl->hdr->nrobots) : 0u;
    for (i = 0u; i < gs->nrobots; ++i) {
        const d64_entity_spawn_t *e = &lvl->robots[i];
        d64_vec3 pos = { e->pos[0], e->pos[1], e->pos[2] };
        d64_vec3 fwd = {
            (d64_fix)e->fwd[0] << 2, (d64_fix)e->fwd[1] << 2, (d64_fix)e->fwd[2] << 2
        };
        d64_vec3 up = {
            (d64_fix)e->up[0] << 2, (d64_fix)e->up[1] << 2, (d64_fix)e->up[2] << 2
        };
        if (up.x == 0 && up.y == 0 && up.z == 0)
            up = (d64_vec3){ 0, D64_FIX_ONE, 0 };
        init_robot_from_def(&gs->robots[i], e->type, e->id, e->flags,
                            e->contains_type, e->contains_id, e->contains_count,
                            e->segnum, pos, fwd, up, i);
    }

    gs->nitems = lvl->hdr->nitems > D64_MAX_ITEMS ? D64_MAX_ITEMS : lvl->hdr->nitems;
    for (i = 0u; i < gs->nitems; ++i) {
        const d64_entity_spawn_t *e = &lvl->items[i];
        d64_item_t *it = &gs->items[i];
        it->active   = 1u;
        it->seg      = e->segnum;
        it->ent_type = e->type;
        it->id       = e->id;
        it->kind     = classify_item_kind(e->type, e->id);
        it->pos      = (d64_vec3){ e->pos[0], e->pos[1], e->pos[2] };
        it->vel      = (d64_vec3){ 0, 0, 0 };
        if (e->type == D64_ENT_HOSTAGE)
            gs->hostages_total++;
    }

    gs->ndoors = lvl->hdr->ndoors > D64_MAX_DOORS ? D64_MAX_DOORS : lvl->hdr->ndoors;
    for (i = 0u; i < gs->ndoors; ++i) {
        const d64_door_spawn_t *e = &lvl->doors[i];
        d64_door_t *d = &gs->doors[i];
        int k;
        d->seg0        = e->seg0;
        d->seg1        = e->seg1;
        d->side0       = e->side0;
        d->side1       = e->side1;
        d->wall_type   = e->wall_type ? e->wall_type : D64_WALL_DOOR;
        d->key_flags   = e->key_flags;
        d->state       = e->initial_open ? 2u : 0u;
        d->open_frac   = e->initial_open ? 30u : 0u;
        d->close_timer = 0u;
        d->trig_kind   = e->trig_kind;
        d->trig_fired  = 0u;
        d->hp          = e->hp;
        d->trig_mask   = e->trig_mask;
        d->unlock_mask = e->unlock_mask;
        d->material_id = e->material_id;
        d->part_idx    = e->part_idx;
        for (k = 0; k < 3; ++k) {
            d->center[k]       = e->center[k];
            d->half_extents[k] = e->half_extents[k];
        }
        for (k = 0; k < 4; ++k) {
            d->verts[k][0] = e->verts[k][0];
            d->verts[k][1] = e->verts[k][1];
            d->verts[k][2] = e->verts[k][2];
            d->uv[k][0]    = e->uv[k][0];
            d->uv[k][1]    = e->uv[k][1];
        }
        for (k = 0; k < (int)D64_DOOR_MAX_FRAMES; ++k)
            d->anim_mats[k] = e->anim_mats[k];
        d->anim_count = e->anim_count ? e->anim_count : 1u;
        d->d2_flags   = e->d2_flags;
        if (d->anim_count == 1u && d->anim_mats[0] == 0u)
            d->anim_mats[0] = e->material_id;
        update_door_see_through(lvl, d);
    }

    /* Populate robot materialization centers (Matcens) from cooked DLVL matcens[] (or seg flags). */
    gs->nmatcens = 0u;
    if (lvl->hdr->nmatcens > 0u && lvl->matcens) {
        uint16_t nmc = lvl->hdr->nmatcens > D64_MAX_MATCENS ? D64_MAX_MATCENS : lvl->hdr->nmatcens;
        for (i = 0u; i < nmc; ++i) {
            d64_matcen_t *mc = &gs->matcens[gs->nmatcens++];
            mc->robot_flags    = lvl->matcens[i].robot_flags;
            mc->robot_flags_hi = lvl->matcens[i].robot_flags_hi;
            mc->seg            = lvl->matcens[i].segnum;
            mc->timer          = 0u;
            mc->cooldown       = 0u;
            mc->active         = 0u;
            mc->remaining      = 0u;
            mc->robot_type     = k_mc_types[(gs->level_index + i) % 6u];
        }
    } else {
        for (i = 0u; i < lvl->hdr->nsegs && gs->nmatcens < D64_MAX_MATCENS; ++i) {
            if (lvl->segs[i].flags & D64_SEG_FLAG_MATCEN) {
                d64_matcen_t *mc = &gs->matcens[gs->nmatcens++];
                uint8_t rt = k_mc_types[(gs->level_index + gs->nmatcens) % 6u];
                mc->robot_flags    = 1u << rt;
                mc->robot_flags_hi = 0u;
                mc->seg            = i;
                mc->timer          = 0u;
                mc->cooldown       = 0u;
                mc->active         = 0u;
                mc->remaining      = 0u;
                mc->robot_type     = rt;
            }
        }
    }

    /* Mark initial player spawn segments visited for automap. */
    for (p = 0u; p < gs->player_count; ++p)
        mark_seg_neighborhood(lvl, gs->players[p].seg);
}

void d64_game_start(const d64_level_view_t *lvl, uint8_t difficulty, uint8_t players, uint8_t demo)
{
    d64_match_t m;
    memset(&m, 0, sizeof(m));
    m.mode          = (players >= 2u) ? D64_MODE_COOP : D64_MODE_SOLO;
    m.players       = (players >= 2u) ? players : 1u;
    m.local_players = m.players;
    m.difficulty    = difficulty;
    m.flags         = demo ? D64_MATCH_DEMO : 0u;
    d64_game_start_match(lvl, &m);
}

static d64_fix damp_rot_axis(d64_fix v)
{
    if (v > 0)
        v -= (v * 9 + 63) >> 6;
    else if (v < 0)
        v += (((-v) * 9) + 63) >> 6;
    if (v > SHIP_ROT_MAX)  v = SHIP_ROT_MAX;
    if (v < -SHIP_ROT_MAX) v = -SHIP_ROT_MAX;
    return v;
}

/* Exact 2x 60 Hz physics half-steps per 30 Hz tick (docs/specs/flight-physics.md). */
static void step_ship_motion(const d64_level_view_t *lvl, d64_ship_t *sh,
                             int32_t pitch_in, int32_t yaw_in, int32_t roll_in,
                             int32_t thrust_in, int32_t strafe_x_in, int32_t strafe_y_in,
                             uint32_t tick, uint32_t *wall_hits_out, int *hit_lava_out,
                             d64_cross_log_t *cross_out)
{
    int sub;
    int ab = sh->ab_active ? 1 : 0;
    d64_fix tf = (d64_fix)(((int64_t)thrust_in * D64_FIX_ONE) / 127);
    d64_fix sx = (d64_fix)(((int64_t)strafe_x_in * D64_FIX_ONE) / 127);
    d64_fix sy = (d64_fix)(((int64_t)strafe_y_in * D64_FIX_ONE) / 127);
    d64_fix accel_sub = ab ? (SHIP_ACCEL_SUB_FIX * 2) : SHIP_ACCEL_SUB_FIX;
    d64_fix max_spd   = ab ? (SHIP_MAX_SPEED_FIX * 2) : SHIP_MAX_SPEED_FIX;

    if (ab && tf < D64_FIX_ONE)
        tf = D64_FIX_ONE;

    if (hit_lava_out)
        *hit_lava_out = 0;

    for (sub = 0; sub < 2; ++sub) {
        d64_vec3 force, rem;
        d64_fix flen, spd;
        int iter;

        /* 1. Rotational inertia (60 Hz sub-step) */
        sh->rotvel.x += (pitch_in * SHIP_ROT_ACCEL) / 127;
        sh->rotvel.y += (yaw_in * SHIP_ROT_ACCEL) / 127;
        sh->rotvel.z += (roll_in * SHIP_ROT_ACCEL) / 127;
        sh->rotvel.x = damp_rot_axis(sh->rotvel.x);
        sh->rotvel.y = damp_rot_axis(sh->rotvel.y);
        sh->rotvel.z = damp_rot_axis(sh->rotvel.z);
        if (sh->rotvel.x || sh->rotvel.y || sh->rotvel.z)
            d64_mat3_rotate_local(&sh->orient, sh->rotvel.x, sh->rotvel.y, sh->rotvel.z);

        /* 2. Linear inertia (60 Hz sub-step, normalized diagonal <= 1.35x) */
        force.x = d64_fix_mul(sh->orient.f.x, tf) + d64_fix_mul(sh->orient.r.x, sx) + d64_fix_mul(sh->orient.u.x, sy);
        force.y = d64_fix_mul(sh->orient.f.y, tf) + d64_fix_mul(sh->orient.r.y, sx) + d64_fix_mul(sh->orient.u.y, sy);
        force.z = d64_fix_mul(sh->orient.f.z, tf) + d64_fix_mul(sh->orient.r.z, sx) + d64_fix_mul(sh->orient.u.z, sy);
        flen = d64_vec3_len(force);
        if (flen > SHIP_DIAG_MAX_Q16) {
            d64_fix fsc = d64_fix_div(SHIP_DIAG_MAX_Q16, flen);
            force.x = d64_fix_mul(force.x, fsc);
            force.y = d64_fix_mul(force.y, fsc);
            force.z = d64_fix_mul(force.z, fsc);
        }

        sh->vel.x += d64_fix_mul(force.x, accel_sub);
        sh->vel.y += d64_fix_mul(force.y, accel_sub);
        sh->vel.z += d64_fix_mul(force.z, accel_sub);

        sh->vel.x -= d64_fix_mul(sh->vel.x, SHIP_DRAG_Q16);
        sh->vel.y -= d64_fix_mul(sh->vel.y, SHIP_DRAG_Q16);
        sh->vel.z -= d64_fix_mul(sh->vel.z, SHIP_DRAG_Q16);

        spd = d64_vec3_len(sh->vel);
        if (spd > max_spd) {
            d64_fix sc = d64_fix_div(max_spd, spd);
            sh->vel.x = d64_fix_mul(sh->vel.x, sc);
            sh->vel.y = d64_fix_mul(sh->vel.y, sc);
            sh->vel.z = d64_fix_mul(sh->vel.z, sc);
        } else if (spd < SHIP_WIGGLE_SPD_FIX && !ab && thrust_in == 0 && strafe_x_in == 0 && strafe_y_in == 0) {
            d64_fix wig = d64_fix_mul(d64_sin((int32_t)(tick * 1800u + (uint32_t)sub * 900u)), SHIP_WIGGLE_AMP_Q16);
            sh->vel.x += d64_fix_mul(sh->orient.u.x, wig);
            sh->vel.y += d64_fix_mul(sh->orient.u.y, wig);
            sh->vel.z += d64_fix_mul(sh->orient.u.z, wig);
        }

        /* 3. Multi-iteration swept sphere-segment collision (up to 3 slide iterations) */
        rem.x = sh->vel.x / 60;
        rem.y = sh->vel.y / 60;
        rem.z = sh->vel.z / 60;
        for (iter = 0; iter < 3; ++iter) {
            d64_vec3 prev = sh->pos;
            uint16_t prev_seg = sh->seg;
            int hit;
            sh->pos.x += rem.x;
            sh->pos.y += rem.y;
            sh->pos.z += rem.z;
            hit = collide_sphere_segment(lvl, prev_seg, prev, &sh->pos, &sh->vel,
                                         SHIP_RADIUS_FIX, 9, wall_hits_out, hit_lava_out);
            sh->seg = track_segment_log(lvl, sh->seg, sh->pos, cross_out);
            if (sh->seg != prev_seg) {
                hit |= collide_sphere_segment(lvl, sh->seg, prev, &sh->pos, &sh->vel,
                                              SHIP_RADIUS_FIX, 9, wall_hits_out, hit_lava_out);
                sh->seg = track_segment_log(lvl, sh->seg, sh->pos, cross_out);
            }
            if (!hit)
                break;
            rem.x = rem.y = rem.z = 0;
        }
    }
}

void d64_game_predict_player(const d64_level_view_t *lvl, d64_ship_t *ship, const d64_input_t *in)
{
    uint32_t tick = gs ? gs->tick : 0u;
    if (!ship || !ship->alive || !in)
        return;
    step_ship_motion(lvl, ship, in->pitch, in->yaw, in->roll,
                     in->thrust, in->strafe_x, in->strafe_y, tick, NULL, NULL, NULL);
}

static d64_vec3 seg_center_fix(const d64_level_view_t *lvl, uint16_t seg)
{
    if (!lvl || !lvl->loaded || seg >= lvl->hdr->nsegs)
        return (d64_vec3){ 0, 0, 0 };
    return (d64_vec3){
        D64_I2F(lvl->segs[seg].sphere_center[0]),
        D64_I2F(lvl->segs[seg].sphere_center[1]),
        D64_I2F(lvl->segs[seg].sphere_center[2])
    };
}

static uint8_t trace_exit_chain(const d64_level_view_t *lvl, uint16_t prev, uint16_t start,
                                uint16_t out_chain[32])
{
    uint8_t len = 0u;
    uint16_t cur = start;
    while (cur < lvl->hdr->nsegs && len < 32u) {
        const d64_seg_t *s = &lvl->segs[cur];
        uint16_t next = 0xffffu;
        uint16_t i;
        out_chain[len++] = cur;
        for (i = 0u; i < s->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            uint8_t k;
            int seen = 0;
            if (pt->neighbor_seg >= lvl->hdr->nsegs || pt->neighbor_seg == prev)
                continue;
            if (d64_door_blocks(gs, pt->door_idx))
                continue;
            for (k = 0u; k < len; ++k) {
                if (out_chain[k] == pt->neighbor_seg) { seen = 1; break; }
            }
            if (!seen) {
                next = pt->neighbor_seg;
                break;
            }
        }
        if (next == 0xffffu)
            break;
        prev = cur;
        cur = next;
    }
    return len;
}

static void exit_advance_along_chain(const d64_level_view_t *lvl,
                                     d64_vec3 *pos, uint16_t *seg, uint8_t *chain_idx,
                                     d64_vec3 *dir_out, d64_fix speed_fix)
{
    uint16_t target_seg;
    d64_vec3 wp, to_wp, dir;
    int32_t dx, dy, dz, d2;
    d64_fix step;

    if (*chain_idx >= gs->exit_chain_len)
        *chain_idx = (gs->exit_chain_len > 0u) ? (uint8_t)(gs->exit_chain_len - 1u) : 0u;
    target_seg = gs->exit_chain[*chain_idx];
    wp = seg_center_fix(lvl, target_seg);
    dx = D64_F2I(wp.x - pos->x);
    dy = D64_F2I(wp.y - pos->y);
    dz = D64_F2I(wp.z - pos->z);
    d2 = dx * dx + dy * dy + dz * dz;

    if (d2 < 12 * 12 && (uint8_t)(*chain_idx + 1u) < gs->exit_chain_len) {
        (*chain_idx)++;
        target_seg = gs->exit_chain[*chain_idx];
        wp = seg_center_fix(lvl, target_seg);
    }

    to_wp = (d64_vec3){ wp.x - pos->x, wp.y - pos->y, wp.z - pos->z };
    if (to_wp.x != 0 || to_wp.y != 0 || to_wp.z != 0)
        dir = d64_vec3_norm(to_wp);
    else if (dir_out)
        dir = *dir_out;
    else
        dir = (d64_vec3){ 0, 0, D64_FIX_ONE };

    step = speed_fix / (int32_t)D64_TICK_HZ;
    pos->x += d64_fix_mul(dir.x, step);
    pos->y += d64_fix_mul(dir.y, step);
    pos->z += d64_fix_mul(dir.z, step);

    if (lvl && lvl->loaded) {
        uint16_t ns = track_segment(lvl, *seg, *pos);
        *seg = (ns < lvl->hdr->nsegs) ? ns : target_seg;
    }
    if (dir_out)
        *dir_out = dir;
}

static void enter_exit_outside(const d64_level_view_t *lvl)
{
    d64_ship_t *sh = &gs->players[0];
    d64_vec3 ex_pt = sh->pos;
    d64_mat3 ex_rot = sh->orient;
    uint16_t ex_seg = sh->seg;

    if (lvl && lvl->loaded && lvl->hdr->exit_ext.valid) {
        const d64_exit_exterior_t *ext = &lvl->hdr->exit_ext;
        ex_pt = (d64_vec3){ ext->exit_point[0], ext->exit_point[1], ext->exit_point[2] };
        ex_rot.r = (d64_vec3){ ext->exit_orient[0], ext->exit_orient[1], ext->exit_orient[2] };
        ex_rot.u = (d64_vec3){ ext->exit_orient[3], ext->exit_orient[4], ext->exit_orient[5] };
        ex_rot.f = (d64_vec3){ ext->exit_orient[6], ext->exit_orient[7], ext->exit_orient[8] };
        d64_mat3_orthonormalize(&ex_rot);
        if (ext->exit_seg < lvl->hdr->nsegs)
            ex_seg = ext->exit_seg;
    }

    gs->exit_stage          = D64_EXIT_OUTSIDE;
    gs->exit_stage_ticks    = 0u;
    gs->exit_mine_destroyed = 0u;
    gs->exit_expl_active    = 0u;
    gs->exit_expl_ticks     = 0u;

    /* Position Pyro-GX emerging from the mine exit mouth along exit_orient.f. */
    sh->pos = (d64_vec3){
        ex_pt.x - d64_fix_mul(ex_rot.f.x, D64_I2F(5)),
        ex_pt.y - d64_fix_mul(ex_rot.f.y, D64_I2F(5)),
        ex_pt.z - d64_fix_mul(ex_rot.f.z, D64_I2F(5))
    };
    sh->orient = ex_rot;
    sh->seg    = ex_seg;

    /* Position exterior camera ahead of the exit mouth looking BACK at the mine & Pyro-GX. */
    gs->exit_cam_pos = (d64_vec3){
        ex_pt.x + d64_fix_mul(ex_rot.f.x, D64_I2F(22)) + d64_fix_mul(ex_rot.r.x, D64_I2F(4)),
        ex_pt.y + d64_fix_mul(ex_rot.f.y, D64_I2F(22)) + d64_fix_mul(ex_rot.r.y, D64_I2F(4)),
        ex_pt.z + d64_fix_mul(ex_rot.f.z, D64_I2F(22)) + d64_fix_mul(ex_rot.r.z, D64_I2F(4))
    };
    gs->exit_cam_orient.f = (d64_vec3){ -ex_rot.f.x, -ex_rot.f.y, -ex_rot.f.z };
    gs->exit_cam_orient.r = (d64_vec3){ -ex_rot.r.x, -ex_rot.r.y, -ex_rot.r.z };
    gs->exit_cam_orient.u = ex_rot.u;
    d64_mat3_orthonormalize(&gs->exit_cam_orient);
    gs->exit_cam_seg = ex_seg;
}

static void start_exit_sequence(const d64_level_view_t *lvl, const d64_door_t *dr, unsigned owner)
{
    d64_ship_t *sh = &gs->players[0];
    uint16_t want_exit_seg = 0xffffu;
    (void)owner;

    if (gs->exit_seq_active)
        return;
    if (!lvl || !lvl->loaded) {
        gs->level_complete = 1u;
        d64_game_notify("MINE EXITED! LEVEL COMPLETE!");
        return;
    }

    if (lvl->hdr->exit_ext.valid)
        want_exit_seg = lvl->hdr->exit_ext.exit_seg;

    if (dr->seg1 < lvl->hdr->nsegs) {
        uint16_t chain1[32], chain0[32];
        uint8_t len1 = trace_exit_chain(lvl, dr->seg0, dr->seg1, chain1);
        uint8_t len0 = trace_exit_chain(lvl, dr->seg1, dr->seg0, chain0);
        int hit1 = (want_exit_seg != 0xffffu && len1 > 0u && chain1[len1 - 1u] == want_exit_seg);
        int hit0 = (want_exit_seg != 0xffffu && len0 > 0u && chain0[len0 - 1u] == want_exit_seg);
        int use_chain0 = 0;
        if (hit0 && !hit1) {
            use_chain0 = 1;
        } else if (!hit1) {
            int end1_dead = (len1 > 0u && lvl->segs[chain1[len1 - 1u]].portal_count <= 1u);
            int end0_dead = (len0 > 0u && lvl->segs[chain0[len0 - 1u]].portal_count <= 1u);
            if ((end0_dead && !end1_dead && len0 >= 4u) || (len1 < 4u && len0 > len1))
                use_chain0 = 1;
        }
        if (use_chain0) {
            memcpy(gs->exit_chain, chain0, sizeof(chain0));
            gs->exit_chain_len = len0;
        } else {
            memcpy(gs->exit_chain, chain1, sizeof(chain1));
            gs->exit_chain_len = len1;
        }
    } else {
        gs->exit_chain_len = trace_exit_chain(lvl, 0xffffu, dr->seg0, gs->exit_chain);
    }

    if (gs->exit_chain_len == 0u) {
        gs->exit_chain[0] = sh->seg;
        gs->exit_chain_len = 1u;
    }

    gs->exit_seq_active     = 1u;
    gs->exit_stage          = D64_EXIT_FLYTHROUGH;
    gs->exit_seq_ticks      = 0u;
    gs->exit_stage_ticks    = 0u;
    gs->exit_chain_idx      = 0u;
    gs->exit_cam_chain_idx  = 0u;
    gs->exit_mine_destroyed = 0u;
    gs->exit_expl_active    = 0u;
    gs->exit_expl_ticks     = 0u;
    gs->exit_transition_idx = (uint8_t)(gs->exit_chain_len / 3u);
    if (gs->exit_chain_len >= 3u && gs->exit_transition_idx < 2u)
        gs->exit_transition_idx = 2u;
    if (gs->exit_transition_idx >= gs->exit_chain_len)
        gs->exit_transition_idx = (uint8_t)(gs->exit_chain_len - 1u);
    gs->shake_ticks         = 6u;

    sh->alive  = 1u;
    sh->vel    = (d64_vec3){ 0, 0, 0 };
    sh->rotvel = (d64_vec3){ 0, 0, 0 };
    sh->pos    = (d64_vec3){ D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2]) };
    sh->seg    = gs->exit_chain[0];
    {
        uint16_t aim_seg = gs->exit_chain[gs->exit_chain_len > 1u ? 1u : 0u];
        d64_vec3 wp0 = seg_center_fix(lvl, aim_seg);
        d64_vec3 fwd = { wp0.x - sh->pos.x, wp0.y - sh->pos.y, wp0.z - sh->pos.z };
        if (fwd.x != 0 || fwd.y != 0 || fwd.z != 0)
            d64_mat3_from_fwd(&sh->orient, fwd);
    }

    gs->exit_cam_seg    = sh->seg;
    gs->exit_cam_pos    = sh->pos;
    gs->exit_cam_orient = sh->orient;

    emit_sfx(D64_SFX_EXPLODE, 0u, sh->pos);
    d64_game_notify("EXIT SEQUENCE");
}

static void trigger_reactor_destruction(d64_vec3 pos, uint16_t seg, uint32_t owner)
{
    uint16_t d, r_i;
    if (gs->reactor_destroyed)
        return;
    gs->reactor_destroyed = 1u;
    gs->countdown_ticks = (uint32_t)(45u - (gs->difficulty > 4u ? 4u : gs->difficulty) * 4u) * D64_TICK_HZ;
    gs->shake_ticks = 45u;
    for (r_i = 0u; r_i < gs->nrobots; ++r_i)
        gs->robots[r_i].still_guard = 0u;
    /* 3 staggered explosions around destroyed reactor/boss core. */
    spawn_fx(pos, seg, 12u, 18u);
    spawn_fx((d64_vec3){ pos.x + D64_I2F(7), pos.y + D64_I2F(4), pos.z - D64_I2F(5) }, seg, 18u, 16u);
    spawn_fx((d64_vec3){ pos.x - D64_I2F(6), pos.y - D64_I2F(5), pos.z + D64_I2F(6) }, seg, 24u, 18u);
    for (d = 0u; d < gs->ndoors; ++d) {
        if ((gs->doors[d].key_flags & D64_DOOR_FLAG_REACTOR) ||
            gs->doors[d].trig_kind == D64_TRIG_EXIT ||
            gs->doors[d].trig_kind == D64_TRIG_SECRET_EXIT) {
            gs->doors[d].key_flags &= (uint8_t)~(D64_DOOR_FLAG_LOCKED | D64_DOOR_FLAG_AUTO);
            if (gs->doors[d].state != 2u) {
                gs->doors[d].state = 1u;
                gs->doors[d].open_frac = 0u;
                gs->doors[d].close_timer = 0u;
                gs->doors_opened++;
            }
        }
    }
    emit_sfx(D64_SFX_EXPLODE_BIG, owner, pos);
    emit_sfx(D64_SFX_ALARM, owner, pos);
    d64_game_notify("REACTOR DESTROYED! GET TO THE EXIT!");
}

static int door_obstructed(const d64_door_t *dr, int32_t radius_i)
{
    int32_t r2 = radius_i * radius_i;
    unsigned p;
    uint16_t i;
    for (p = 0u; p < gs->player_count; ++p) {
        int32_t dx, dy, dz;
        if (!gs->players[p].alive) continue;
        dx = D64_F2I(gs->players[p].pos.x) - dr->center[0];
        dy = D64_F2I(gs->players[p].pos.y) - dr->center[1];
        dz = D64_F2I(gs->players[p].pos.z) - dr->center[2];
        if (dx * dx + dy * dy + dz * dz < r2)
            return 1;
    }
    for (i = 0u; i < gs->nrobots; ++i) {
        int32_t dx, dy, dz;
        if (!gs->robots[i].active || gs->robots[i].ent_type == D64_ENT_REACTOR) continue;
        dx = D64_F2I(gs->robots[i].pos.x) - dr->center[0];
        dy = D64_F2I(gs->robots[i].pos.y) - dr->center[1];
        dz = D64_F2I(gs->robots[i].pos.z) - dr->center[2];
        if (dx * dx + dy * dy + dz * dz < r2)
            return 1;
    }
    return 0;
}

static int fire_level_trigger(const d64_level_view_t *lvl, uint16_t trig_idx,
                              uint32_t owner, d64_vec3 pos, int from_shot)
{
    const d64_trig_spawn_t *tr;
    uint16_t k;
    int no_msg, is_one_shot, fired = 0;
    (void)from_shot;

    if (!lvl || !lvl->loaded || !lvl->triggers ||
        trig_idx >= lvl->hdr->ntriggers || trig_idx >= D64_MAX_TRIGGERS)
        return 0;
    if (gs->trig_disabled[trig_idx])
        return 0;

    tr = &lvl->triggers[trig_idx];
    no_msg = (tr->flags & D64_TFLAG_NO_MESSAGE) != 0u;
    is_one_shot = (tr->flags & D64_TFLAG_ONE_SHOT) != 0u;

    switch (tr->action) {
    case D64_TACT_OPEN_DOOR: {
        int opened = 0;
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            d64_door_t *d;
            if (di >= gs->ndoors)
                continue;
            d = &gs->doors[di];
            d->key_flags &= (uint8_t)~(D64_DOOR_FLAG_LOCKED | D64_DOOR_FLAG_AUTO);
            if (d->wall_type == D64_WALL_BLASTABLE) {
                if (d->state != 2u) {
                    d64_vec3 dpos = { D64_I2F(d->center[0]), D64_I2F(d->center[1]), D64_I2F(d->center[2]) };
                    d->hp = 0;
                    d->state = 2u;
                    d->open_frac = 30u;
                    d->close_timer = 0u;
                    gs->doors_opened++;
                    spawn_fx(dpos, d->seg0, 12u, 12u);
                    emit_sfx(D64_SFX_EXPLODE, owner, dpos);
                    opened = 1;
                }
            } else if (d->wall_type == D64_WALL_CLOSED || d->wall_type == D64_WALL_CLOAKED) {
                d->wall_type = D64_WALL_OPEN;
                d->state = 2u;
                d->open_frac = 30u;
                d->close_timer = 0u;
                update_door_see_through(lvl, d);
                gs->doors_opened++;
                opened = 1;
            } else if (d->state == 0u || d->state == 3u) {
                if (d->state == 0u) {
                    d->open_frac = 0u;
                    gs->doors_opened++;
                }
                d->state = 1u;
                d->close_timer = 0u;
                opened = 1;
            }
        }
        if (opened) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("DOOR OPENED!");
            fired = 1;
        }
        break;
    }
    case D64_TACT_CLOSE_DOOR: {
        int closed = 0;
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            d64_door_t *d;
            if (di >= gs->ndoors)
                continue;
            d = &gs->doors[di];
            if (d->wall_type == D64_WALL_DOOR && (d->state == 1u || d->state == 2u) &&
                !door_obstructed(d, 16)) {
                d->state = 3u;
                d->close_timer = 0u;
                closed = 1;
            }
        }
        if (closed) {
            emit_sfx(D64_SFX_DOOR_CLOSE, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("DOOR CLOSED!");
            fired = 1;
        }
        break;
    }
    case D64_TACT_MATCEN: {
        static const uint8_t k_mc_wave[5] = { 2u, 3u, 3u, 4u, 5u };
        uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t mi = tr->targets[k];
            if (mi < gs->nmatcens) {
                d64_matcen_t *mc = &gs->matcens[mi];
                if (!mc->active && mc->cooldown == 0u) {
                    mc->active    = 1u;
                    mc->remaining = k_mc_wave[diff];
                    mc->timer     = 1u;
                    fired = 1;
                }
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_MATCEN, SHOT_OWNER_ROBOT, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("MATCEN ACTIVATED!");
        }
        break;
    }
    case D64_TACT_EXIT: {
        if (gs->reactor_destroyed || (!gs->has_reactor && !gs->has_boss)) {
            if (tr->src_door_idx < gs->ndoors) {
                start_exit_sequence(lvl, &gs->doors[tr->src_door_idx], owner);
            } else {
                d64_door_t tmp;
                memset(&tmp, 0, sizeof(tmp));
                tmp.seg0 = tr->src_seg;
                tmp.seg1 = 0xffffu;
                tmp.center[0] = tr->src_center[0];
                tmp.center[1] = tr->src_center[1];
                tmp.center[2] = tr->src_center[2];
                start_exit_sequence(lvl, &tmp, owner);
            }
            fired = 1;
        }
        break;
    }
    case D64_TACT_SECRET_EXIT: {
        int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
        if (is_d2 || gs->reactor_destroyed || (!gs->has_reactor && !gs->has_boss)) {
            gs->secret_exit_taken = 1u;
            gs->level_complete = 1u;
            emit_sfx(D64_SFX_POWERUP, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("SECRET LEVEL FOUND!");
            fired = 1;
        }
        break;
    }
    case D64_TACT_ILLUSION_OFF: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                d64_door_t *d = &gs->doors[di];
                d->wall_type   = D64_WALL_OPEN;
                d->see_through = 0u;
                d->state       = 2u;
                d->open_frac   = 30u;
                d->close_timer = 0u;
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("ILLUSION OFF!");
        }
        break;
    }
    case D64_TACT_ILLUSION_ON: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                d64_door_t *d = &gs->doors[di];
                d->wall_type   = D64_WALL_ILLUSION;
                d->see_through = 1u;
                d->state       = 2u;
                d->open_frac   = 30u;
                d->close_timer = 0u;
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("ILLUSION ON!");
        }
        break;
    }
    case D64_TACT_UNLOCK_DOOR: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                gs->doors[di].key_flags &= (uint8_t)~(D64_DOOR_FLAG_LOCKED |
                                                      D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED);
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("DOOR UNLOCKED!");
        }
        break;
    }
    case D64_TACT_LOCK_DOOR: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                gs->doors[di].key_flags |= D64_DOOR_FLAG_LOCKED;
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR_CLOSE, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("DOOR LOCKED!");
        }
        break;
    }
    case D64_TACT_OPEN_WALL: {
        int ff_off = 0;
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                d64_door_t *d = &gs->doors[di];
                if (d->d2_flags & D64_DOOR_FLAG_FORCEFIELD)
                    ff_off = 1;
                d->wall_type   = D64_WALL_OPEN;
                d->state       = 2u;
                d->open_frac   = 30u;
                d->close_timer = 0u;
                d->key_flags  &= (uint8_t)~(D64_DOOR_FLAG_LOCKED | D64_DOOR_FLAG_AUTO);
                /* Preserve D64_DOOR_FLAG_FORCEFIELD so a later CLOSE_WALL can re-enable it. */
                update_door_see_through(lvl, d);
                gs->doors_opened++;
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify(ff_off ? "FORCEFIELD DISABLED!" : "WALL OPENED!");
        }
        break;
    }
    case D64_TACT_CLOSE_WALL: {
        int ff_on = 0;
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                d64_door_t *d = &gs->doors[di];
                if (d->d2_flags & D64_DOOR_FLAG_FORCEFIELD)
                    ff_on = 1;
                d->wall_type   = D64_WALL_CLOSED;
                d->state       = 0u;
                d->open_frac   = 0u;
                d->close_timer = 0u;
                d->key_flags  |= D64_DOOR_FLAG_LOCKED;
                update_door_see_through(lvl, d);
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR_CLOSE, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify(ff_on ? "FORCEFIELD ACTIVATED!" : "WALL CLOSED!");
        }
        break;
    }
    case D64_TACT_ILLUSORY_WALL: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t di = tr->targets[k];
            if (di < gs->ndoors) {
                d64_door_t *d = &gs->doors[di];
                d->wall_type   = D64_WALL_ILLUSION;
                d->see_through = 1u;
                d->state       = 2u;
                d->open_frac   = 30u;
                d->close_timer = 0u;
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_DOOR, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("WALL ILLUSORY!");
        }
        break;
    }
    case D64_TACT_LIGHT_OFF: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t tseg = tr->targets[k];
            if (tseg < D64_MAX_SEGS) {
                gs->seg_light_dim[tseg >> 3] |= (uint8_t)(1u << (tseg & 7u));
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_HIT, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("LIGHTS OFF!");
        }
        break;
    }
    case D64_TACT_LIGHT_ON: {
        for (k = 0u; k < tr->nlinks && k < D64_MAX_TRIG_LINKS; ++k) {
            uint16_t tseg = tr->targets[k];
            if (tseg < D64_MAX_SEGS) {
                gs->seg_light_dim[tseg >> 3] &= (uint8_t)~(1u << (tseg & 7u));
                fired = 1;
            }
        }
        if (fired) {
            emit_sfx(D64_SFX_HIT, owner, pos);
            if (!no_msg && !gs->demo_mode)
                d64_game_notify("LIGHTS ON!");
        }
        break;
    }
    default:
        break;
    }

    if (is_one_shot &&
        (fired || (tr->action != D64_TACT_EXIT && tr->action != D64_TACT_SECRET_EXIT))) {
        gs->trig_disabled[trig_idx] = 1u;
    }
    return fired;
}

static void fire_flythrough_triggers(const d64_level_view_t *lvl, uint16_t from_seg,
                                     uint8_t from_side, uint32_t owner, d64_vec3 pos,
                                     int allow_exit)
{
    uint16_t ti, nt;
    if (!lvl || !lvl->loaded || !lvl->triggers || lvl->hdr->ntriggers == 0u)
        return;
    nt = lvl->hdr->ntriggers > D64_MAX_TRIGGERS ? D64_MAX_TRIGGERS : lvl->hdr->ntriggers;
    for (ti = 0u; ti < nt; ++ti) {
        const d64_trig_spawn_t *tr = &lvl->triggers[ti];
        if (gs->trig_disabled[ti])
            continue;
        if (tr->flags & D64_TFLAG_SHOOTABLE)
            continue;
        if (tr->src_seg != from_seg || tr->src_side != from_side)
            continue;
        if (!allow_exit &&
            (tr->action == D64_TACT_EXIT || tr->action == D64_TACT_SECRET_EXIT))
            continue;
        (void)fire_level_trigger(lvl, ti, owner, pos, 0);
    }
}

static void dim_light_panel_seg(const d64_level_view_t *lvl, uint16_t pi)
{
    const d64_panel_t *pn;
    const d64_seg_t *seg;
    uint16_t k;
    if (!lvl || !lvl->panels || pi >= lvl->hdr->npanels)
        return;
    pn = &lvl->panels[pi];
    if (!(pn->flags & D64_PANEL_FLAG_LIGHT) || pn->seg >= lvl->hdr->nsegs || pn->seg >= D64_MAX_SEGS)
        return;
    gs->seg_light_dim[pn->seg >> 3] |= (uint8_t)(1u << (pn->seg & 7u));
    seg = &lvl->segs[pn->seg];
    for (k = 0u; k < seg->portal_count; ++k) {
        const d64_portal_t *pt = &lvl->portals[seg->portal_first + k];
        if (pt->neighbor_seg >= lvl->hdr->nsegs || pt->neighbor_seg >= D64_MAX_SEGS)
            continue;
        if (pt->door_idx != 0xffu && d64_door_blocks_vis(gs, pt->door_idx))
            continue;
        gs->seg_light_dim[pt->neighbor_seg >> 3] |= (uint8_t)(1u << (pt->neighbor_seg & 7u));
    }
}

static int check_shot_hit_side(const d64_level_view_t *lvl, uint16_t hit_seg, uint8_t hit_side,
                               d64_vec3 hit_pos, uint8_t owner)
{
    int hit_something = 0;
    uint16_t ti, nt, pi, np;
    if (!lvl || !lvl->loaded)
        return 0;

    if (owner < gs->player_count && lvl->triggers && lvl->hdr->ntriggers > 0u) {
        nt = lvl->hdr->ntriggers > D64_MAX_TRIGGERS ? D64_MAX_TRIGGERS : lvl->hdr->ntriggers;
        for (ti = 0u; ti < nt; ++ti) {
            const d64_trig_spawn_t *tr = &lvl->triggers[ti];
            int blew_out = 0;
            if (gs->trig_disabled[ti])
                continue;
            if (!(tr->flags & D64_TFLAG_SHOOTABLE))
                continue;
            if (tr->src_seg != hit_seg || tr->src_side != hit_side)
                continue;

            (void)fire_level_trigger(lvl, ti, owner, hit_pos, 1);

            if (tr->src_panel_idx != 0xffffu && tr->src_panel_idx < D64_MAX_PANELS &&
                !d64_panel_is_broken(gs, tr->src_panel_idx)) {
                d64_panel_set_broken(gs, tr->src_panel_idx);
                dim_light_panel_seg(lvl, tr->src_panel_idx);
                spawn_fx(hit_pos, hit_seg, 12u, 14u);
                emit_sfx(D64_SFX_MONITOR, owner, hit_pos);
                gs->players[owner].score += 100u;
                blew_out = 1;
            } else if (tr->dest_mat != 0xffffu && tr->src_door_idx < gs->ndoors) {
                d64_door_t *dr = &gs->doors[tr->src_door_idx];
                dr->material_id = tr->dest_mat;
                dr->anim_mats[0] = tr->dest_mat;
                dr->anim_count = 1u;
                spawn_fx(hit_pos, hit_seg, 12u, 14u);
                emit_sfx(D64_SFX_MONITOR, owner, hit_pos);
                gs->players[owner].score += 100u;
                blew_out = 1;
            }
            if (blew_out)
                gs->trig_disabled[ti] = 1u;
            hit_something = 1;
        }
    }

    if (lvl->panels && lvl->hdr->npanels > 0u) {
        np = lvl->hdr->npanels > D64_MAX_PANELS ? D64_MAX_PANELS : lvl->hdr->npanels;
        for (pi = 0u; pi < np; ++pi) {
            const d64_panel_t *pn = &lvl->panels[pi];
            if (pn->seg != hit_seg || pn->side != hit_side)
                continue;
            if (d64_panel_is_broken(gs, pi))
                continue;
            d64_panel_set_broken(gs, pi);
            if (owner < gs->player_count)
                dim_light_panel_seg(lvl, pi);
            spawn_fx(hit_pos, hit_seg, 12u, 14u);
            emit_sfx(D64_SFX_MONITOR, owner, hit_pos);
            if (owner < gs->player_count)
                gs->players[owner].score += 100u;
            hit_something = 1;
        }
    }
    return hit_something;
}

static void tick_doors(void)
{
    uint16_t d;
    for (d = 0u; d < gs->ndoors; ++d) {
        d64_door_t *dr = &gs->doors[d];
        if (dr->wall_type == D64_WALL_OPEN || dr->wall_type == D64_WALL_ILLUSION)
            continue;
        if (dr->state == 1u) {
            if (dr->open_frac < 30u)
                dr->open_frac++;
            if (dr->open_frac >= 30u) {
                dr->open_frac = 30u;
                dr->state = 2u;
                if ((dr->key_flags & D64_DOOR_FLAG_AUTO) &&
                    dr->wall_type == D64_WALL_DOOR &&
                    !(dr->key_flags & (D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED | D64_DOOR_FLAG_REACTOR)) &&
                    dr->unlock_mask == 0u) {
                    dr->close_timer = 150u;
                } else {
                    dr->close_timer = 0u;
                }
            }
        } else if (dr->state == 2u) {
            if ((dr->key_flags & D64_DOOR_FLAG_AUTO) && dr->close_timer > 0u) {
                dr->close_timer--;
                if (dr->close_timer == 0u) {
                    if (door_obstructed(dr, 18)) {
                        dr->close_timer = 30u;
                    } else {
                        dr->state = 3u;
                        emit_sfx(D64_SFX_DOOR_CLOSE, SHOT_OWNER_ROBOT,
                                 (d64_vec3){ D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2]) });
                    }
                }
            }
        } else if (dr->state == 3u) {
            if (door_obstructed(dr, 16)) {
                dr->state = 1u;
                dr->close_timer = 0u;
                emit_sfx(D64_SFX_DOOR, SHOT_OWNER_ROBOT,
                         (d64_vec3){ D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2]) });
            } else if (dr->open_frac > 0u) {
                dr->open_frac--;
                if (dr->open_frac == 0u)
                    dr->state = 0u;
            } else {
                dr->state = 0u;
            }
        }
    }
}

static int try_open_door(d64_door_t *dr, const d64_ship_t *sh, unsigned owner)
{
    if (dr->state == 1u || dr->state == 2u)
        return 0;
    if (dr->wall_type == D64_WALL_BLASTABLE)
        return 0; /* Must be shot to destroy */
    if (dr->key_flags & D64_DOOR_FLAG_LOCKED) {
        if (sh && !gs->demo_mode) {
            if (dr->key_flags & D64_DOOR_FLAG_REACTOR)
                d64_game_notify("DESTROY REACTOR TO OPEN EXIT!");
            else
                d64_game_notify("DOOR IS LOCKED!");
        }
        return 0;
    }
    if (dr->key_flags & (D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED)) {
        uint8_t need = dr->key_flags & (D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED);
        if (!sh || (sh->keys & need) != need) {
            if (sh && !gs->demo_mode) {
                if (need & D64_KEY_BLUE)      d64_game_notify("BLUE KEY REQUIRED!");
                else if (need & D64_KEY_GOLD) d64_game_notify("GOLD KEY REQUIRED!");
                else                          d64_game_notify("RED KEY REQUIRED!");
            }
            return 0;
        }
    }
    if (dr->state == 0u) {
        dr->open_frac = 0u;
        gs->doors_opened++;
    }
    dr->state = 1u;
    dr->close_timer = 0u;
    emit_sfx(D64_SFX_DOOR, owner, (d64_vec3){ D64_I2F(dr->center[0]), D64_I2F(dr->center[1]), D64_I2F(dr->center[2]) });
    return 1;
}

static const d64_wpn_def_t *wpn_def(const d64_weapon_bank_t *wb, uint8_t id)
{
    if (wb && wb->loaded && wb->hdr && id < wb->hdr->count)
        return &wb->defs[id];
    return NULL;
}

static d64_vec3 ship_local_point(const d64_ship_t *sh, d64_fix rx, d64_fix uy, d64_fix fz)
{
    return (d64_vec3){
        sh->pos.x + d64_fix_mul(sh->orient.r.x, rx) + d64_fix_mul(sh->orient.u.x, uy) + d64_fix_mul(sh->orient.f.x, fz),
        sh->pos.y + d64_fix_mul(sh->orient.r.y, rx) + d64_fix_mul(sh->orient.u.y, uy) + d64_fix_mul(sh->orient.f.y, fz),
        sh->pos.z + d64_fix_mul(sh->orient.r.z, rx) + d64_fix_mul(sh->orient.u.z, uy) + d64_fix_mul(sh->orient.f.z, fz)
    };
}

static void damage_robot_ex(const d64_level_view_t *lvl, d64_robot_t *bot,
                            uint8_t attacker, int16_t dmg, int is_matter);
static void damage_player_impulse(unsigned victim, uint8_t attacker, int16_t dmg,
                                  d64_vec3 hit_dir, int do_kick);

static void cycle_primary_weapon(d64_ship_t *sh, int dir)
{
    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    int limit = is_d2 ? (int)D64_WP_COUNT : (int)D64_WP_D1_COUNT;
    int i;
    for (i = 1; i <= limit; ++i) {
        int cand = ((int)sh->weapon + dir * i + limit * 4) % limit;
        if (sh->primary_mask & (uint16_t)(1u << cand)) {
            if ((cand == (int)D64_WP_VULCAN || cand == (int)D64_WP_GAUSS) && sh->vulcan_ammo == 0u)
                continue;
            sh->weapon = (uint8_t)cand;
            sh->fusion_charge = 0u;
            return;
        }
    }
}

static void cycle_secondary_weapon(d64_ship_t *sh, int dir)
{
    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    int limit = is_d2 ? (int)D64_SEC_COUNT : (int)D64_SEC_D1_COUNT;
    int i;
    for (i = 1; i <= limit; ++i) {
        int cand = ((int)sh->sec_weapon + dir * i + limit * 4) % limit;
        if (sh->sec_ammo[cand] > 0u) {
            sh->sec_weapon = (uint8_t)cand;
            return;
        }
    }
}

int d64_game_use_converter(unsigned player_idx, int max_shields)
{
    d64_ship_t *sh;
    int converted = 0;
    if (!gs || player_idx >= gs->player_count)
        return 0;
    sh = &gs->players[player_idx];
    if (!sh->alive || !(sh->d2_flags & D64_D2_CONVERTER))
        return 0;
    while (converted < max_shields && sh->shields < 100 && sh->energy > 20) {
        sh->energy = (int16_t)(sh->energy - 2);
        sh->shields++;
        converted++;
    }
    if (converted > 0)
        emit_sfx(D64_SFX_POWERUP, player_idx, sh->pos);
    return converted;
}

/* Authentic Pyro-GX inner/outer wingtip gun mounts in Q16.16 world units (past view.near = 2.0). */
#define WING_IN_R   146145  /* +2.23 */
#define WING_IN_U   -59638  /* -0.91 */
#define WING_IN_F   170394  /* +2.60 */
#define WING_OUT_R  222822  /* +3.40 */
#define WING_OUT_U -117965  /* -1.80 */
#define WING_OUT_F  183501  /* +2.80 */

static d64_vec3 aim_dir_converge(const d64_ship_t *sh, d64_vec3 muzzle)
{
    d64_vec3 aim_pt = {
        sh->pos.x + d64_fix_mul(sh->orient.f.x, D64_I2F(160)),
        sh->pos.y + d64_fix_mul(sh->orient.f.y, D64_I2F(160)),
        sh->pos.z + d64_fix_mul(sh->orient.f.z, D64_I2F(160))
    };
    return d64_vec3_norm((d64_vec3){
        aim_pt.x - muzzle.x,
        aim_pt.y - muzzle.y,
        aim_pt.z - muzzle.z
    });
}

static void fire_fusion_release(const d64_level_view_t *lvl, d64_ship_t *sh, unsigned p)
{
    const d64_weapon_bank_t *wb = d64_res_weapons();
    const d64_wpn_def_t *wd = wpn_def(wb, 14u);
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    uint32_t chg = sh->fusion_charge > 60u ? 60u : (uint32_t)sh->fusion_charge;
    int32_t base_dmg = (wd && wd->damage[diff] > 0u) ? (int32_t)wd->damage[diff] : 60;
    int16_t dmg = (int16_t)((base_dmg * (int32_t)(60u + chg)) / 60);
    if (gs->player_count > 1u && gs->match.mode != D64_MODE_COOP)
        dmg = (int16_t)(dmg / 2);
    int16_t ecost = (int16_t)(2u + chg / 15u);
    int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 150;
    uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 90u;
    uint8_t splash = wd ? wd->splash_radius : 0u;
    d64_fix recoil = (d64_fix)(((int64_t)FUSION_RECOIL_FIX * (int64_t)(60u + chg)) / 60);
    d64_vec3 m_l = ship_local_point(sh, -WING_IN_R, WING_IN_U, WING_IN_F);
    d64_vec3 m_r = ship_local_point(sh,  WING_IN_R, WING_IN_U, WING_IN_F);
    d64_shot_t *b_l, *b_r;

    sh->energy = (sh->energy >= ecost) ? (int16_t)(sh->energy - ecost) : 0;
    b_l = spawn_shot_ex((uint8_t)p, D64_SHOT_FUSION, 14u, m_l, aim_dir_converge(sh, m_l), sh->seg,
                        dmg, D64_I2F(spd_u), ttl, splash, 0u);
    b_r = spawn_shot_ex((uint8_t)p, D64_SHOT_FUSION, 14u, m_r, aim_dir_converge(sh, m_r), sh->seg,
                        dmg, D64_I2F(spd_u), ttl, splash, 0u);
    if (b_l) b_l->persistent = 1u;
    if (b_r) b_r->persistent = 1u;
    if (gs->player_count > 1u) {
        d64_vec3 fwd_off = ship_local_point(sh, 0, 0, D64_I2F(4));
        spawn_fx_ex(fwd_off, sh->seg, 4u, 3u, D64_SPR_MUZZLE,
                    (uint8_t)(D64_FX_TRANSLUCENT | D64_FX_HIDE_VIEW(p)));
    }
    sh->vel.x -= d64_fix_mul(sh->orient.f.x, recoil);
    sh->vel.y -= d64_fix_mul(sh->orient.f.y, recoil);
    sh->vel.z -= d64_fix_mul(sh->orient.f.z, recoil);
    sh->fire_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 30u;
    sh->fusion_charge = 0u;
    sh->fusion_sfx_cd = 0u;
    sh->shots_fired++;
    emit_sfx(D64_SFX_FUSION, p, sh->pos);
    alert_robots_by_hops(lvl, sh->seg, sh->pos, 3u, 90, 1u, sh->seg);
}

static void fire_flare(d64_ship_t *sh, unsigned p)
{
    const d64_weapon_bank_t *wb = d64_res_weapons();
    const d64_wpn_def_t *wd = wpn_def(wb, 9u);
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 1;
    int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 120;
    d64_vec3 fwd_off;
    if (!is_d2 && sh->energy < 1)
        return;
    if (sh->energy >= 1)
        sh->energy--;
    fwd_off = ship_local_point(sh, 0, 0, D64_I2F(3));
    (void)spawn_shot_ex((uint8_t)p, D64_SHOT_FLARE, 9u, fwd_off, sh->orient.f, sh->seg,
                        dmg, D64_I2F(spd_u), 150u, 0u, 0u);
    sh->flare_cd = 10u;
    emit_sfx(D64_SFX_FLARE, p, fwd_off);
}

static void fire_primary(const d64_level_view_t *lvl, d64_ship_t *sh, unsigned p)
{
    const d64_weapon_bank_t *wb = d64_res_weapons();
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    d64_vec3 fwd_off = ship_local_point(sh, 0, 0, D64_I2F(4));
    uint32_t wpn_sfx = D64_SFX_LASER;

    if (sh->weapon == D64_WP_VULCAN && sh->vulcan_ammo > 0u) {
        const d64_wpn_def_t *wd = wpn_def(wb, 11u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 4;
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 500;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 2u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 45u;
        uint32_t rng = gs->tick * 1664525u + (uint32_t)sh->shots_fired * 1013904223u + (uint32_t)p * 2654435761u;
        d64_fix spr_x = (d64_fix)(((int32_t)((rng >> 16) & 31u) - 16) * 48);
        d64_fix spr_y = (d64_fix)(((int32_t)((rng >> 21) & 31u) - 16) * 48);
        d64_vec3 dir = d64_vec3_norm((d64_vec3){
            sh->orient.f.x + d64_fix_mul(sh->orient.r.x, spr_x) + d64_fix_mul(sh->orient.u.x, spr_y),
            sh->orient.f.y + d64_fix_mul(sh->orient.r.y, spr_x) + d64_fix_mul(sh->orient.u.y, spr_y),
            sh->orient.f.z + d64_fix_mul(sh->orient.r.z, spr_x) + d64_fix_mul(sh->orient.u.z, spr_y)
        });
        d64_shot_t *vs;
        sh->vulcan_ammo--;
        vs = spawn_shot_ex((uint8_t)p, D64_SHOT_VULCAN, 11u, fwd_off, dir, sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        if (vs) vs->is_matter = 1u;
        sh->fire_cd = cd;
        if (sh->vulcan_ammo == 0u)
            sh->weapon = D64_WP_LASER;
        wpn_sfx = D64_SFX_VULCAN;
    } else if (sh->weapon == D64_WP_GAUSS && sh->vulcan_ammo > 0u) {
        const d64_wpn_def_t *wd = wpn_def(wb, 32u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 25;
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 700;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 5u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 45u;
        uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 10u;
        d64_shot_t *gs_shot;
        sh->vulcan_ammo = (sh->vulcan_ammo >= 2u) ? (uint16_t)(sh->vulcan_ammo - 2u) : 0u;
        gs_shot = spawn_shot_ex((uint8_t)p, D64_SHOT_GAUSS, 32u, fwd_off, sh->orient.f, sh->seg,
                                dmg, D64_I2F(spd_u), ttl, spl, 0u);
        if (gs_shot) gs_shot->is_matter = 1u;
        sh->fire_cd = cd;
        if (sh->vulcan_ammo == 0u)
            sh->weapon = D64_WP_LASER;
        wpn_sfx = D64_SFX_VULCAN;
    } else if (sh->weapon == D64_WP_HELIX) {
        /* 5-bolt fan (-20, -10, 0, +10, +20 deg) rotating 36 deg per shot, 0.75 energy. */
        static const d64_fix k_h_cos[5] = { 61584, 64540, 65536, 64540, 61584 };
        static const d64_fix k_h_sin[5] = { -22415, -11380, 0, 11380, 22415 };
        const d64_wpn_def_t *wd = wpn_def(wb, 33u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 11;
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 130;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 5u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 75u;
        int32_t pang = (int32_t)sh->helix_phase * 6554;
        d64_fix cp = d64_cos(pang), sp = d64_sin(pang);
        d64_vec3 axis = {
            d64_fix_mul(sh->orient.r.x, cp) + d64_fix_mul(sh->orient.u.x, sp),
            d64_fix_mul(sh->orient.r.y, cp) + d64_fix_mul(sh->orient.u.y, sp),
            d64_fix_mul(sh->orient.r.z, cp) + d64_fix_mul(sh->orient.u.z, sp)
        };
        int s;
        if (sh->energy <= 0)
            return;
        if ((sh->energy_half & 3u) != 0u)
            sh->energy--;
        sh->energy_half = (uint8_t)((sh->energy_half + 1u) & 3u);
        sh->helix_phase = (uint8_t)((sh->helix_phase + 1u) % 10u);
        for (s = 0; s < 5; ++s) {
            d64_vec3 d = d64_vec3_norm((d64_vec3){
                d64_fix_mul(sh->orient.f.x, k_h_cos[s]) + d64_fix_mul(axis.x, k_h_sin[s]),
                d64_fix_mul(sh->orient.f.y, k_h_cos[s]) + d64_fix_mul(axis.y, k_h_sin[s]),
                d64_fix_mul(sh->orient.f.z, k_h_cos[s]) + d64_fix_mul(axis.z, k_h_sin[s])
            });
            (void)spawn_shot_ex((uint8_t)p, D64_SHOT_HELIX, 33u, fwd_off, d, sh->seg,
                                dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        }
        sh->fire_cd = cd;
        wpn_sfx = D64_SFX_SPREAD;
    } else if (sh->weapon == D64_WP_PHOENIX) {
        const d64_wpn_def_t *wd = wpn_def(wb, 34u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 12;
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 140;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 4u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 120u;
        d64_shot_t *ph;
        if (sh->energy < 1)
            return;
        sh->energy--;
        ph = spawn_shot_ex((uint8_t)p, D64_SHOT_PHOENIX, 34u, fwd_off, sh->orient.f, sh->seg,
                           dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        if (ph) ph->bounces_left = 2u;
        sh->fire_cd = cd;
        wpn_sfx = D64_SFX_PLASMA;
    } else if (sh->weapon == D64_WP_OMEGA) {
        /* Hitscan lightning snapping to nearest visible hostile (robot or PvP player) within
         * 25 deg cone & 100 u, or ray-marching 100 u to hit switches, panels, blastable walls & doors. */
        const d64_wpn_def_t *wd = wpn_def(wb, 35u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 7;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 3u;
        int best_r = -1, best_pvp = -1;
        int64_t best_d2 = 100LL * 100LL;
        uint16_t ri;
        if (sh->omega_charge < 8u)
            return;
        sh->omega_charge = (uint8_t)(sh->omega_charge - 8u);
        for (ri = 0u; ri < gs->nrobots; ++ri) {
            d64_robot_t *bot = &gs->robots[ri];
            int32_t dx, dy, dz;
            int64_t d2;
            d64_vec3 to;
            if (!bot->active || (bot->d2_flags & D64_ROB_D2_COMPANION))
                continue;
            dx = D64_F2I(bot->pos.x - sh->pos.x);
            dy = D64_F2I(bot->pos.y - sh->pos.y);
            dz = D64_F2I(bot->pos.z - sh->pos.z);
            d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
            if (d2 > best_d2)
                continue;
            to = d64_vec3_norm((d64_vec3){
                bot->pos.x - sh->pos.x, bot->pos.y - sh->pos.y, bot->pos.z - sh->pos.z
            });
            if (d64_vec3_dot(sh->orient.f, to) < 59395) /* cos(25 deg) */
                continue;
            if (!d64_los_clear(lvl, gs, sh->seg, sh->pos, bot->seg, bot->pos))
                continue;
            best_d2 = d2;
            best_r = (int)ri;
        }
        if (gs->player_count > 1u &&
            (gs->match.mode == D64_MODE_ANARCHY || gs->match.mode == D64_MODE_TEAM_ANARCHY ||
             (gs->match.flags & D64_MATCH_FRIENDLY_FIRE))) {
            unsigned op;
            for (op = 0u; op < gs->player_count; ++op) {
                const d64_ship_t *other = &gs->players[op];
                int32_t dx, dy, dz;
                int64_t d2;
                d64_vec3 to;
                if (op == p || !other->alive)
                    continue;
                if (gs->match.mode == D64_MODE_TEAM_ANARCHY && other->team == sh->team)
                    continue;
                dx = D64_F2I(other->pos.x - sh->pos.x);
                dy = D64_F2I(other->pos.y - sh->pos.y);
                dz = D64_F2I(other->pos.z - sh->pos.z);
                d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
                if (d2 > best_d2)
                    continue;
                to = d64_vec3_norm((d64_vec3){
                    other->pos.x - sh->pos.x, other->pos.y - sh->pos.y, other->pos.z - sh->pos.z
                });
                if (d64_vec3_dot(sh->orient.f, to) < 59395)
                    continue;
                if (!d64_los_clear(lvl, gs, sh->seg, sh->pos, other->seg, other->pos))
                    continue;
                best_d2 = d2;
                best_r = -1;
                best_pvp = (int)op;
            }
        }
        gs->omega_bolt_p0  = fwd_off;
        gs->omega_bolt_seg = sh->seg;
        gs->omega_bolt_ttl = 4u;
        if (best_r >= 0) {
            d64_robot_t *bot = &gs->robots[best_r];
            gs->omega_bolt_p1 = bot->pos;
            damage_robot_ex(lvl, bot, (uint8_t)p, dmg, 0);
            spawn_fx_ex(bot->pos, bot->seg, 6u, 5u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
        } else if (best_pvp >= 0) {
            d64_ship_t *other = &gs->players[best_pvp];
            int16_t pdmg = (dmg > 1) ? (int16_t)(dmg / 2) : 1; /* D2 multi_damage_scale = 0.50x */
            gs->omega_bolt_p1 = other->pos;
            damage_player_impulse((unsigned)best_pvp, (uint8_t)p, pdmg, sh->orient.f, 0);
            spawn_fx_ex(other->pos, other->seg, 6u, 5u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
        } else {
            d64_vec3 ray_pos = fwd_off;
            uint16_t ray_seg = sh->seg;
            int hit_env = 0, step;
            gs->omega_bolt_p1 = (d64_vec3){
                fwd_off.x + d64_fix_mul(sh->orient.f.x, D64_I2F(40)),
                fwd_off.y + d64_fix_mul(sh->orient.f.y, D64_I2F(40)),
                fwd_off.z + d64_fix_mul(sh->orient.f.z, D64_I2F(40))
            };
            for (step = 0; step < 25 && !hit_env && lvl && lvl->loaded && ray_seg < lvl->hdr->nsegs; ++step) {
                d64_vec3 prev_ray = ray_pos;
                const d64_seg_t *s;
                uint16_t c;
                ray_pos.x += d64_fix_mul(sh->orient.f.x, D64_I2F(4));
                ray_pos.y += d64_fix_mul(sh->orient.f.y, D64_I2F(4));
                ray_pos.z += d64_fix_mul(sh->orient.f.z, D64_I2F(4));
                ray_seg = track_segment(lvl, ray_seg, ray_pos);
                if (ray_seg >= lvl->hdr->nsegs)
                    break;
                s = &lvl->segs[ray_seg];
                for (c = 0u; c < s->coll_count; ++c) {
                    const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + c];
                    if (plane_dist_q14(ct->n, ct->d, ray_pos) < 0) {
                        uint8_t hit_side = (uint8_t)(ct->side_flags & 7u);
                        gs->omega_bolt_p1 = prev_ray;
                        (void)check_shot_hit_side(lvl, ray_seg, hit_side, prev_ray, (uint8_t)p);
                        spawn_fx_ex(prev_ray, ray_seg, 6u, 4u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
                        hit_env = 1;
                        break;
                    }
                }
                if (hit_env)
                    break;
                for (c = 0u; c < s->portal_count; ++c) {
                    const d64_portal_t *pt = &lvl->portals[s->portal_first + c];
                    if (d64_door_blocks(gs, pt->door_idx) &&
                        plane_dist_q14(pt->plane_n, pt->plane_d, ray_pos) < 0) {
                        gs->omega_bolt_p1 = prev_ray;
                        (void)check_shot_hit_side(lvl, ray_seg, pt->side, prev_ray, (uint8_t)p);
                        if (pt->door_idx < gs->ndoors) {
                            d64_door_t *dr = &gs->doors[pt->door_idx];
                            if (dr->wall_type == D64_WALL_BLASTABLE) {
                                dr->hp = (int16_t)(dr->hp - dmg);
                                if (dr->hp <= 0) {
                                    dr->state = 2u;
                                    dr->open_frac = 30u;
                                    gs->doors_opened++;
                                    emit_sfx(D64_SFX_EXPLODE, p, prev_ray);
                                    spawn_fx(prev_ray, ray_seg, 12u, 12u);
                                    d64_game_notify("WALL DESTROYED!");
                                } else {
                                    emit_sfx(D64_SFX_HIT, p, prev_ray);
                                }
                            } else if (dr->wall_type == D64_WALL_DOOR) {
                                (void)try_open_door(dr, sh, p);
                            }
                        }
                        spawn_fx_ex(prev_ray, ray_seg, 6u, 4u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
                        hit_env = 1;
                        break;
                    }
                }
            }
        }
        sh->fire_cd = cd;
        wpn_sfx = D64_SFX_FUSION;
    } else if (sh->weapon == D64_WP_SPREADFIRE) {
        int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
        uint8_t sp_wp = is_d2 ? 12u : 20u;
        const d64_wpn_def_t *wd_cost = wpn_def(wb, 12u);
        const d64_wpn_def_t *wd = wpn_def(wb, sp_wp);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : (is_d2 ? 9 : 10);
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : (is_d2 ? 130 : 200);
        uint16_t cd = (wd_cost && wd_cost->fire_wait_ticks > 0u) ? wd_cost->fire_wait_ticks : 6u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 60u;
        int16_t ecost = (int16_t)(1 + (sh->energy_half ? 1 : 0));
        d64_vec3 axis;
        int s;
        if (sh->energy < ecost)
            return;
        sh->energy = (int16_t)(sh->energy - ecost);
        sh->energy_half ^= 1u;
        axis = (sh->spread_phase == 0u) ? sh->orient.r : sh->orient.u;
        sh->spread_phase ^= 1u;
        for (s = -1; s <= 1; ++s) {
            d64_vec3 d = {
                sh->orient.f.x + (axis.x >> 4) * s,
                sh->orient.f.y + (axis.y >> 4) * s,
                sh->orient.f.z + (axis.z >> 4) * s
            };
            d = d64_vec3_norm(d);
            (void)spawn_shot_ex((uint8_t)p, D64_SHOT_SPREAD, sp_wp, fwd_off, d, sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        }
        sh->fire_cd = cd;
        wpn_sfx = D64_SFX_SPREAD;
    } else if (sh->weapon == D64_WP_PLASMA) {
        const d64_wpn_def_t *wd = wpn_def(wb, 13u);
        int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 11;
        int32_t spd_u = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 150;
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 5u;
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 75u;
        d64_vec3 m_l, m_r;
        if (sh->energy < 1)
            return;
        sh->energy--;
        m_l = ship_local_point(sh, -WING_IN_R, WING_IN_U, WING_IN_F);
        m_r = ship_local_point(sh,  WING_IN_R, WING_IN_U, WING_IN_F);
        (void)spawn_shot_ex((uint8_t)p, D64_SHOT_PLASMA, 13u, m_l, aim_dir_converge(sh, m_l), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        (void)spawn_shot_ex((uint8_t)p, D64_SHOT_PLASMA, 13u, m_r, aim_dir_converge(sh, m_r), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        sh->fire_cd = cd;
        wpn_sfx = D64_SFX_PLASMA;
    } else {
        /* Authentic Laser L1..L4 (wp[0..3]) + Super Laser L5..L6 (wp[30..31]). */
        int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
        uint8_t is_super = (sh->laser_level >= 5u) ? 1u : 0u;
        uint8_t lvl_idx = (sh->laser_level >= 1u && sh->laser_level <= 4u)
                              ? (uint8_t)(sh->laser_level - 1u)
                              : (is_super ? (uint8_t)(30u + (sh->laser_level > 5u ? 1u : 0u)) : 0u);
        const d64_wpn_def_t *wd = wpn_def(wb, lvl_idx);
        int16_t dmg = (wd && wd->damage[diff] > 0u)
                          ? (int16_t)wd->damage[diff]
                          : (is_super ? (int16_t)(sh->laser_level >= 6u ? 13 : 12) : (int16_t)(10 + lvl_idx));
        int32_t spd_u = (wd && wd->speed[diff] > 0u)
                            ? (int32_t)wd->speed[diff]
                            : (is_super ? 135 : (120 + (int32_t)lvl_idx * 5));
        uint16_t cd = (wd && wd->fire_wait_ticks > 0u)
                          ? wd->fire_wait_ticks
                          : (is_super ? 8u : (lvl_idx >= 2u ? 6u : 8u));
        uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 180u) ? wd->lifetime_ticks : 90u;
        d64_vec3 m_l, m_r;
        if (sh->energy <= 0)
            return;
        if (sh->quad_lasers && is_d2)
            dmg = (int16_t)((dmg * 3 + 2) / 4);
        if (is_super) {
            /* 0.75 energy per shot (3 energy per 4 shots). */
            if ((sh->energy_half & 3u) != 0u)
                sh->energy--;
            sh->energy_half = (uint8_t)((sh->energy_half + 1u) & 3u);
        } else {
            if (sh->energy_half & 1u) {
                sh->energy--;
                sh->energy_half = 0u;
            } else {
                sh->energy_half = 1u;
            }
        }
        m_l = ship_local_point(sh, -WING_IN_R, WING_IN_U, WING_IN_F);
        m_r = ship_local_point(sh,  WING_IN_R, WING_IN_U, WING_IN_F);
        (void)spawn_shot_ex((uint8_t)p, D64_SHOT_LASER, lvl_idx, m_l, aim_dir_converge(sh, m_l), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        (void)spawn_shot_ex((uint8_t)p, D64_SHOT_LASER, lvl_idx, m_r, aim_dir_converge(sh, m_r), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        if (sh->quad_lasers) {
            d64_vec3 o_l = ship_local_point(sh, -WING_OUT_R, WING_OUT_U, WING_OUT_F);
            d64_vec3 o_r = ship_local_point(sh,  WING_OUT_R, WING_OUT_U, WING_OUT_F);
            (void)spawn_shot_ex((uint8_t)p, D64_SHOT_LASER, lvl_idx, o_l, aim_dir_converge(sh, o_l), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
            (void)spawn_shot_ex((uint8_t)p, D64_SHOT_LASER, lvl_idx, o_r, aim_dir_converge(sh, o_r), sh->seg, dmg, D64_I2F(spd_u), ttl, 0u, 0u);
        }
        sh->fire_cd = cd;
        wpn_sfx = (is_super || lvl_idx >= 2u) ? D64_SFX_LASER_HI : D64_SFX_LASER;
    }
    if (gs->player_count > 1u)
        spawn_fx_ex(fwd_off, sh->seg, 4u, 3u, D64_SPR_MUZZLE,
                    (uint8_t)(D64_FX_TRANSLUCENT | D64_FX_HIDE_VIEW(p)));
    sh->shots_fired++;
    emit_sfx(wpn_sfx, p, fwd_off);
    alert_robots_by_hops(lvl, sh->seg, sh->pos, 3u, 90, 1u, sh->seg);
}

static void fire_secondary(const d64_level_view_t *lvl, d64_ship_t *sh, unsigned p)
{
    const d64_weapon_bank_t *wb = d64_res_weapons();
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    uint8_t sw = sh->sec_weapon;
    uint32_t sec_sfx = D64_SFX_MISSILE;
    d64_vec3 muzzle;
    if (sw >= D64_SEC_COUNT || sh->sec_ammo[sw] == 0u) {
        cycle_secondary_weapon(sh, 1);
        sw = sh->sec_weapon;
        if (sw >= D64_SEC_COUNT || sh->sec_ammo[sw] == 0u)
            return;
    }
    sh->sec_ammo[sw]--;
    muzzle = ship_local_point(sh, 0, 0, D64_I2F(4));
    {
        d64_shot_t *ms = NULL;
        if (sw == D64_SEC_CONCUSSION) {
            const d64_wpn_def_t *wd = wpn_def(wb, 8u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 30;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 90;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 300u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 30u;
            d64_fix pod_r = (sh->missile_toggle & 1u) ? WING_IN_R : -WING_IN_R;
            sh->missile_toggle ^= 1u;
            muzzle = ship_local_point(sh, pod_r, WING_IN_U - 32768, WING_IN_F);
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_CONCUSSION, 8u, muzzle, aim_dir_converge(sh, muzzle), sh->seg, dmg, D64_I2F(spd), ttl, spl, 0u);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 15u;
            sec_sfx = D64_SFX_MISSILE;
        } else if (sw == D64_SEC_HOMING) {
            const d64_wpn_def_t *wd = wpn_def(wb, 15u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 40;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 90;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 600u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 20u;
            d64_fix pod_r = (sh->missile_toggle & 1u) ? WING_IN_R : -WING_IN_R;
            sh->missile_toggle ^= 1u;
            muzzle = ship_local_point(sh, pod_r, WING_IN_U - 32768, WING_IN_F);
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_HOMING, 15u, muzzle, aim_dir_converge(sh, muzzle), sh->seg, dmg, D64_I2F(spd), ttl, spl, 1u);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 15u;
            sec_sfx = D64_SFX_MISSILE;
        } else if (sw == D64_SEC_PROX) {
            const d64_wpn_def_t *wd = wpn_def(wb, 16u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 30;
            uint16_t ttl = (wd && wd->lifetime_ticks >= 600u) ? wd->lifetime_ticks : 1050u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 40u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_PROX, 16u, sh->pos, sh->orient.f, sh->seg, dmg, 0, ttl, spl, 0u);
            if (ms) {
                ms->arm_ticks = 60u; /* 2.0s arming delay */
                ms->vel.x = (sh->vel.x / 2) / (int32_t)D64_TICK_HZ;
                ms->vel.y = (sh->vel.y / 2) / (int32_t)D64_TICK_HZ;
                ms->vel.z = (sh->vel.z / 2) / (int32_t)D64_TICK_HZ;
            }
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 15u;
            sec_sfx = D64_SFX_PROX;
        } else if (sw == D64_SEC_SMART) {
            const d64_wpn_def_t *wd = wpn_def(wb, 17u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 25;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 85;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u && wd->lifetime_ticks <= 300u) ? wd->lifetime_ticks : 90u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 20u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_SMART, 17u, muzzle, sh->orient.f, sh->seg, dmg, D64_I2F(spd), ttl, spl, 0u);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 15u;
            sec_sfx = D64_SFX_MISSILE_BIG;
        } else if (sw == D64_SEC_MEGA) {
            const d64_wpn_def_t *wd = wpn_def(wb, 18u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 199;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 85;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 300u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 80u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_MEGA, 18u, muzzle, sh->orient.f, sh->seg, dmg, D64_I2F(spd), ttl, spl, 1u);
            sh->vel.x -= d64_fix_mul(sh->orient.f.x, MEGA_RECOIL_FIX);
            sh->vel.y -= d64_fix_mul(sh->orient.f.y, MEGA_RECOIL_FIX);
            sh->vel.z -= d64_fix_mul(sh->orient.f.z, MEGA_RECOIL_FIX);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 15u;
            sec_sfx = D64_SFX_MISSILE_BIG;
        } else if (sw == D64_SEC_FLASH) {
            const d64_wpn_def_t *wd = wpn_def(wb, 36u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 9;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 110;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 240u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 80u;
            d64_fix pod_r = (sh->missile_toggle & 1u) ? WING_IN_R : -WING_IN_R;
            sh->missile_toggle ^= 1u;
            muzzle = ship_local_point(sh, pod_r, WING_IN_U - 32768, WING_IN_F);
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_FLASH, 36u, muzzle, aim_dir_converge(sh, muzzle), sh->seg, dmg, D64_I2F(spd), ttl, spl, 0u);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 18u;
            sec_sfx = D64_SFX_MISSILE;
        } else if (sw == D64_SEC_GUIDED) {
            const d64_wpn_def_t *wd = wpn_def(wb, 37u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 55;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 60;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 360u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 40u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_GUIDED, 37u, muzzle, sh->orient.f, sh->seg, dmg, D64_I2F(spd), ttl, spl, 2u);
            if (ms) ms->bounces_left = 1u; /* 1 glancing wall bounce */
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 9u;
            sec_sfx = D64_SFX_MISSILE;
        } else if (sw == D64_SEC_SMART_MINE) {
            const d64_wpn_def_t *wd = wpn_def(wb, 38u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 30;
            uint16_t ttl = (wd && wd->lifetime_ticks >= 600u) ? wd->lifetime_ticks : 1050u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 24u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_SMART_MINE, 38u, sh->pos, sh->orient.f, sh->seg, dmg, 0, ttl, spl, 0u);
            if (ms) {
                ms->arm_ticks = 30u; /* 1.0s arming delay */
                ms->vel.x = (sh->vel.x / 2) / (int32_t)D64_TICK_HZ;
                ms->vel.y = (sh->vel.y / 2) / (int32_t)D64_TICK_HZ;
                ms->vel.z = (sh->vel.z / 2) / (int32_t)D64_TICK_HZ;
            }
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 6u;
            sec_sfx = D64_SFX_PROX;
        } else if (sw == D64_SEC_MERCURY) {
            const d64_wpn_def_t *wd = wpn_def(wb, 39u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 50;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 400;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 180u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 30u;
            d64_fix pod_r = (sh->missile_toggle & 1u) ? WING_IN_R : -WING_IN_R;
            sh->missile_toggle ^= 1u;
            muzzle = ship_local_point(sh, pod_r, WING_IN_U - 32768, WING_IN_F);
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_MERCURY, 39u, muzzle, aim_dir_converge(sh, muzzle), sh->seg, dmg, D64_I2F(spd), ttl, spl, 0u);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 22u;
            sec_sfx = D64_SFX_MISSILE;
        } else {
            /* Earthshaker Missile */
            const d64_wpn_def_t *wd = wpn_def(wb, 40u);
            int16_t dmg = (wd && wd->damage[diff] > 0u) ? (int16_t)wd->damage[diff] : 220;
            int32_t spd = (wd && wd->speed[diff] > 0u) ? (int32_t)wd->speed[diff] : 120;
            uint16_t ttl = (wd && wd->lifetime_ticks > 0u) ? wd->lifetime_ticks : 300u;
            uint8_t spl = (wd && wd->splash_radius > 0u) ? wd->splash_radius : 80u;
            ms = spawn_shot_ex((uint8_t)p, D64_SHOT_EARTHSHAKER, 40u, muzzle, sh->orient.f, sh->seg, dmg, D64_I2F(spd), ttl, spl, 0u);
            sh->vel.x -= d64_fix_mul(sh->orient.f.x, MEGA_RECOIL_FIX);
            sh->vel.y -= d64_fix_mul(sh->orient.f.y, MEGA_RECOIL_FIX);
            sh->vel.z -= d64_fix_mul(sh->orient.f.z, MEGA_RECOIL_FIX);
            sh->sec_cd = (wd && wd->fire_wait_ticks > 0u) ? wd->fire_wait_ticks : 45u;
            sec_sfx = D64_SFX_MISSILE_BIG;
        }
        if (ms) ms->is_matter = 1u;
    }
    sh->shots_fired++;
    emit_sfx(sec_sfx, p, muzzle);
    alert_robots_by_hops(lvl, sh->seg, sh->pos, 3u, 90, 1u, sh->seg);
    if (sh->sec_ammo[sw] == 0u)
        cycle_secondary_weapon(sh, 1);
}

static uint8_t sec_ammo_cap(const d64_ship_t *sh, uint8_t slot)
{
    int rack = (sh->d2_flags & D64_D2_AMMO_RACK) != 0u;
    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    uint8_t base = 10u;
    if (slot == D64_SEC_CONCUSSION)
        base = 20u;
    else if (slot == D64_SEC_SMART || slot == D64_SEC_MEGA || slot == D64_SEC_EARTHSHAKER)
        base = is_d2 ? 5u : 10u;
    else if (slot == D64_SEC_HOMING || slot == D64_SEC_PROX)
        base = is_d2 ? 10u : 20u;
    else
        base = 10u;
    return rack ? (uint8_t)(base * 2u) : base;
}

static uint16_t vulcan_ammo_cap(const d64_ship_t *sh)
{
    int is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    if (is_d2)
        return (sh->d2_flags & D64_D2_AMMO_RACK) ? 20000u : 10000u;
    return (sh->d2_flags & D64_D2_AMMO_RACK) ? 1998u : 999u;
}

static void add_sec_ammo(d64_ship_t *sh, uint8_t slot, uint8_t amt)
{
    uint8_t cap = sec_ammo_cap(sh, slot);
    uint16_t next = (uint16_t)sh->sec_ammo[slot] + (uint16_t)amt;
    sh->sec_ammo[slot] = (next > cap) ? cap : (uint8_t)next;
}

static void add_vulcan_ammo(d64_ship_t *sh, uint16_t amt)
{
    uint16_t cap = vulcan_ammo_cap(sh);
    uint32_t next = (uint32_t)sh->vulcan_ammo + (uint32_t)amt;
    sh->vulcan_ammo = (next > cap) ? cap : (uint16_t)next;
}

static void collect_item(const d64_level_view_t *lvl, d64_ship_t *sh, d64_item_t *it, unsigned p)
{
    unsigned kp;
    it->active = 0u;
    gs->items_collected++;

    if (it->ent_type == D64_ENT_HOSTAGE) {
        emit_sfx(D64_SFX_HOSTAGE, p, it->pos);
        sh->hostages_rescued++;
        gs->hostages_rescued++;
        sh->score += 1000u;
        d64_game_notify("HOSTAGE RESCUED!");
        return;
    }

    if (it->id == 23u || it->id == 25u)
        emit_sfx(D64_SFX_CLOAK, p, it->pos);
    else
        emit_sfx(D64_SFX_POWERUP, p, it->pos);

    sh->score += 250u;
    switch (it->id) {
    case 0u: /* Extra Life */
        if (sh->lives < 9u) sh->lives++;
        d64_game_notify("EXTRA LIFE!");
        break;
    case 1u: /* Energy */
    {
        static const char *k_e_msg[5] = {
            "ENERGY +18", "ENERGY +15", "ENERGY +12", "ENERGY +9", "ENERGY +6"
        };
        uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
        int16_t boost = (int16_t)(3 + 3 * (5 - (int)diff));
        sh->energy = (int16_t)(sh->energy + boost > 200 ? 200 : sh->energy + boost);
        d64_game_notify(k_e_msg[diff]);
        break;
    }
    case 2u: /* Shield Boost */
    {
        static const char *k_s_msg[5] = {
            "SHIELD BOOST +18", "SHIELD BOOST +15", "SHIELD BOOST +12", "SHIELD BOOST +9", "SHIELD BOOST +6"
        };
        uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
        int16_t boost = (int16_t)(3 + 3 * (5 - (int)diff));
        sh->shields = (int16_t)(sh->shields + boost > 200 ? 200 : sh->shields + boost);
        d64_game_notify(k_s_msg[diff]);
        break;
    }
    case 3u: /* Laser Upgrade */
        if (sh->laser_level < 4u) sh->laser_level++;
        d64_game_notify("LASER CANNON UPGRADED!");
        break;
    case 4u: /* Blue Key */
        sh->keys |= D64_KEY_BLUE;
        if (gs->match.mode == D64_MODE_COOP)
            for (kp = 0u; kp < gs->player_count; ++kp) gs->players[kp].keys |= D64_KEY_BLUE;
        d64_game_notify("BLUE KEY ACQUIRED!");
        break;
    case 5u: /* Red Key */
        sh->keys |= D64_KEY_RED;
        if (gs->match.mode == D64_MODE_COOP)
            for (kp = 0u; kp < gs->player_count; ++kp) gs->players[kp].keys |= D64_KEY_RED;
        d64_game_notify("RED KEY ACQUIRED!");
        break;
    case 6u: /* Gold Key */
        sh->keys |= D64_KEY_GOLD;
        if (gs->match.mode == D64_MODE_COOP)
            for (kp = 0u; kp < gs->player_count; ++kp) gs->players[kp].keys |= D64_KEY_GOLD;
        d64_game_notify("GOLD KEY ACQUIRED!");
        break;
    case 10u: /* Concussion x1 */
        add_sec_ammo(sh, D64_SEC_CONCUSSION, 1u);
        d64_game_notify("CONCUSSION MISSILE");
        break;
    case 11u: /* Concussion x4 */
        add_sec_ammo(sh, D64_SEC_CONCUSSION, 4u);
        d64_game_notify("CONCUSSION 4-PACK");
        break;
    case 12u: /* Quad Lasers */
        sh->quad_lasers = 1u;
        d64_game_notify("QUAD LASERS!");
        break;
    case 13u: /* Vulcan Cannon */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_VULCAN);
        add_vulcan_ammo(sh, 100u);
        sh->weapon = D64_WP_VULCAN;
        d64_game_notify("VULCAN CANNON!");
        break;
    case 14u: /* Spreadfire */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_SPREADFIRE);
        sh->weapon = D64_WP_SPREADFIRE;
        d64_game_notify("SPREADFIRE CANNON!");
        break;
    case 15u: /* Plasma */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_PLASMA);
        sh->weapon = D64_WP_PLASMA;
        d64_game_notify("PLASMA CANNON!");
        break;
    case 16u: /* Fusion */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_FUSION);
        sh->weapon = D64_WP_FUSION;
        d64_game_notify("FUSION CANNON!");
        break;
    case 17u: /* Proximity x4 */
        add_sec_ammo(sh, D64_SEC_PROX, 4u);
        d64_game_notify("PROXIMITY BOMBS!");
        break;
    case 18u: /* Homing x1 */
        add_sec_ammo(sh, D64_SEC_HOMING, 1u);
        sh->sec_weapon = D64_SEC_HOMING;
        d64_game_notify("HOMING MISSILE!");
        break;
    case 19u: /* Homing x4 */
        add_sec_ammo(sh, D64_SEC_HOMING, 4u);
        sh->sec_weapon = D64_SEC_HOMING;
        d64_game_notify("HOMING 4-PACK!");
        break;
    case 20u: /* Smart Missile */
        add_sec_ammo(sh, D64_SEC_SMART, 1u);
        sh->sec_weapon = D64_SEC_SMART;
        d64_game_notify("SMART MISSILE!");
        break;
    case 21u: /* Mega Missile */
        add_sec_ammo(sh, D64_SEC_MEGA, 1u);
        sh->sec_weapon = D64_SEC_MEGA;
        d64_game_notify("MEGA MISSILE!");
        break;
    case 22u: /* Vulcan Ammo */
        add_vulcan_ammo(sh, 50u);
        d64_game_notify("VULCAN AMMO +50");
        break;
    case 23u: /* Cloaking Device */
        sh->cloak_ticks = 900u;
        d64_game_notify("CLOAKING DEVICE!");
        break;
    case 25u: /* Invulnerability */
        sh->invuln_ticks = 600u;
        d64_game_notify("INVULNERABILITY!");
        break;
    /* Descent 2 powerups (docs/specs/d2-gameplay.md) */
    case 28u: /* Gauss Cannon */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_GAUSS);
        add_vulcan_ammo(sh, 100u);
        sh->weapon = D64_WP_GAUSS;
        d64_game_notify("GAUSS CANNON!");
        break;
    case 29u: /* Helix Cannon */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_HELIX);
        sh->weapon = D64_WP_HELIX;
        d64_game_notify("HELIX CANNON!");
        break;
    case 30u: /* Phoenix Cannon */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_PHOENIX);
        sh->weapon = D64_WP_PHOENIX;
        d64_game_notify("PHOENIX CANNON!");
        break;
    case 31u: /* Omega Cannon */
        sh->primary_mask |= (uint16_t)(1u << D64_WP_OMEGA);
        sh->omega_charge = 100u;
        sh->weapon = D64_WP_OMEGA;
        d64_game_notify("OMEGA CANNON!");
        break;
    case 32u: /* Super Laser L5-L6 */
        if (sh->laser_level < 5u) sh->laser_level = 5u;
        else if (sh->laser_level < 6u) sh->laser_level = 6u;
        sh->weapon = D64_WP_LASER;
        d64_game_notify("SUPER LASER!");
        break;
    case 33u: /* Full Map */
        if (lvl && lvl->loaded) {
            uint16_t s;
            for (s = 0u; s < lvl->hdr->nsegs && s < D64_MAX_SEGS; ++s)
                mark_seg_bit(s);
        }
        sh->score += 500u;
        d64_game_notify("FULL MAP!");
        break;
    case 34u: /* Energy-to-Shield Converter */
        sh->d2_flags |= D64_D2_CONVERTER;
        sh->score += 250u;
        d64_game_notify("ENERGY CONVERTER!");
        break;
    case 35u: /* Ammo Rack */
        sh->d2_flags |= D64_D2_AMMO_RACK;
        sh->score += 250u;
        d64_game_notify("AMMO RACK!");
        break;
    case 36u: /* Afterburner */
        sh->d2_flags |= D64_D2_AFTERBURNER;
        sh->afterburner_charge = 255u;
        sh->score += 250u;
        d64_game_notify("AFTERBURNER!");
        break;
    case 37u: /* Headlight */
        sh->d2_flags |= D64_D2_HEADLIGHT;
        if (sh->energy > 25)
            sh->d2_flags |= D64_D2_HEADLIGHT_ON;
        sh->score += 250u;
        d64_game_notify("HEADLIGHT!");
        break;
    case 38u: /* Flash Missile x1 */
        add_sec_ammo(sh, D64_SEC_FLASH, 1u);
        sh->sec_weapon = D64_SEC_FLASH;
        d64_game_notify("FLASH MISSILE!");
        break;
    case 39u: /* Flash Missile x4 */
        add_sec_ammo(sh, D64_SEC_FLASH, 4u);
        sh->sec_weapon = D64_SEC_FLASH;
        d64_game_notify("FLASH MISSILE 4-PACK!");
        break;
    case 40u: /* Guided Missile x1 */
        add_sec_ammo(sh, D64_SEC_GUIDED, 1u);
        sh->sec_weapon = D64_SEC_GUIDED;
        d64_game_notify("GUIDED MISSILE!");
        break;
    case 41u: /* Guided Missile x4 */
        add_sec_ammo(sh, D64_SEC_GUIDED, 4u);
        sh->sec_weapon = D64_SEC_GUIDED;
        d64_game_notify("GUIDED MISSILE 4-PACK!");
        break;
    case 42u: /* Smart Mine x4 */
        add_sec_ammo(sh, D64_SEC_SMART_MINE, 4u);
        sh->sec_weapon = D64_SEC_SMART_MINE;
        d64_game_notify("SMART MINES!");
        break;
    case 43u: /* Mercury Missile x1 */
        add_sec_ammo(sh, D64_SEC_MERCURY, 1u);
        sh->sec_weapon = D64_SEC_MERCURY;
        d64_game_notify("MERCURY MISSILE!");
        break;
    case 44u: /* Mercury Missile x4 */
        add_sec_ammo(sh, D64_SEC_MERCURY, 4u);
        sh->sec_weapon = D64_SEC_MERCURY;
        d64_game_notify("MERCURY MISSILE 4-PACK!");
        break;
    case 45u: /* Earthshaker Missile */
        add_sec_ammo(sh, D64_SEC_EARTHSHAKER, 1u);
        sh->sec_weapon = D64_SEC_EARTHSHAKER;
        d64_game_notify("EARTHSHAKER MISSILE!");
        break;
    default:
        sh->energy = (int16_t)(sh->energy + 15 > 200 ? 200 : sh->energy + 15);
        break;
    }
}

static void damage_player_impulse(unsigned victim, uint8_t attacker, int16_t dmg,
                                  d64_vec3 hit_dir, int do_kick)
{
    d64_ship_t *pl = &gs->players[victim];
    if (!pl->alive || pl->invuln_ticks > 0u)
        return;
    pl->shields = (int16_t)(pl->shields - dmg);
    pl->hits_taken++;
    pl->flash_ticks = 8u;
    emit_sfx(D64_SFX_DMG, victim, pl->pos);
    if (pl->shields <= 0) {
        pl->shields       = 0;
        pl->alive         = 0u;
        pl->deaths++;
        pl->respawn_ticks = D64_RESPAWN_TICKS;
        emit_sfx(D64_SFX_EXPLODE, victim, pl->pos);
        spawn_dropped_powerup(pl->seg, pl->pos, pl->vel, 2u,
                              gs->tick * 1664525u + (uint32_t)victim * 2654435761u + 53u);
        if (gs->match.mode == D64_MODE_SOLO) {
            if (pl->lives > 1u) {
                pl->lives--;
                d64_game_notify("SHIP DESTROYED! REDEPLOYING...");
            } else {
                pl->lives = 0u;
                gs->game_over = 1u;
                d64_game_notify("SHIP DESTROYED! GAME OVER");
            }
        }
        if (attacker < gs->player_count && attacker != victim) {
            gs->players[attacker].kills++;
            gs->players[attacker].score += 1000u;
            gs->pvp_frags++;
            if (gs->match.mode == D64_MODE_TEAM_ANARCHY)
                gs->team_score[gs->players[attacker].team & 1u]++;
            if (gs->match.frag_limit && gs->players[attacker].kills >= gs->match.frag_limit) {
                gs->match_over  = 1u;
                gs->winner_slot = attacker;
            }
        }
    } else if (do_kick) {
        int32_t k_dmg = dmg > 30 ? 30 : (dmg < 2 ? 2 : dmg);
        d64_fix kb = D64_I2F(k_dmg) >> 1;
        uint32_t rng = gs->tick * 1664525u + (uint32_t)victim * 1013904223u + (uint32_t)dmg * 2654435761u;
        int32_t k_scale = 36 + k_dmg * 3;
        pl->vel.x += d64_fix_mul(hit_dir.x, kb);
        pl->vel.y += d64_fix_mul(hit_dir.y, kb);
        pl->vel.z += d64_fix_mul(hit_dir.z, kb);
        pl->rotvel.x += ((rng & 1u) ? k_scale : -k_scale);
        pl->rotvel.y += (((rng >> 1) & 1u) ? k_scale : -k_scale);
        pl->rotvel.z += (((rng >> 2) & 1u) ? (k_scale >> 1) : -(k_scale >> 1));
    }
}

static void tick_player(const d64_level_view_t *lvl, unsigned p, const d64_input_t *in)
{
    d64_ship_t *sh = &gs->players[p];
    int32_t yaw_in = 0, pitch_in = 0, roll_in = 0;
    int32_t thrust_in = 0, strafe_x_in = 0, strafe_y_in = 0;
    int fire = 0, fire_sec = 0, do_flare = 0, hit_lava = 0;
    uint16_t btns = in ? in->buttons : 0u;
    uint16_t pressed = (uint16_t)(btns & (uint16_t)~sh->prev_buttons);
    uint16_t d, i;
    sh->prev_buttons = btns;

    if (!sh->alive) {
        if (sh->respawn_ticks > 0u) {
            sh->respawn_ticks--;
        } else if (gs->match.mode != D64_MODE_SOLO || sh->lives > 0u) {
            place_player_spawn(lvl, p, 1);
            d64_game_notify("SHIP REDEPLOYED");
        }
        return;
    }

    if (sh->invuln_ticks > 0u)  sh->invuln_ticks--;
    if (sh->cloak_ticks > 0u)   sh->cloak_ticks--;
    if (sh->lava_cd > 0u)       sh->lava_cd--;
    if (sh->bump_sfx_cd > 0u)   sh->bump_sfx_cd--;
    if (sh->fuel_sfx_cd > 0u)   sh->fuel_sfx_cd--;
    if (sh->fusion_sfx_cd > 0u) sh->fusion_sfx_cd--;

    if (gs->demo_mode) {
        thrust_in = 64;
        yaw_in    = ((gs->tick / 30u) & 1u) ? 16 : -16;
        pitch_in  = ((gs->tick / 45u) & 1u) ? 8 : -8;
        roll_in   = (p == 1u) ? 24 : 0;
        fire      = (gs->tick > 10u && (gs->tick % 15u) == 0u);
    } else if (in) {
        yaw_in      = in->yaw;
        pitch_in    = in->pitch;
        roll_in     = in->roll;
        thrust_in   = in->thrust;
        strafe_x_in = in->strafe_x;
        strafe_y_in = in->strafe_y;
        fire        = (in->buttons & D64_BTN_Z) != 0u;
        fire_sec    = (in->buttons & D64_BTN_R) != 0u;
        do_flare    = ((in->buttons & D64_BTN_L) != 0u) && ((in->buttons & D64_BTN_B) != 0u);
        if (pressed & D64_BTN_D_RIGHT) {
            uint8_t prev = sh->weapon;
            cycle_primary_weapon(sh, 1);
            if (sh->weapon != prev) emit_sfx(D64_SFX_WPN_SW, p, sh->pos);
        }
        if (pressed & D64_BTN_D_LEFT) {
            uint8_t prev = sh->weapon;
            cycle_primary_weapon(sh, -1);
            if (sh->weapon != prev) emit_sfx(D64_SFX_WPN_SW, p, sh->pos);
        }
        if (pressed & D64_BTN_D_UP) {
            uint8_t prev = sh->sec_weapon;
            cycle_secondary_weapon(sh, 1);
            if (sh->sec_weapon != prev) emit_sfx(D64_SFX_WPN_SW, p, sh->pos);
        }
        if (pressed & D64_BTN_D_DOWN) {
            uint8_t prev = sh->sec_weapon;
            cycle_secondary_weapon(sh, -1);
            if (sh->sec_weapon != prev) emit_sfx(D64_SFX_WPN_SW, p, sh->pos);
        }
    }

    /* Descent 2 Ship Systems: Afterburner, Headlight, Converter, Omega capacitor recharge. */
    sh->ab_active = 0u;
    if ((sh->d2_flags & D64_D2_AFTERBURNER) && !gs->demo_mode && in) {
        int want_ab = ((btns & D64_BTN_L) != 0u) &&
                      (thrust_in > 0 || (btns & D64_BTN_Z) != 0u || (btns & D64_BTN_C_UP) != 0u);
        if (want_ab && sh->afterburner_charge > 0u) {
            sh->ab_active = 1u;
            sh->afterburner_charge = (sh->afterburner_charge > 3u)
                                         ? (uint8_t)(sh->afterburner_charge - 3u) : 0u;
            roll_in = 0; /* Suppress left-roll while boosting straight forward */
        } else if (!want_ab && sh->afterburner_charge < 255u && sh->energy > 10) {
            sh->afterburner_charge++;
            sh->ab_en_accum++;
            if (sh->ab_en_accum >= 3u) {
                sh->ab_en_accum = 0u;
                sh->energy--;
            }
        }
    }
    if (sh->d2_flags & D64_D2_HEADLIGHT_ON) {
        if (sh->energy <= 10) {
            sh->d2_flags &= (uint8_t)~D64_D2_HEADLIGHT_ON;
            sh->hl_tick = 0u;
        } else {
            sh->hl_tick++;
            if (sh->hl_tick >= 60u) {
                sh->hl_tick = 0u;
                sh->energy--;
            }
        }
    }
    if ((sh->d2_flags & D64_D2_CONVERTER) && !gs->demo_mode && in &&
        ((btns & D64_BTN_L) != 0u) && ((btns & D64_BTN_C_DOWN) != 0u)) {
        (void)d64_game_use_converter(p, 1);
    }
    if (sh->omega_charge < 100u && !(sh->weapon == D64_WP_OMEGA && fire) && sh->energy > 1) {
        sh->omega_charge = (sh->omega_charge + 3u > 100u) ? 100u : (uint8_t)(sh->omega_charge + 3u);
        if ((gs->tick % 3u) == 0u)
            sh->energy--;
    }

    {
        uint32_t prev_hits = gs->wall_hits;
        d64_fix pre_spd = d64_vec3_len(sh->vel);
        d64_cross_log_t cross;
        uint8_t ci;
        cross.count = 0u;
        step_ship_motion(lvl, sh, pitch_in, yaw_in, roll_in,
                         thrust_in, strafe_x_in, strafe_y_in,
                         gs->tick, &gs->wall_hits, &hit_lava, &cross);
        if (gs->wall_hits > prev_hits && pre_spd > D64_I2F(12) && sh->bump_sfx_cd == 0u) {
            emit_sfx(D64_SFX_BUMP, p, sh->pos);
            sh->bump_sfx_cd = 10u;
        }
        for (ci = 0u; ci < cross.count; ++ci)
            fire_flythrough_triggers(lvl, cross.seg[ci], cross.side[ci], p, sh->pos, 1);
    }
    mark_seg_neighborhood(lvl, sh->seg);

    /* Forcefield shock & Lava wall contact damage (4 shields every 10 ticks). */
    if ((hit_lava & 2) && sh->lava_cd == 0u) {
        sh->lava_cd = 10u;
        damage_player_impulse(p, SHOT_OWNER_ROBOT, 4, (d64_vec3){ 0, 0, 0 }, 0);
        spawn_fx_ex(sh->pos, sh->seg, 6u, 5u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
        emit_sfx(D64_SFX_HIT, p, sh->pos);
        if (!gs->demo_mode)
            d64_game_notify("FORCEFIELD ACTIVE!");
    } else if ((hit_lava & 1) && sh->lava_cd == 0u) {
        sh->lava_cd = 10u;
        damage_player_impulse(p, SHOT_OWNER_ROBOT, 4, (d64_vec3){ 0, 0, 0 }, 0);
        emit_sfx(D64_SFX_HIT, p, sh->pos);
    }

    /* Energy / Fuel Center recharge! */
    if (lvl && lvl->loaded && sh->seg < lvl->hdr->nsegs &&
        (lvl->segs[sh->seg].flags & D64_SEG_FLAG_FUELCEN) && sh->energy < 100) {
        if (sh->fuel_sfx_cd == 0u) {
            emit_sfx(D64_SFX_FUEL, p, sh->pos);
            sh->fuel_sfx_cd = 18u;
        }
        if ((gs->tick & 1u) == 0u) {
            sh->energy = (int16_t)(sh->energy + 2 > 100 ? 100 : sh->energy + 2);
            if ((gs->tick % 20u) == 0u)
                d64_game_notify("RECHARGING ENERGY");
        }
    }

    if (sh->fire_cd > 0u)     sh->fire_cd--;
    if (sh->sec_cd > 0u)      sh->sec_cd--;
    if (sh->flare_cd > 0u)    sh->flare_cd--;
    if (sh->flash_ticks > 0u) sh->flash_ticks--;

    /* Primary weapon: hold-to-charge Fusion Cannon vs instant-fire Laser/Vulcan/Spread/Plasma. */
    if (sh->weapon == D64_WP_FUSION) {
        if (fire && sh->fire_cd == 0u) {
            if (sh->energy >= 2 || sh->fusion_charge > 0u) {
                if (sh->fusion_sfx_cd == 0u) {
                    emit_sfx(D64_SFX_FUSION_CHG, p, sh->pos);
                    sh->fusion_sfx_cd = 16u;
                }
                if (sh->fusion_charge < 90u)
                    sh->fusion_charge++;
                if (sh->fusion_charge > 20u && gs->shake_ticks < 2u)
                    gs->shake_ticks = 2u;
                if (sh->fusion_charge > 60u) {
                    if ((sh->fusion_charge < 90u && ((sh->fusion_charge - 61u) % 15u) == 0u) ||
                        (sh->fusion_charge >= 90u && (gs->tick % 15u) == 0u)) {
                        damage_player_impulse(p, SHOT_OWNER_ROBOT, 3, (d64_vec3){ 0, 0, 0 }, 0);
                        d64_game_notify("FUSION OVERLOAD!");
                    }
                }
                if (gs->demo_mode && sh->fusion_charge >= 60u)
                    fire_fusion_release(lvl, sh, p);
            }
        } else if (!fire && sh->fusion_charge > 0u) {
            fire_fusion_release(lvl, sh, p);
        } else {
            sh->fusion_sfx_cd = 0u;
        }
    } else {
        sh->fusion_charge = 0u;
        sh->fusion_sfx_cd = 0u;
        if (fire && sh->fire_cd == 0u)
            fire_primary(lvl, sh, p);
    }

    if (fire_sec && sh->sec_cd == 0u)
        fire_secondary(lvl, sh, p);
    if (do_flare && sh->flare_cd == 0u)
        fire_flare(sh, p);

    /* Auto-open unlocked non-hidden WALL_DOOR (and notify on locked/reactor doors) when bumped up close. */
    for (d = 0u; d < gs->ndoors; ++d) {
        d64_door_t *dr = &gs->doors[d];
        int32_t dx, dy, dz, d2;
        if (dr->d2_flags & D64_DOOR_FLAG_HIDDEN)
            continue;
        dx = D64_F2I(sh->pos.x) - dr->center[0];
        dy = D64_F2I(sh->pos.y) - dr->center[1];
        dz = D64_F2I(sh->pos.z) - dr->center[2];
        d2 = dx * dx + dy * dy + dz * dz;
        if ((dr->wall_type == D64_WALL_DOOR ||
             (dr->wall_type == D64_WALL_CLOSED && (dr->key_flags & D64_DOOR_FLAG_REACTOR))) &&
            (dr->state == 0u || dr->state == 3u) && d2 < 12 * 12)
            (void)try_open_door(dr, sh, p);
    }

    /* Powerups & hostages. */
    for (i = 0u; i < gs->nitems; ++i) {
        d64_item_t *it = &gs->items[i];
        int32_t dx, dy, dz;
        if (!it->active) continue;
        dx = D64_F2I(sh->pos.x - it->pos.x);
        dy = D64_F2I(sh->pos.y - it->pos.y);
        dz = D64_F2I(sh->pos.z - it->pos.z);
        if (dx * dx + dy * dy + dz * dz < 11 * 11)
            collect_item(lvl, sh, it, p);
    }
}

static void boss_gate_helper(const d64_level_view_t *lvl, const d64_robot_t *boss);
static void apply_splash_ex(const d64_level_view_t *lvl, uint8_t owner, uint8_t src_rob_type,
                            d64_vec3 center, uint16_t seg, int32_t radius, int16_t max_dmg);

static void robot_set_anim(d64_robot_t *r, uint8_t st, uint8_t hold)
{
    if (r->anim_state != st) {
        r->anim_prev  = r->anim_state;
        r->anim_state = st;
        r->anim_t     = 0u;
    }
    if (hold > r->anim_hold)
        r->anim_hold = hold;
}

static void damage_robot_ex(const d64_level_view_t *lvl, d64_robot_t *bot,
                            uint8_t attacker, int16_t dmg, int is_matter)
{
    uint16_t att_seg;
    if (!bot->active)
        return;
    /* Guide-Bot is friendly and immune to player shots. */
    if ((bot->d2_flags & D64_ROB_D2_COMPANION) && attacker < gs->player_count)
        return;
    att_seg = (attacker < gs->player_count) ? gs->players[attacker].seg : bot->seg;
    bot->hp = (int16_t)(bot->hp - dmg);
    bot->flash_ticks = bot->is_boss ? 60u : 24u;
    if (bot->hp > 0) {
        emit_sfx(D64_SFX_HIT, attacker, bot->pos);
        if (bot->ent_type != D64_ENT_REACTOR)
            robot_set_anim(bot, D64_AS_FLINCH, 7u);
    }

    /* Taking damage immediately maximizes awareness and alerts siblings within <= 2 open-portal hops. */
    if (bot->ent_type != D64_ENT_REACTOR) {
        if (attacker < gs->player_count)
            bot->still_guard = 0u;
        bot->awareness     = 3u;
        bot->aware_decay   = 300u;
        bot->last_seen_seg = att_seg;
        alert_robots_by_hops(lvl, bot->seg, bot->pos, 2u, 0, 2u, att_seg);
    }

    if (bot->hp <= 0) {
        uint16_t bot_idx = (uint16_t)(bot - gs->robots);
        int is_big = (bot->ent_type == D64_ENT_REACTOR || bot->is_boss);
        uint16_t dead_seg = bot->seg;
        d64_vec3 dead_pos = bot->pos;
        uint16_t dead_last_seg = bot->last_seen_seg;
        bot->active   = 0u;
        bot->ai_state = D64_AI_DEAD;
        if (!is_big)
            emit_sfx(D64_SFX_EXPLODE, attacker, dead_pos);
        spawn_fx_ex(dead_pos, dead_seg, 14u, is_big ? 18u : 12u, D64_SPR_EXPLOSION, 0u);
        spawn_robot_debris(bot, gs->tick * 1664525u + (uint32_t)bot_idx * 1013904223u + 17u);
        alert_robots_by_hops(lvl, dead_seg, dead_pos, 3u, 90, 1u, att_seg);
        if (attacker < gs->player_count) {
            gs->players[attacker].kills++;
            gs->players[attacker].score += bot->score_value ? (uint32_t)bot->score_value : (is_big ? 5000u : 500u);
        }
        /* Thief-Bot drops all stolen items back into the mine upon destruction! */
        if ((bot->d2_flags & D64_ROB_D2_THIEF) && gs->thief_stolen_count > 0u) {
            uint8_t si;
            for (si = 0u; si < gs->thief_stolen_count && si < 8u; ++si) {
                spawn_dropped_powerup(dead_seg, dead_pos, bot->vel, gs->thief_stolen[si],
                                      gs->tick * 1664525u + (uint32_t)si * 40503u + 131u);
            }
            gs->thief_stolen_count = 0u;
            d64_game_notify("THIEF DESTROYED! ITEMS DROPPED!");
        }
        if (bot->contains_type == D64_ENT_POWERUP && bot->contains_prob > 0u) {
            uint32_t roll = (gs->tick * 1103515245u + (uint32_t)bot_idx * 12345u) & 15u;
            if (bot->explicit_contains || roll < (uint32_t)bot->contains_prob) {
                uint8_t max_c = (bot->contains_count > 1u && bot->contains_count <= 4u)
                                    ? bot->contains_count : 1u;
                uint8_t ndrop = max_c;
                uint8_t di;
                if (!bot->explicit_contains && max_c > 1u) {
                    uint32_t c_rng = gs->tick * 1664525u + (uint32_t)bot_idx * 40503u + 31u;
                    ndrop = (uint8_t)(1u + ((c_rng >> 16) % (uint32_t)max_c));
                }
                for (di = 0u; di < ndrop; ++di) {
                    spawn_dropped_powerup(dead_seg, dead_pos, bot->vel, bot->contains_id,
                                          gs->tick * 1664525u + (uint32_t)bot_idx * 2654435761u +
                                          (uint32_t)di * 40503u + 97u);
                }
            }
        } else if (bot->contains_type == D64_ENT_ROBOT) {
            /* Spider mini-spawn: spawn up to 2 fast mini-spiders into free robots[] slots. */
            const d64_robot_bank_t *rb = d64_res_robot_defs();
            uint32_t rob_cnt = (rb && rb->loaded && rb->hdr) ? rb->hdr->count : D64_ROB_COUNT;
            uint8_t nspawn = (bot->contains_count > 0u && bot->contains_count <= 2u) ? bot->contains_count : 2u;
            uint8_t mtype  = (bot->contains_id < rob_cnt) ? bot->contains_id : 14u;
            uint8_t s;
            for (s = 0u; s < nspawn; ++s) {
                uint16_t k;
                for (k = 0u; k < D64_MAX_ROBOTS; ++k) {
                    if (!gs->robots[k].active) {
                        d64_vec3 mpos = {
                            dead_pos.x + (s == 0u ? D64_I2F(3) : -D64_I2F(3)),
                            dead_pos.y,
                            dead_pos.z + (s == 0u ? D64_I2F(2) : -D64_I2F(2))
                        };
                        if (k >= gs->nrobots)
                            gs->nrobots = (uint16_t)(k + 1u);
                        init_robot_from_def(&gs->robots[k], D64_ENT_ROBOT, mtype, 0u,
                                            0u, 0u, 0u, dead_seg, mpos, bot->fwd,
                                            (d64_vec3){ 0, D64_FIX_ONE, 0 }, k);
                        gs->robots[k].hp            = 15;
                        gs->robots[k].max_hp        = 15;
                        gs->robots[k].radius        = 3u;
                        gs->robots[k].contains_type = 0u;
                        gs->robots[k].awareness     = 2u;
                        gs->robots[k].aware_decay   = 300u;
                        gs->robots[k].last_seen_seg = dead_last_seg;
                        break;
                    }
                }
            }
        }
        if (is_big) {
            if (bot->is_boss)
                gs->robots_destroyed++;
            trigger_reactor_destruction(dead_pos, dead_seg, attacker);
        } else {
            gs->robots_destroyed++;
        }
        if (bot->badass > 0u) {
            int32_t brad = (int32_t)bot->badass * 2 + 10;
            int16_t bdmg = (int16_t)((int32_t)bot->badass * 2);
            apply_splash_ex(lvl, SHOT_OWNER_ROBOT, bot->type, dead_pos, dead_seg, brad, bdmg);
        }
        /* D2 smart_blobs (high nibble of energy_blobs): release homing W29 blobs on death! */
        {
            uint8_t sb_cnt = (uint8_t)((bot->energy_blobs >> 4) & 0x0fu);
            if (sb_cnt > 0u) {
                const d64_weapon_bank_t *wb = d64_res_weapons();
                const d64_wpn_def_t *cwd = wpn_def(wb, 29u);
                uint8_t bdiff = gs->difficulty > 4u ? 4u : gs->difficulty;
                int16_t bdmg = (cwd && cwd->damage[bdiff] > 0u) ? (int16_t)cwd->damage[bdiff] : 11;
                int32_t bspd = (cwd && cwd->speed[bdiff] > 0u && cwd->speed[bdiff] <= 120u)
                                   ? (int32_t)cwd->speed[bdiff] : 90;
                uint32_t seed = gs->tick * 1664525u + (uint32_t)bot_idx * 40503u + 193u;
                uint8_t sb;
                if (sb_cnt > 6u) sb_cnt = 6u;
                for (sb = 0u; sb < sb_cnt; ++sb) {
                    d64_vec3 bdir = rand_unit_dir(&seed);
                    d64_vec3 bpos = {
                        dead_pos.x + (bdir.x << 1),
                        dead_pos.y + (bdir.y << 1),
                        dead_pos.z + (bdir.z << 1)
                    };
                    d64_shot_t *bs = spawn_shot_ex(SHOT_OWNER_ROBOT, D64_SHOT_SMART_PLASMA, 29u,
                                                   bpos, bdir, dead_seg, bdmg, D64_I2F(bspd),
                                                   90u, 0u, 1u);
                    if (bs) bs->src_rob_type = bot->type;
                }
            }
        }
        return;
    }

    /* D2 energy_blobs (low nibble): ALL robots with energy_blobs > 0 release W29 blobs on energy hits! */
    if (!is_matter && attacker < gs->player_count && (bot->energy_blobs & 0x0fu) > 0u) {
        uint32_t seed = gs->tick * 1664525u + (uint32_t)bot->seg * 40503u + (uint32_t)dmg * 7919u + 71u;
        if ((seed & 1u) == 0u || bot->is_boss) {
            const d64_weapon_bank_t *wb = d64_res_weapons();
            const d64_wpn_def_t *cwd = wpn_def(wb, 29u);
            uint8_t bdiff = gs->difficulty > 4u ? 4u : gs->difficulty;
            int16_t bdmg = (cwd && cwd->damage[bdiff] > 0u) ? (int16_t)cwd->damage[bdiff] : 11;
            int32_t bspd = (cwd && cwd->speed[bdiff] > 0u && cwd->speed[bdiff] <= 120u)
                               ? (int32_t)cwd->speed[bdiff] : 90;
            uint8_t eb_max = (uint8_t)(bot->energy_blobs & 0x0fu);
            uint8_t nrel = (eb_max >= 2u && ((seed >> 8) & 1u)) ? 2u : 1u;
            uint8_t eb;
            for (eb = 0u; eb < nrel; ++eb) {
                d64_vec3 bdir = rand_unit_dir(&seed);
                d64_shot_t *bs = spawn_shot_ex(SHOT_OWNER_ROBOT, D64_SHOT_SMART_PLASMA, 29u,
                                               bot->pos, bdir, bot->seg, bdmg, D64_I2F(bspd),
                                               90u, 0u, 1u);
                if (bs) bs->src_rob_type = bot->type;
            }
        }
    }

    /* Boss decloak on hit, D2 energy/matter gating, & burst-damage teleport. */
    if (bot->is_boss) {
        bot->cloak_type = 0u;
        if (bot->boss_cloak_timer < 60u)
            bot->boss_cloak_timer = 60u;
        if (bot->boss_flag >= 21u && bot->boss_flag <= 26u && bot->boss_gate_cd == 0u) {
            static const uint8_t k_spews_energy[6] = { 1u, 1u, 0u, 1u, 0u, 1u };
            static const uint8_t k_spews_matter[6] = { 0u, 0u, 1u, 1u, 1u, 1u };
            static const uint8_t k_spew_more[6]    = { 0u, 1u, 0u, 0u, 0u, 0u };
            uint8_t bidx = (uint8_t)(bot->boss_flag - 21u);
            if (is_matter ? k_spews_matter[bidx] : k_spews_energy[bidx]) {
                boss_gate_helper(lvl, bot);
                if (k_spew_more[bidx] && (gs->tick & 1u))
                    boss_gate_helper(lvl, bot);
                bot->boss_gate_cd = 150u;
            }
        }
        if (dmg > 0)
            bot->boss_hit_accum = (uint16_t)(bot->boss_hit_accum + (uint16_t)dmg);
        if (bot->boss_hit_accum >= 120u && bot->boss_tp_cd == 0u && lvl && lvl->loaded) {
            uint16_t tp_seg = bfs_find_teleport_seg(lvl, bot->seg,
                                                    gs->tick * 2654435761u + (uint32_t)bot->seg * 40503u + 17u);
            bot->boss_hit_accum = 0u;
            bot->boss_tp_cd     = 90u;
            spawn_fx(bot->pos, bot->seg, 14u, 16u);
            emit_sfx(D64_SFX_ALARM, SHOT_OWNER_ROBOT, bot->pos);
            if (tp_seg < lvl->hdr->nsegs && tp_seg != bot->seg) {
                bot->seg      = tp_seg;
                bot->pos.x    = D64_I2F(lvl->segs[tp_seg].sphere_center[0]);
                bot->pos.y    = D64_I2F(lvl->segs[tp_seg].sphere_center[1]);
                bot->pos.z    = D64_I2F(lvl->segs[tp_seg].sphere_center[2]);
                bot->vel      = (d64_vec3){ 0, 0, 0 };
                bot->path_seg = 0xffffu;
                bot->path_cd  = 0u;
                spawn_fx(bot->pos, bot->seg, 14u, 16u);
            }
        }
    }
}

static int check_break_panels(const d64_level_view_t *lvl, uint16_t seg,
                              d64_vec3 hit_pos, int32_t radius_u, uint8_t attacker)
{
    uint16_t pi, np;
    int64_t r2;
    int broken = 0;
    if (!lvl || !lvl->loaded || !lvl->panels || lvl->hdr->npanels == 0u)
        return 0;
    np = lvl->hdr->npanels > D64_MAX_PANELS ? D64_MAX_PANELS : lvl->hdr->npanels;
    r2 = (int64_t)radius_u * (int64_t)radius_u;
    for (pi = 0u; pi < np; ++pi) {
        const d64_panel_t *p;
        int32_t dx, dy, dz;
        int64_t d2;
        if (d64_panel_is_broken(gs, pi))
            continue;
        /* Never break/trigger shootable switches via explosion splash; require direct weapon hits. */
        if (lvl->triggers && lvl->hdr->ntriggers > 0u) {
            uint16_t ti, nt = lvl->hdr->ntriggers > D64_MAX_TRIGGERS ? D64_MAX_TRIGGERS : lvl->hdr->ntriggers;
            int is_sw = 0;
            for (ti = 0u; ti < nt; ++ti) {
                if ((lvl->triggers[ti].flags & D64_TFLAG_SHOOTABLE) &&
                    lvl->triggers[ti].src_panel_idx == pi) {
                    is_sw = 1;
                    break;
                }
            }
            if (is_sw)
                continue;
        }
        p = &lvl->panels[pi];
        dx = D64_F2I(hit_pos.x) - (int32_t)p->center[0];
        dy = D64_F2I(hit_pos.y) - (int32_t)p->center[1];
        dz = D64_F2I(hit_pos.z) - (int32_t)p->center[2];
        d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
        if ((p->seg == seg && d2 <= 16LL * 16LL) || d2 <= r2) {
            d64_panel_set_broken(gs, pi);
            spawn_fx(hit_pos, p->seg, 12u, 14u);
            emit_sfx(D64_SFX_MONITOR, attacker, hit_pos);
            if (attacker < gs->player_count)
                gs->players[attacker].score += 100u;
            broken++;
        }
    }
    return broken;
}

static void apply_splash_ex(const d64_level_view_t *lvl, uint8_t owner, uint8_t src_rob_type,
                            d64_vec3 center, uint16_t seg, int32_t radius, int16_t max_dmg)
{
    int64_t r2;
    uint16_t i;
    unsigned p;
    int is_d2;
    if (radius <= 0 || max_dmg <= 0)
        return;
    r2 = (int64_t)radius * (int64_t)radius;
    is_d2 = (d64_res_manifest()->flags & D64_GAME_FLAG_D2) != 0u;
    check_break_panels(lvl, seg, center, 20, owner);
    alert_robots_by_hops(lvl, seg, center, 3u, 90, 1u,
                         (owner < gs->player_count) ? gs->players[owner].seg : seg);

    /* Apply linear-falloff LOS splash to all eligible robots (players hurt all; robots hurt other types). */
    for (i = 0u; i < gs->nrobots; ++i) {
        d64_robot_t *bot = &gs->robots[i];
        int32_t dx, dy, dz, dist;
        int64_t d2;
        int32_t dval;
        if (!bot->active || (bot->d2_flags & D64_ROB_D2_COMPANION))
            continue;
        if (owner == SHOT_OWNER_ROBOT && src_rob_type != 0xffu && bot->type == src_rob_type)
            continue;
        dx = D64_F2I(center.x - bot->pos.x);
        dy = D64_F2I(center.y - bot->pos.y);
        dz = D64_F2I(center.z - bot->pos.z);
        d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
        if (d2 >= r2)
            continue;
        dist = (int32_t)d64_isqrt64((uint64_t)d2);
        if (dist >= radius)
            continue;
        if (!d64_los_clear(lvl, gs, seg, center, bot->seg, bot->pos))
            continue;
        dval = ((int32_t)max_dmg * (radius - dist)) / radius;
        if (dval < 1)
            dval = 1;
        if (bot->boss_flag == 23u)
            dval /= 4;
        if (dval > 0)
            damage_robot_ex(lvl, bot, owner, (int16_t)dval, 1);
    }

    /* Apply linear-falloff LOS splash to all eligible players (including player self-damage). */
    for (p = 0u; p < gs->player_count; ++p) {
        d64_ship_t *pl = &gs->players[p];
        int32_t dx, dy, dz, dist;
        int64_t d2;
        int32_t dval;
        if (!pl->alive)
            continue;
        if (owner < gs->player_count && p != owner) {
            if (gs->match.mode == D64_MODE_COOP && !(gs->match.flags & D64_MATCH_FRIENDLY_FIRE))
                continue;
            if (gs->match.mode == D64_MODE_TEAM_ANARCHY &&
                pl->team == gs->players[owner].team)
                continue;
        }
        if (owner == p && pl->invuln_ticks > 0u)
            continue;
        dx = D64_F2I(pl->pos.x - center.x);
        dy = D64_F2I(pl->pos.y - center.y);
        dz = D64_F2I(pl->pos.z - center.z);
        d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
        if (d2 >= r2)
            continue;
        dist = (int32_t)d64_isqrt64((uint64_t)d2);
        if (dist >= radius)
            continue;
        if (!d64_los_clear(lvl, gs, seg, center, pl->seg, pl->pos))
            continue;
        dval = ((int32_t)max_dmg * (radius - dist)) / radius;
        if (dval < 1)
            dval = 1;
        if (owner == p && is_d2 && gs->difficulty == 0u)
            dval /= 4;
        if (dval <= 0)
            continue;
        {
            d64_vec3 dir = d64_vec3_norm((d64_vec3){
                pl->pos.x - center.x, pl->pos.y - center.y, pl->pos.z - center.z
            });
            damage_player_impulse(p, owner, (int16_t)dval, dir, 1);
        }
    }
}

static uint8_t pick_matcen_robot_type(const d64_matcen_t *mc)
{
    static const uint8_t k_mc_wave[5] = { 2u, 3u, 3u, 4u, 5u };
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    uint32_t rob_cnt = (rb && rb->loaded && rb->hdr) ? rb->hdr->count : D64_ROB_COUNT;
    uint8_t list[64];
    uint8_t n = 0u, b;
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    uint8_t wave = k_mc_wave[diff];
    uint8_t idx;
    if (rob_cnt > 64u)
        rob_cnt = 64u;
    for (b = 0u; b < (uint8_t)rob_cnt; ++b) {
        uint32_t bit = (b < 32u) ? (mc->robot_flags & (1u << b))
                                 : (mc->robot_flags_hi & (1u << (b - 32u)));
        if (bit)
            list[n++] = b;
    }
    if (n == 0u)
        return mc->robot_type;
    idx = (wave >= mc->remaining) ? (uint8_t)(wave - mc->remaining) : 0u;
    return list[idx % n];
}

static void tick_debris(const d64_level_view_t *lvl)
{
    unsigned i;
    for (i = 0u; i < D64_MAX_DEBRIS; ++i) {
        d64_debris_t *d = &gs->debris[i];
        d64_vec3 prev;
        if (!d->active)
            continue;
        if (d->ttl <= 1u) {
            d->ttl = 0u;
            d->active = 0u;
            continue;
        }
        d->ttl--;
        prev = d->pos;
        d->pos.x += d->vel.x / (int32_t)D64_TICK_HZ;
        d->pos.y += d->vel.y / (int32_t)D64_TICK_HZ;
        d->pos.z += d->vel.z / (int32_t)D64_TICK_HZ;
        d->seg = track_segment(lvl, d->seg, d->pos);
        (void)collide_sphere_segment(lvl, d->seg, prev, &d->pos, &d->vel, D64_I2F(2), 12, NULL, NULL);
        d->seg = track_segment(lvl, d->seg, d->pos);
        d64_mat3_rotate_local(&d->orient, d->rotvel.x, d->rotvel.y, d->rotvel.z);
        if ((d->ttl % 6u) == 0u)
            spawn_fx(d->pos, d->seg, 8u, 5u);
    }
}

static void tick_items(const d64_level_view_t *lvl)
{
    uint16_t i;
    for (i = 0u; i < gs->nitems; ++i) {
        d64_item_t *it = &gs->items[i];
        d64_vec3 prev;
        if (!it->active)
            continue;
        if (it->vel.x == 0 && it->vel.y == 0 && it->vel.z == 0)
            continue;
        prev = it->pos;
        it->pos.x += it->vel.x / (int32_t)D64_TICK_HZ;
        it->pos.y += it->vel.y / (int32_t)D64_TICK_HZ;
        it->pos.z += it->vel.z / (int32_t)D64_TICK_HZ;
        it->seg = track_segment(lvl, it->seg, it->pos);
        (void)collide_sphere_segment(lvl, it->seg, prev, &it->pos, &it->vel, D64_I2F(3), 12, NULL, NULL);
        it->seg = track_segment(lvl, it->seg, it->pos);
        it->vel.x -= it->vel.x >> 5;
        it->vel.y -= it->vel.y >> 5;
        it->vel.z -= it->vel.z >> 5;
        if (d64_fix_abs(it->vel.x) < 4096) it->vel.x = 0;
        if (d64_fix_abs(it->vel.y) < 4096) it->vel.y = 0;
        if (d64_fix_abs(it->vel.z) < 4096) it->vel.z = 0;
    }
}

static void tick_fx_and_matcens(const d64_level_view_t *lvl)
{
    unsigned i;
    int spawn_bots = (gs->match.mode == D64_MODE_SOLO || gs->match.mode == D64_MODE_COOP ||
                      (gs->match.flags & D64_MATCH_ROBOTS));

    for (i = 0u; i < D64_MAX_FX; ++i) {
        if (gs->fx[i].active) {
            if (gs->fx[i].ttl <= 1u)
                gs->fx[i].active = 0u;
            else
                gs->fx[i].ttl--;
        }
    }

    for (i = 0u; i < D64_MAX_DECALS; ++i) {
        if (gs->decals[i].active) {
            if (gs->decals[i].ttl <= 1u)
                gs->decals[i].active = 0u;
            else
                gs->decals[i].ttl--;
        }
    }

    if (!spawn_bots || !lvl || !lvl->loaded)
        return;

    for (i = 0u; i < gs->nmatcens; ++i) {
        d64_matcen_t *mc = &gs->matcens[i];
        if (mc->cooldown > 0u)
            mc->cooldown--;
        if (!mc->active || mc->remaining == 0u)
            continue;
        if (mc->timer > 0u) {
            mc->timer--;
            continue;
        }
        if (mc->seg < lvl->hdr->nsegs) {
            uint16_t k;
            uint8_t rtype = pick_matcen_robot_type(mc);
            d64_vec3 mpos = {
                D64_I2F(lvl->segs[mc->seg].sphere_center[0]),
                D64_I2F(lvl->segs[mc->seg].sphere_center[1]),
                D64_I2F(lvl->segs[mc->seg].sphere_center[2])
            };
            for (k = 0u; k < D64_MAX_ROBOTS; ++k) {
                if (!gs->robots[k].active) {
                    if (k >= gs->nrobots)
                        gs->nrobots = (uint16_t)(k + 1u);
                    init_robot_from_def(&gs->robots[k], D64_ENT_ROBOT, rtype, 0u,
                                        0u, 0u, 0u, mc->seg, mpos, (d64_vec3){ 0, 0, D64_FIX_ONE },
                                        (d64_vec3){ 0, D64_FIX_ONE, 0 }, k);
                    spawn_fx(mpos, mc->seg, 12u, 10u);
                    emit_sfx(D64_SFX_MATCEN, SHOT_OWNER_ROBOT, mpos);
                    break;
                }
            }
        }
        mc->remaining--;
        if (mc->remaining == 0u) {
            mc->active   = 0u;
            mc->cooldown = 150u; /* 5.0 s post-wave cooldown */
        } else {
            static const uint16_t k_mc_cadence[5] = { 90u, 75u, 60u, 54u, 48u };
            uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
            mc->timer = k_mc_cadence[diff];
        }
    }
}

static int step_robot_motion_ex(const d64_level_view_t *lvl, d64_robot_t *r,
                                const d64_rob_def_t *def, d64_cross_log_t *cross_out)
{
    d64_fix r_rad = D64_I2F(r->radius >= 3u ? r->radius : 6u);
    int32_t retain = (def && def->mass <= 1u && def->max_speed[0] >= 35u) ? 250 : 238;
    d64_vec3 rem;
    int iter, bumped = 0;

    /* Per-tick exponential linear drag (238/256 standard, 250/256 light low-drag). */
    r->vel.x = (d64_fix)(((int64_t)r->vel.x * retain) / 256);
    r->vel.y = (d64_fix)(((int64_t)r->vel.y * retain) / 256);
    r->vel.z = (d64_fix)(((int64_t)r->vel.z * retain) / 256);

    if (r->vel.x == 0 && r->vel.y == 0 && r->vel.z == 0)
        return 0;

    rem.x = r->vel.x / (int32_t)D64_TICK_HZ;
    rem.y = r->vel.y / (int32_t)D64_TICK_HZ;
    rem.z = r->vel.z / (int32_t)D64_TICK_HZ;
    for (iter = 0; iter < 3; ++iter) {
        d64_vec3 prev = r->pos;
        int hit;
        r->pos.x += rem.x;
        r->pos.y += rem.y;
        r->pos.z += rem.z;
        r->seg = track_segment_log(lvl, r->seg, r->pos, cross_out);
        hit = collide_sphere_segment(lvl, r->seg, prev, &r->pos, &r->vel, r_rad, 8, NULL, NULL);
        r->seg = track_segment_log(lvl, r->seg, r->pos, cross_out);
        if (!hit)
            break;
        bumped = 1;
        rem.x = rem.y = rem.z = 0;
    }
    return bumped;
}

static int step_robot_motion(const d64_level_view_t *lvl, d64_robot_t *r,
                             const d64_rob_def_t *def)
{
    return step_robot_motion_ex(lvl, r, def, NULL);
}

static void robot_move_towards(d64_robot_t *r, d64_vec3 dir, uint8_t diff,
                               d64_fix max_spd, int double_cap)
{
    d64_fix spd, dot, lim;
    if (max_spd <= 0)
        return;
    spd = d64_vec3_len(r->vel);
    dot = D64_FIX_ONE;
    if (spd > 64) {
        d64_vec3 vn = d64_vec3_norm(r->vel);
        dot = d64_vec3_dot(vn, r->fwd);
    }
    if (dot < 49152) { /* < 3/4 in Q16.16: brake & redirect smoothly */
        const d64_fix imp = 69905; /* (32 / 30) u/s in Q16.16 */
        r->vel.x = (r->vel.x / 2) + d64_fix_mul(dir.x, imp);
        r->vel.y = (r->vel.y / 2) + d64_fix_mul(dir.y, imp);
        r->vel.z = (r->vel.z / 2) + d64_fix_mul(dir.z, imp);
    } else {
        d64_fix acc = (d64_fix)(((int64_t)D64_I2F(16) * (int64_t)(diff + 5u)) / (int64_t)D64_TICK_HZ);
        r->vel.x += d64_fix_mul(dir.x, acc);
        r->vel.y += d64_fix_mul(dir.y, acc);
        r->vel.z += d64_fix_mul(dir.z, acc);
    }
    lim = double_cap ? (max_spd * 2) : max_spd;
    if (d64_vec3_len(r->vel) > lim) {
        r->vel.x = (r->vel.x * 3) / 4;
        r->vel.y = (r->vel.y * 3) / 4;
        r->vel.z = (r->vel.z * 3) / 4;
    }
}

static void robot_move_around(d64_robot_t *r, uint16_t idx, uint32_t tick,
                              d64_vec3 dir, const d64_mat3 *rm, int fast_flag,
                              d64_fix max_spd, int32_t hp_ratio_q8)
{
    uint32_t ev_idx;
    d64_vec3 ev_vec;
    d64_fix imp = 69905; /* (32 / 30) u/s in Q16.16 */
    (void)dir;
    if (max_spd <= 0)
        return;
    ev_idx = ((uint32_t)idx ^ ((tick + 3u * (uint32_t)idx) >> 5)) & 3u;
    if (r->evade_dir < 0)
        ev_idx ^= 1u;
    if (ev_idx == 0u)      ev_vec = rm->r;
    else if (ev_idx == 1u) ev_vec = (d64_vec3){ -rm->r.x, -rm->r.y, -rm->r.z };
    else if (ev_idx == 2u) ev_vec = rm->u;
    else                   ev_vec = (d64_vec3){ -rm->u.x, -rm->u.y, -rm->u.z };
    if (fast_flag > 0) {
        int32_t scale_q8 = ((int32_t)fast_flag << 8) + hp_ratio_q8;
        imp = (d64_fix)(((int64_t)imp * scale_q8) >> 8);
    }
    r->vel.x += d64_fix_mul(ev_vec.x, imp);
    r->vel.y += d64_fix_mul(ev_vec.y, imp);
    r->vel.z += d64_fix_mul(ev_vec.z, imp);
    if (d64_vec3_len(r->vel) > max_spd) {
        r->vel.x = (r->vel.x * 3) / 4;
        r->vel.y = (r->vel.y * 3) / 4;
        r->vel.z = (r->vel.z * 3) / 4;
    }
}

static void robot_move_away(d64_robot_t *r, uint16_t idx, uint32_t tick,
                            d64_vec3 dir, const d64_mat3 *rm,
                            uint8_t attack_type, d64_fix max_spd)
{
    const d64_fix away_imp = 34952; /* (16 / 30) u/s in Q16.16 */
    if (max_spd <= 0)
        return;
    r->vel.x -= d64_fix_mul(dir.x, away_imp);
    r->vel.y -= d64_fix_mul(dir.y, away_imp);
    r->vel.z -= d64_fix_mul(dir.z, away_imp);
    if (attack_type == 1u) {
        const d64_fix weave_imp = 69905; /* (32 / 30) u/s in Q16.16 */
        uint32_t wdir = ((uint32_t)idx ^ ((tick + 3u * (uint32_t)idx) >> 5)) & 3u;
        d64_vec3 wv;
        if (r->evade_dir < 0)
            wdir ^= 1u;
        if (wdir == 0u)      wv = rm->r;
        else if (wdir == 1u) wv = (d64_vec3){ -rm->r.x, -rm->r.y, -rm->r.z };
        else if (wdir == 2u) wv = rm->u;
        else                 wv = (d64_vec3){ -rm->u.x, -rm->u.y, -rm->u.z };
        r->vel.x += d64_fix_mul(wv.x, weave_imp);
        r->vel.y += d64_fix_mul(wv.y, weave_imp);
        r->vel.z += d64_fix_mul(wv.z, weave_imp);
    }
    if (d64_vec3_len(r->vel) > max_spd) {
        r->vel.x = (r->vel.x * 3) / 4;
        r->vel.y = (r->vel.y * 3) / 4;
        r->vel.z = (r->vel.z * 3) / 4;
    }
}

static void collide_ships_and_robots(const d64_level_view_t *lvl)
{
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    unsigned p;
    uint16_t i;

    for (p = 0u; p < gs->player_count; ++p) {
        d64_ship_t *sh = &gs->players[p];
        if (!sh->alive)
            continue;
        for (i = 0u; i < gs->nrobots; ++i) {
            d64_robot_t *r = &gs->robots[i];
            d64_fix r_rad, sum_r, dist;
            d64_vec3 delta, n;
            int32_t dx_i, dy_i, dz_i, sum_i;
            if (!r->active)
                continue;
            r_rad = D64_I2F(r->radius >= 3u ? r->radius : 8u);
            sum_r = SHIP_RADIUS_FIX + r_rad;
            sum_i = (sum_r >> 16) + 2;
            dx_i = D64_F2I(sh->pos.x - r->pos.x);
            dy_i = D64_F2I(sh->pos.y - r->pos.y);
            dz_i = D64_F2I(sh->pos.z - r->pos.z);
            if (dx_i * dx_i + dy_i * dy_i + dz_i * dz_i > sum_i * sum_i)
                continue;

            delta.x = sh->pos.x - r->pos.x;
            delta.y = sh->pos.y - r->pos.y;
            delta.z = sh->pos.z - r->pos.z;
            dist = d64_vec3_len(delta);
            if (dist >= sum_r)
                continue;

            if (dist > 64) {
                n.x = d64_fix_div(delta.x, dist);
                n.y = d64_fix_div(delta.y, dist);
                n.z = d64_fix_div(delta.z, dist);
            } else {
                n = (d64_vec3){ 0, 0, -D64_FIX_ONE };
            }

            {
                d64_fix pen = sum_r - dist;
                d64_fix w_ship, w_rob;
                d64_vec3 rel_v;
                d64_fix v_rel;

                if (r->ent_type == D64_ENT_REACTOR) {
                    w_ship = D64_FIX_ONE;
                    w_rob  = 0;
                } else {
                    int32_t r_mass = 4;
                    if (rb && rb->loaded && rb->hdr && r->type < rb->hdr->count && rb->defs[r->type].mass > 0u)
                        r_mass = (int32_t)rb->defs[r->type].mass;
                    w_ship = D64_I2F(r_mass) / (SHIP_MASS + r_mass);
                    w_rob  = D64_FIX_ONE - w_ship;
                }

                /* Separate ship and robot along collision normal */
                sh->pos.x += d64_fix_mul(n.x, d64_fix_mul(pen, w_ship));
                sh->pos.y += d64_fix_mul(n.y, d64_fix_mul(pen, w_ship));
                sh->pos.z += d64_fix_mul(n.z, d64_fix_mul(pen, w_ship));
                sh->seg = track_segment(lvl, sh->seg, sh->pos);

                if (w_rob > 0) {
                    d64_vec3 prev_r = r->pos;
                    r->pos.x -= d64_fix_mul(n.x, d64_fix_mul(pen, w_rob));
                    r->pos.y -= d64_fix_mul(n.y, d64_fix_mul(pen, w_rob));
                    r->pos.z -= d64_fix_mul(n.z, d64_fix_mul(pen, w_rob));
                    r->seg = track_segment(lvl, r->seg, r->pos);
                    (void)collide_sphere_segment(lvl, r->seg, prev_r, &r->pos, &r->vel, r_rad, 8, NULL, NULL);
                    r->seg = track_segment(lvl, r->seg, r->pos);
                }

                /* Elastic relative-velocity reflection */
                rel_v.x = sh->vel.x - r->vel.x;
                rel_v.y = sh->vel.y - r->vel.y;
                rel_v.z = sh->vel.z - r->vel.z;
                v_rel = d64_vec3_dot(rel_v, n);
                if (v_rel < 0) {
                    d64_fix imp = -((v_rel * 3) >> 1); /* e = 0.5 */
                    sh->vel.x += d64_fix_mul(n.x, d64_fix_mul(imp, w_ship));
                    sh->vel.y += d64_fix_mul(n.y, d64_fix_mul(imp, w_ship));
                    sh->vel.z += d64_fix_mul(n.z, d64_fix_mul(imp, w_ship));
                    if (w_rob > 0) {
                        r->vel.x -= d64_fix_mul(n.x, d64_fix_mul(imp, w_rob));
                        r->vel.y -= d64_fix_mul(n.y, d64_fix_mul(imp, w_rob));
                        r->vel.z -= d64_fix_mul(n.z, d64_fix_mul(imp, w_rob));
                    }
                    if (v_rel < -D64_I2F(10) && sh->bump_sfx_cd == 0u) {
                        emit_sfx(D64_SFX_BUMP, p, sh->pos);
                        sh->bump_sfx_cd = 10u;
                    }
                }

                /* Melee claw or high-speed bump damage (Guide-Bot is friendly) */
                if ((r->d2_flags & D64_ROB_D2_COMPANION) != 0u) {
                    /* Companion never harms player on bump */
                } else if (r->attack_type == 1u && r->ent_type != D64_ENT_REACTOR && r->blind_ticks == 0u) {
                    if (r->fire_cd == 0u) {
                        static const int16_t k_claw_dmg[5] = { 5, 9, 12, 15, 18 };
                        uint8_t cdiff = gs->difficulty > 4u ? 4u : gs->difficulty;
                        int16_t claw_dmg = k_claw_dmg[cdiff];
                        damage_player_impulse(p, SHOT_OWNER_ROBOT, claw_dmg, n, 1);
                        if (r->d2_flags & D64_ROB_D2_EDRAIN)
                            sh->energy = (sh->energy > 12) ? (int16_t)(sh->energy - 12) : 0;
                        r->fire_cd = 24u;
                        r->flash_ticks = 24u;
                        robot_set_anim(r, D64_AS_RECOIL, 10u);
                    }
                } else if (v_rel < -D64_I2F(25) && sh->flash_ticks == 0u) {
                    damage_player_impulse(p, SHOT_OWNER_ROBOT, 2, n, 1);
                }
            }
        }
    }
}

static d64_vec3 smooth_turn_fwd(d64_vec3 cur, d64_vec3 target)
{
    d64_vec3 blended;
    if (d64_vec3_dot(cur, target) < -60000) {
        /* Nearly opposite: nudge slightly up so normalization stays stable. */
        cur.y += 4096;
    }
    blended.x = (cur.x * 3 + target.x) >> 2;
    blended.y = (cur.y * 3 + target.y) >> 2;
    blended.z = (cur.z * 3 + target.z) >> 2;
    return d64_vec3_norm(blended);
}

static uint8_t robot_shot_kind(uint8_t wp_id, uint8_t homing, uint8_t splash)
{
    if (wp_id <= 3u || wp_id == 10u || wp_id == 24u || wp_id == 25u ||
        wp_id == 41u || wp_id == 43u)
        return D64_SHOT_LASER;
    if (wp_id == 11u) return D64_SHOT_VULCAN;
    if (wp_id == 12u || wp_id == 20u || wp_id == 23u) return D64_SHOT_SPREAD;
    if (wp_id == 13u || wp_id == 26u) return D64_SHOT_PLASMA;
    if (wp_id == 14u) return D64_SHOT_FUSION;
    if (wp_id == 15u || wp_id == 21u || wp_id == 51u) return D64_SHOT_HOMING;
    if (wp_id == 17u || wp_id == 57u) return D64_SHOT_SMART;
    if (wp_id == 18u || wp_id == 28u) return D64_SHOT_MEGA;
    if (wp_id == 19u || wp_id == 29u || wp_id == 47u || wp_id == 49u) return D64_SHOT_SMART_PLASMA;
    if (wp_id == 44u || wp_id == 45u) return D64_SHOT_PHOENIX;
    if (wp_id == 42u || wp_id == 46u || wp_id == 48u || wp_id == 56u || wp_id == 60u)
        return D64_SHOT_ROBOT;
    if (wp_id == 50u) return D64_SHOT_FLASH;
    if (wp_id == 52u) return D64_SHOT_GAUSS;
    if (wp_id == 53u) return D64_SHOT_SMART_MINE;
    if (wp_id == 55u) return D64_SHOT_MERCURY;
    if (wp_id == 58u) return D64_SHOT_EARTHSHAKER;
    if (wp_id == 54u || wp_id == 59u) return D64_SHOT_SHAKER_SUB;
    if (wp_id == 61u) return homing ? D64_SHOT_HOMING : D64_SHOT_CONCUSSION;
    if (wp_id == 8u  || wp_id == 22u) return D64_SHOT_CONCUSSION;
    if (wp_id == 4u  || wp_id == 5u  || wp_id == 6u || wp_id == 27u)
        return D64_SHOT_ROBOT;
    if (homing)       return D64_SHOT_HOMING;
    if (splash > 0u)  return D64_SHOT_CONCUSSION;
    return D64_SHOT_ROBOT;
}

static void fire_robot_weapon(d64_robot_t *r, const d64_rob_def_t *def,
                              const d64_weapon_bank_t *wb, uint8_t diff,
                              d64_vec3 target_pos, d64_vec3 dir_fallback)
{
    uint32_t wpn_cnt = (wb && wb->loaded && wb->hdr) ? (uint32_t)wb->hdr->count : D64_WPN_COUNT;
    uint8_t wp_id;
    if (def && def->weapon_type2 != 0xffu) {
        wp_id = (r->weapon_toggle & 1u) ? def->weapon_type2 : def->weapon_type;
        r->weapon_toggle ^= 1u;
    } else if (def && (uint32_t)def->weapon_type < wpn_cnt &&
               !(r->is_boss && def->weapon_type == 0u)) {
        wp_id = def->weapon_type;
    } else if (r->is_boss && r->boss_flag < 21u) {
        wp_id = 17u;
    } else {
        wp_id = (def && (uint32_t)def->weapon_type < wpn_cnt) ? def->weapon_type : 0u;
    }
    const d64_wpn_def_t *wdef = (wb && wb->loaded && wb->hdr && wp_id < wb->hdr->count)
                                    ? &wb->defs[wp_id] : NULL;
    int16_t dmg = (wdef && wdef->damage[diff] > 0u)
                      ? (int16_t)wdef->damage[diff]
                      : (int16_t)(r->is_boss ? 22 : (7 + diff));
    int32_t spd_u = (wdef && wdef->speed[diff] > 0u) ? (int32_t)wdef->speed[diff] : 110;
    uint8_t homing = ((wdef && wdef->homing) || (r->is_boss && (wp_id == 17u || wp_id == 28u))) ? 1u : 0u;
    uint8_t splash = wdef ? wdef->splash_radius : 0u;
    uint16_t ttl = (wdef && wdef->lifetime_ticks > 0u) ? wdef->lifetime_ticks : 65u;
    uint8_t kind = robot_shot_kind(wp_id, homing, splash);
    int is_mine = (kind == D64_SHOT_PROX || kind == D64_SHOT_SMART_MINE);
    d64_vec3 muzzle = r->pos;
    d64_vec3 aim;
    d64_shot_t *rs;

    if (is_mine) {
        /* Robot Prox/Smart Mines drop at gentle drift velocity, never clamped up to 40 u/s. */
        if (spd_u > 18) spd_u = 10;
        if (splash == 0u) splash = (kind == D64_SHOT_SMART_MINE) ? 24u : 40u;
        ttl = 900u;
        homing = 0u;
    } else {
        if (spd_u < 40)  spd_u = 40;
        if (spd_u > 400) spd_u = 400;
        if (ttl > 150u)  ttl = 150u;
    }

    /* Alternate left/right gun points from DROB v2 (Q13.3 -> Q16.16 via << 13). */
    if (def) {
        uint8_t gidx = (def->n_guns >= 2u) ? (r->gun_toggle & 1u) : 0u;
        d64_fix gx = (d64_fix)def->gun_pts[gidx][0] << 13;
        d64_fix gy = (d64_fix)def->gun_pts[gidx][1] << 13;
        d64_fix gz = (d64_fix)def->gun_pts[gidx][2] << 13;
        d64_mat3 rm;
        r->gun_toggle ^= 1u;
        d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
        if (gx != 0 || gy != 0 || gz != 0) {
            d64_fix lim = D64_I2F(r->radius >= 4u ? r->radius : 8u);
            gx = d64_fix_clamp(gx, -lim, lim);
            gy = d64_fix_clamp(gy, -lim, lim);
            gz = d64_fix_clamp(gz, -lim, lim);
            muzzle.x += d64_fix_mul(rm.r.x, gx) + d64_fix_mul(rm.u.x, gy) + d64_fix_mul(rm.f.x, gz);
            muzzle.y += d64_fix_mul(rm.r.y, gx) + d64_fix_mul(rm.u.y, gy) + d64_fix_mul(rm.f.y, gz);
            muzzle.z += d64_fix_mul(rm.r.z, gx) + d64_fix_mul(rm.u.z, gy) + d64_fix_mul(rm.f.z, gz);
        } else {
            d64_fix fwd_r = D64_I2F(r->radius >= 3u ? r->radius : 6u);
            muzzle.x += d64_fix_mul(rm.f.x, fwd_r);
            muzzle.y += d64_fix_mul(rm.f.y, fwd_r);
            muzzle.z += d64_fix_mul(rm.f.z, fwd_r);
        }
    }

    aim = d64_vec3_norm((d64_vec3){
        target_pos.x - muzzle.x, target_pos.y - muzzle.y, target_pos.z - muzzle.z
    });
    if (aim.x == 0 && aim.y == 0 && aim.z == 0)
        aim = dir_fallback;

    rs = spawn_shot_ex(SHOT_OWNER_ROBOT, kind, wp_id, muzzle, aim, r->seg, dmg, D64_I2F(spd_u), ttl, splash, homing);
    if (rs) {
        rs->src_rob_type = r->type;
        if (kind == D64_SHOT_PHOENIX)
            rs->bounces_left = 2u;
        if (is_mine)
            rs->arm_ticks = 30u;
    }
    spawn_fx_ex(muzzle, r->seg, 4u, 3u, D64_SPR_MUZZLE, D64_FX_TRANSLUCENT);
    if (r->flash_ticks < 24u)
        r->flash_ticks = 24u;
    if (r->attack_type == 0u)
        robot_set_anim(r, D64_AS_FIRE, 4u);
    if (is_mine) {
        emit_sfx(D64_SFX_PROX, SHOT_OWNER_ROBOT, muzzle);
    } else if (kind == D64_SHOT_GAUSS) {
        emit_sfx(D64_SFX_VULCAN, SHOT_OWNER_ROBOT, muzzle);
    } else if (kind == D64_SHOT_CONCUSSION || kind == D64_SHOT_HOMING ||
               kind == D64_SHOT_SMART || kind == D64_SHOT_MEGA ||
               kind == D64_SHOT_FLASH || kind == D64_SHOT_MERCURY ||
               kind == D64_SHOT_EARTHSHAKER) {
        emit_sfx(D64_SFX_MISSILE, SHOT_OWNER_ROBOT, muzzle);
    } else {
        emit_sfx(D64_SFX_ROBOT_LASER, SHOT_OWNER_ROBOT, muzzle);
    }
}

static void boss_gate_helper(const d64_level_view_t *lvl, const d64_robot_t *boss)
{
    static const uint8_t k_helper_types[4] = { 3u, 1u, 11u, 4u };
    unsigned nearby = 0u;
    uint16_t i, spawn_seg = boss->seg;

    if (!lvl || !lvl->loaded || boss->seg >= lvl->hdr->nsegs)
        return;

    /* Count active non-boss, non-reactor helper robots within 180 u. */
    for (i = 0u; i < gs->nrobots; ++i) {
        const d64_robot_t *other = &gs->robots[i];
        int32_t dx, dy, dz;
        if (!other->active || other->is_boss || other->ent_type == D64_ENT_REACTOR)
            continue;
        dx = D64_F2I(other->pos.x - boss->pos.x);
        dy = D64_F2I(other->pos.y - boss->pos.y);
        dz = D64_F2I(other->pos.z - boss->pos.z);
        if ((int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz <= 180LL * 180LL)
            nearby++;
    }
    if (nearby >= 4u)
        return;

    /* Pick an adjacent open neighbor segment (fallback to boss segment). */
    {
        const d64_seg_t *s = &lvl->segs[boss->seg];
        uint16_t open_segs[6];
        unsigned nopen = 0u;
        for (i = 0u; i < s->portal_count && nopen < 6u; ++i) {
            const d64_portal_t *pt = &lvl->portals[s->portal_first + i];
            if (pt->neighbor_seg < lvl->hdr->nsegs && !d64_door_blocks(gs, pt->door_idx))
                open_segs[nopen++] = pt->neighbor_seg;
        }
        if (nopen > 0u)
            spawn_seg = open_segs[(gs->tick / 13u) % nopen];
    }

    for (i = 0u; i < D64_MAX_ROBOTS; ++i) {
        if (!gs->robots[i].active) {
            uint8_t htype = k_helper_types[(gs->tick / 60u + i) & 3u];
            d64_vec3 hpos = {
                D64_I2F(lvl->segs[spawn_seg].sphere_center[0]),
                D64_I2F(lvl->segs[spawn_seg].sphere_center[1]),
                D64_I2F(lvl->segs[spawn_seg].sphere_center[2])
            };
            if (i >= gs->nrobots)
                gs->nrobots = (uint16_t)(i + 1u);
            init_robot_from_def(&gs->robots[i], D64_ENT_ROBOT, htype, 0u,
                                0u, 0u, 0u, spawn_seg, hpos, boss->fwd,
                                (d64_vec3){ 0, D64_FIX_ONE, 0 }, i);
            gs->robots[i].awareness     = 2u;
            gs->robots[i].aware_decay   = 300u;
            gs->robots[i].last_seen_seg = boss->last_seen_seg;
            spawn_fx(hpos, spawn_seg, 12u, 12u);
            emit_sfx(D64_SFX_MATCEN, SHOT_OWNER_ROBOT, hpos);
            return;
        }
    }
}

static int incoming_player_shot_near(d64_vec3 rpos)
{
    unsigned s;
    for (s = 0u; s < D64_MAX_SHOTS; ++s) {
        const d64_shot_t *sh = &gs->shots[s];
        int32_t dx, dy, dz;
        if (!sh->active || sh->owner >= gs->player_count)
            continue;
        dx = D64_F2I(rpos.x - sh->pos.x);
        dy = D64_F2I(rpos.y - sh->pos.y);
        dz = D64_F2I(rpos.z - sh->pos.z);
        if (dx * dx + dy * dy + dz * dz < 45 * 45) {
            /* Check if moving roughly toward robot. */
            int64_t dot = (int64_t)dx * sh->vel.x + (int64_t)dy * sh->vel.y + (int64_t)dz * sh->vel.z;
            if (dot > 0)
                return 1;
        }
    }
    return 0;
}

static void detonate_shot(const d64_level_view_t *lvl, d64_shot_t *sh, d64_vec3 det_pos)
{
    uint8_t owner  = sh->owner;
    uint8_t kind   = sh->kind;
    uint8_t wp_id  = sh->wp_id;
    uint8_t splash = sh->splash;
    uint8_t src_rt = sh->src_rob_type;
    uint16_t seg   = sh->seg;
    int16_t dmg    = sh->damage;
    d64_vec3 vel   = sh->vel;

    sh->active = 0u;

    spawn_weapon_impact_fx(wp_id, kind, splash, det_pos, seg);

    if ((kind == D64_SHOT_MEGA || kind == D64_SHOT_EARTHSHAKER) && gs->shake_ticks < 20u)
        gs->shake_ticks = 20u;
    if (splash > 0u) {
        apply_splash_ex(lvl, owner, src_rt, det_pos, seg, splash, dmg);
        emit_sfx(D64_SFX_EXPLODE, owner, det_pos);
    }
    if (kind == D64_SHOT_FLASH) {
        uint16_t ri;
        unsigned p;
        for (ri = 0u; ri < gs->nrobots; ++ri) {
            d64_robot_t *bot = &gs->robots[ri];
            int32_t dx, dy, dz;
            if (!bot->active || bot->ent_type == D64_ENT_REACTOR ||
                (bot->d2_flags & D64_ROB_D2_COMPANION))
                continue;
            dx = D64_F2I(det_pos.x - bot->pos.x);
            dy = D64_F2I(det_pos.y - bot->pos.y);
            dz = D64_F2I(det_pos.z - bot->pos.z);
            if (dx * dx + dy * dy + dz * dz <= 80 * 80) {
                bot->blind_ticks = 90u; /* 3.0 s stun */
                bot->burst_left = 0u;
            }
        }
        /* Blind alive players within 80 u with LOS (enemy Flash or PvP Flash). */
        for (p = 0u; p < gs->player_count; ++p) {
            d64_ship_t *pl = &gs->players[p];
            int32_t dx, dy, dz, dist;
            int64_t d2;
            uint16_t ft;
            if (!pl->alive)
                continue;
            if (owner < gs->player_count) {
                if (p == owner)
                    continue;
                if (gs->match.mode == D64_MODE_COOP && !(gs->match.flags & D64_MATCH_FRIENDLY_FIRE))
                    continue;
                if (gs->match.mode == D64_MODE_TEAM_ANARCHY && pl->team == gs->players[owner].team)
                    continue;
            }
            dx = D64_F2I(pl->pos.x - det_pos.x);
            dy = D64_F2I(pl->pos.y - det_pos.y);
            dz = D64_F2I(pl->pos.z - det_pos.z);
            d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
            if (d2 >= 80LL * 80LL)
                continue;
            if (!d64_los_clear(lvl, gs, seg, det_pos, pl->seg, pl->pos))
                continue;
            dist = (int32_t)d64_isqrt64((uint64_t)d2);
            ft = (uint16_t)(45u + ((uint32_t)(80 - dist) * 30u) / 80u);
            if (pl->flash_ticks < ft)
                pl->flash_ticks = ft;
        }
    }
    if (kind == D64_SHOT_SMART || kind == D64_SHOT_SMART_MINE || kind == D64_SHOT_EARTHSHAKER) {
        static const int16_t k_w29_dmg[5] = { 11, 12, 13, 14, 15 };
        static const int16_t k_w49_dmg[5] = { 12, 13, 14, 15, 16 };
        static const int16_t k_w59_dmg[5] = { 9, 15, 20, 27, 30 };
        const d64_weapon_bank_t *wb = d64_res_weapons();
        const d64_wpn_def_t *cwd = NULL;
        uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
        int nsub = 6;
        uint8_t child_kind = (kind == D64_SHOT_EARTHSHAKER) ? (uint8_t)D64_SHOT_SHAKER_SUB : (uint8_t)D64_SHOT_SMART_PLASMA;
        uint8_t child_wp;
        int16_t cdmg;
        int32_t cspd;
        uint8_t cspl;
        d64_vec3 back = { -vel.x, -vel.y, -vel.z };
        d64_mat3 bm;
        int k;

        if (kind == D64_SHOT_EARTHSHAKER) {
            if (owner == SHOT_OWNER_ROBOT) {
                child_wp = 59u;
                cwd = wpn_def(wb, 59u);
                cdmg = (cwd && cwd->damage[diff] > 0u) ? (int16_t)cwd->damage[diff] : k_w59_dmg[diff];
                cspd = (cwd && cwd->speed[diff] > 0u) ? (int32_t)cwd->speed[diff] : 80;
                cspl = (cwd && cwd->splash_radius > 0u) ? cwd->splash_radius : 50u;
            } else {
                child_wp = 54u;
                cwd = wpn_def(wb, 54u);
                cdmg = (cwd && cwd->damage[diff] > 0u) ? (int16_t)cwd->damage[diff] : 100;
                cspd = (cwd && cwd->speed[diff] > 0u) ? (int32_t)cwd->speed[diff] : 285;
                cspl = (cwd && cwd->splash_radius > 0u) ? cwd->splash_radius : 80u;
            }
        } else if (kind == D64_SHOT_SMART_MINE) {
            if (owner == SHOT_OWNER_ROBOT) {
                child_wp = 49u;
                cwd = wpn_def(wb, 49u);
                cdmg = (cwd && cwd->damage[diff] > 0u) ? (int16_t)cwd->damage[diff] : k_w49_dmg[diff];
                cspd = (cwd && cwd->speed[diff] > 0u) ? (int32_t)cwd->speed[diff] : 65;
                cspl = cwd ? cwd->splash_radius : 0u;
            } else {
                child_wp = 47u;
                cwd = wpn_def(wb, 47u);
                cdmg = (cwd && cwd->damage[diff] > 0u) ? (int16_t)cwd->damage[diff] : 25;
                cspd = (cwd && cwd->speed[diff] > 0u) ? (int32_t)cwd->speed[diff] : 90;
                cspl = cwd ? cwd->splash_radius : 0u;
            }
        } else {
            if (owner == SHOT_OWNER_ROBOT) {
                child_wp = 29u;
                cwd = wpn_def(wb, 29u);
                cdmg = (cwd && cwd->damage[diff] > 0u) ? (int16_t)cwd->damage[diff] : k_w29_dmg[diff];
                cspd = (cwd && cwd->speed[diff] > 0u && cwd->speed[diff] <= 120u) ? (int32_t)cwd->speed[diff] : 90;
                cspl = cwd ? cwd->splash_radius : 0u;
            } else {
                child_wp = 19u;
                cwd = wpn_def(wb, 19u);
                cdmg = (cwd && cwd->damage[diff] >= 20u) ? (int16_t)cwd->damage[diff] : 35;
                cspd = (cwd && cwd->speed[diff] > 0u && cwd->speed[diff] <= 110u) ? (int32_t)cwd->speed[diff] : 90;
                cspl = cwd ? cwd->splash_radius : 0u;
            }
        }

        if (back.x == 0 && back.y == 0 && back.z == 0)
            back = (d64_vec3){ 0, 0, D64_FIX_ONE };
        d64_mat3_from_fwd(&bm, back);
        for (k = 0; k < nsub; ++k) {
            int32_t ang = (k * 65536) / nsub;
            d64_fix ca = d64_cos(ang);
            d64_fix sa = d64_sin(ang);
            d64_vec3 dir = d64_vec3_norm((d64_vec3){
                (bm.f.x >> 1) + d64_fix_mul(bm.r.x, ca) + d64_fix_mul(bm.u.x, sa),
                (bm.f.y >> 1) + d64_fix_mul(bm.r.y, ca) + d64_fix_mul(bm.u.y, sa),
                (bm.f.z >> 1) + d64_fix_mul(bm.r.z, ca) + d64_fix_mul(bm.u.z, sa)
            });
            d64_vec3 cpos = {
                det_pos.x + (dir.x << 1),
                det_pos.y + (dir.y << 1),
                det_pos.z + (dir.z << 1)
            };
            d64_shot_t *cs = spawn_shot_ex(owner, child_kind, child_wp, cpos, dir, seg,
                                           cdmg, D64_I2F(cspd), 90u, cspl, 1u);
            if (cs) {
                cs->src_rob_type = src_rt;
                if (kind == D64_SHOT_EARTHSHAKER)
                    cs->is_matter = 1u;
            }
        }
    }
}

static uint16_t find_guide_goal_seg(const d64_level_view_t *lvl)
{
    static const uint8_t k_key_ids[3]   = { 4u, 6u, 5u }; /* BLUE -> GOLD -> RED */
    static const uint8_t k_key_flags[3] = { D64_KEY_BLUE, D64_KEY_GOLD, D64_KEY_RED };
    const d64_ship_t *p0 = &gs->players[0];
    uint16_t k;
    int ki;

    if (!lvl || !lvl->loaded)
        return 0xffffu;

    /* 1. Nearest uncollected Key (BLUE -> GOLD -> RED). */
    for (ki = 0; ki < 3; ++ki) {
        if (p0->keys & k_key_flags[ki])
            continue;
        for (k = 0u; k < gs->nitems; ++k) {
            const d64_item_t *it = &gs->items[k];
            if (it->active && it->ent_type == D64_ENT_POWERUP && it->id == k_key_ids[ki] &&
                it->seg < lvl->hdr->nsegs)
                return it->seg;
        }
    }

    /* 2. Nearest alive Reactor or Boss segment (if reactor not destroyed). */
    if (!gs->reactor_destroyed) {
        for (k = 0u; k < gs->nrobots; ++k) {
            const d64_robot_t *rb = &gs->robots[k];
            if (rb->active && (rb->ent_type == D64_ENT_REACTOR || rb->is_boss) &&
                rb->seg < lvl->hdr->nsegs)
                return rb->seg;
        }
    }

    /* 3. Exit trigger segment (once reactor destroyed). */
    for (k = 0u; k < gs->ndoors; ++k) {
        const d64_door_t *dr = &gs->doors[k];
        if (dr->trig_kind == D64_TRIG_EXIT && dr->seg0 < lvl->hdr->nsegs)
            return dr->seg0;
    }
    return 0xffffu;
}

static void thief_steal_from_player(d64_robot_t *r, unsigned p)
{
    static const uint8_t k_sec_pow_id[D64_SEC_COUNT] = {
        10u, 18u, 17u, 20u, 21u, 38u, 40u, 42u, 43u, 45u
    };
    static const uint8_t k_wp_pow_id[D64_WP_COUNT] = {
        3u, 13u, 14u, 15u, 16u, 28u, 29u, 30u, 31u
    };
    d64_ship_t *sh = &gs->players[p];
    uint8_t stolen_id = 0u;

    if (sh->quad_lasers) {
        sh->quad_lasers = 0u;
        stolen_id = 12u;
    } else if (sh->cloak_ticks > 0u) {
        sh->cloak_ticks = 0u;
        stolen_id = 23u;
    } else if (sh->invuln_ticks > 0u) {
        sh->invuln_ticks = 0u;
        stolen_id = 25u;
    } else {
        int s;
        for (s = (int)D64_SEC_COUNT - 1; s >= 0 && stolen_id == 0u; --s) {
            if (sh->sec_ammo[s] > 0u) {
                sh->sec_ammo[s]--;
                stolen_id = k_sec_pow_id[s];
            }
        }
        if (stolen_id == 0u) {
            for (s = (int)D64_WP_COUNT - 1; s >= (int)D64_WP_VULCAN && stolen_id == 0u; --s) {
                if (sh->primary_mask & (uint16_t)(1u << s)) {
                    sh->primary_mask &= (uint16_t)~(1u << s);
                    if (sh->weapon == (uint8_t)s)
                        sh->weapon = D64_WP_LASER;
                    stolen_id = k_wp_pow_id[s];
                }
            }
        }
        if (stolen_id == 0u) {
            sh->energy = (sh->energy > 20) ? (int16_t)(sh->energy - 20) : 0;
            stolen_id = 1u;
        }
    }

    if (gs->thief_stolen_count < 8u)
        gs->thief_stolen[gs->thief_stolen_count++] = stolen_id;
    r->thief_flee_ticks = 180u; /* 6 s flee */
    emit_sfx(D64_SFX_POWERUP, p, r->pos);
    d64_game_notify("THIEF STOLE ITEM!");
}

static void tick_robots_and_shots(const d64_level_view_t *lvl)
{
    static const int8_t k_reactor_barrels[4][3] = {
        {  10,  3,   0 },
        { -10,  3,   0 },
        {   0, -3,  10 },
        {   0, -3, -10 }
    };
    const d64_robot_bank_t *rb = d64_res_robot_defs();
    const d64_weapon_bank_t *wb = d64_res_weapons();
    uint8_t diff = gs->difficulty > 4u ? 4u : gs->difficulty;
    uint16_t i;
    unsigned s_idx;

    /* 1. Robots, Multi-Barrel Reactors, and Level 7 Superhulk Boss AI. */
    for (i = 0u; i < gs->nrobots; ++i) {
        d64_robot_t *r = &gs->robots[i];
        const d64_rob_def_t *def = (rb && rb->loaded && rb->hdr && r->type < rb->hdr->count)
                                       ? &rb->defs[r->type] : NULL;
        int best_p = -1;
        int32_t range = r->is_boss ? 220 : (r->ent_type == D64_ENT_REACTOR ? 150 : 180);
        int64_t best_d2 = (int64_t)range * (int64_t)range;
        int has_los = 0;
        int32_t dist_i = 0;
        unsigned p;

        if (!r->active) continue;
        r->anim++;
        if (r->flash_ticks > 0u)
            r->flash_ticks--;

        /* Find nearest alive, uncloaked player within sensor range. */
        for (p = 0u; p < gs->player_count; ++p) {
            int32_t dx, dy, dz;
            int64_t d2;
            if (!gs->players[p].alive || gs->players[p].cloak_ticks > 0u) continue;
            dx = D64_F2I(gs->players[p].pos.x - r->pos.x);
            dy = D64_F2I(gs->players[p].pos.y - r->pos.y);
            dz = D64_F2I(gs->players[p].pos.z - r->pos.z);
            d2 = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
            if (d2 < best_d2) {
                best_d2 = d2;
                best_p = (int)p;
            }
        }

        /* --- Multi-Barrel Mine Reactor (OBJ_CNTRLCEN) --- */
        if (r->ent_type == D64_ENT_REACTOR) {
            if (r->fire_cd > 0u)
                r->fire_cd--;
            if (best_p >= 0 && r->fire_cd == 0u) {
                const d64_ship_t *target = &gs->players[best_p];
                if (d64_los_clear(lvl, gs, r->seg, r->pos, target->seg, target->pos)) {
                    const d64_wpn_def_t *rw = (wb && wb->loaded && wb->hdr && 6u < wb->hdr->count)
                                                  ? &wb->defs[6u] : NULL;
                    int16_t rdmg = (rw && rw->damage[diff] > 0u) ? (int16_t)rw->damage[diff] : 10;
                    int32_t rspd = (rw && rw->speed[diff] > 0u) ? (int32_t)rw->speed[diff] : 120;
                    uint8_t bidx = r->gun_toggle & 3u;
                    d64_vec3 muzzle = {
                        r->pos.x + D64_I2F(k_reactor_barrels[bidx][0]),
                        r->pos.y + D64_I2F(k_reactor_barrels[bidx][1]),
                        r->pos.z + D64_I2F(k_reactor_barrels[bidx][2])
                    };
                    d64_vec3 dir = d64_vec3_norm((d64_vec3){
                        target->pos.x - muzzle.x, target->pos.y - muzzle.y, target->pos.z - muzzle.z
                    });
                    r->gun_toggle = (uint8_t)((bidx + 1u) & 3u);
                    spawn_shot_ex(SHOT_OWNER_ROBOT, D64_SHOT_ROBOT, 6u, muzzle, dir, r->seg,
                                  rdmg, D64_I2F(rspd), 75u, 0u, 0u);
                    spawn_fx_ex(muzzle, r->seg, 4u, 3u, D64_SPR_MUZZLE, D64_FX_TRANSLUCENT);
                    emit_sfx(D64_SFX_ROBOT_LASER, SHOT_OWNER_ROBOT, muzzle);
                    r->fire_cd = (uint16_t)(45u - diff * 6u);
                }
            }
            continue;
        }

        /* --- Guide-Bot (Friendly Companion AI) --- */
        if (r->d2_flags & D64_ROB_D2_COMPANION) {
            const d64_ship_t *p0 = &gs->players[0];
            int32_t dpx = D64_F2I(p0->pos.x - r->pos.x);
            int32_t dpy = D64_F2I(p0->pos.y - r->pos.y);
            int32_t dpz = D64_F2I(p0->pos.z - r->pos.z);
            int32_t dist_p2 = dpx * dpx + dpy * dpy + dpz * dpz;
            uint16_t target_seg;
            if (r->path_cd > 0u)
                r->path_cd--;
            if (r->path_cd == 0u || r->guide_goal_seg == 0xffffu || r->path_seg == 0xffffu ||
                r->path_seg == r->seg) {
                r->guide_goal_seg = find_guide_goal_seg(lvl);
                target_seg = (dist_p2 > 90 * 90) ? p0->seg : r->guide_goal_seg;
                if (target_seg < lvl->hdr->nsegs && target_seg != r->seg)
                    r->path_seg = bfs_next_seg(lvl, r->seg, target_seg);
                else
                    r->path_seg = target_seg;
                r->path_cd = 15u;
            }
            if (r->path_seg < lvl->hdr->nsegs && r->path_seg != r->seg) {
                d64_vec3 wp = seg_center_fix(lvl, r->path_seg);
                d64_vec3 pdir = d64_vec3_norm((d64_vec3){
                    wp.x - r->pos.x, wp.y - r->pos.y, wp.z - r->pos.z
                });
                d64_fix gspd = D64_I2F(def && def->max_speed[diff] > 0u ? (int32_t)def->max_speed[diff] : 28);
                d64_mat3 rm;
                r->fwd = smooth_turn_fwd(r->fwd, pdir);
                d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                r->up = rm.u;
                robot_move_towards(r, pdir, diff, gspd, 0);
            }
            {
                d64_cross_log_t gcross;
                uint8_t ci;
                gcross.count = 0u;
                (void)step_robot_motion_ex(lvl, r, def, &gcross);
                for (ci = 0u; ci < gcross.count; ++ci)
                    fire_flythrough_triggers(lvl, gcross.seg[ci], gcross.side[ci], 0u, r->pos, 0);
            }
            continue;
        }

        /* --- Flash-Blinded Robots: cannot fire & drift erratically --- */
        if (r->blind_ticks > 0u) {
            int32_t wang = (int32_t)((gs->tick * 2400u + (uint32_t)i * 7919u) & 65535u);
            d64_vec3 wdir = d64_vec3_norm((d64_vec3){
                d64_cos(wang), d64_sin(wang << 1) >> 1, d64_sin(wang)
            });
            r->blind_ticks--;
            r->burst_left = 0u;
            r->vel.x += d64_fix_mul(wdir.x, 34952);
            r->vel.y += d64_fix_mul(wdir.y, 34952);
            r->vel.z += d64_fix_mul(wdir.z, 34952);
            if (d64_vec3_len(r->vel) > D64_I2F(14)) {
                r->vel.x = (r->vel.x * 3) / 4;
                r->vel.y = (r->vel.y * 3) / 4;
                r->vel.z = (r->vel.z * 3) / 4;
            }
            (void)step_robot_motion(lvl, r, def);
            continue;
        }

        /* --- Thief-Bot AI: fast rush, steal item on contact, flee 180 ticks --- */
        if (r->d2_flags & D64_ROB_D2_THIEF) {
            d64_fix mspd = D64_I2F(def && def->max_speed[diff] > 0u ? (int32_t)def->max_speed[diff] : 30);
            if (r->thief_flee_ticks > 0u) {
                r->thief_flee_ticks--;
                if (best_p >= 0) {
                    const d64_ship_t *target = &gs->players[best_p];
                    d64_vec3 away = d64_vec3_norm((d64_vec3){
                        r->pos.x - target->pos.x, r->pos.y - target->pos.y, r->pos.z - target->pos.z
                    });
                    d64_mat3 rm;
                    r->fwd = smooth_turn_fwd(r->fwd, away);
                    d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                    r->up = rm.u;
                    robot_move_towards(r, away, diff, mspd, 1);
                }
            } else if (best_p >= 0) {
                const d64_ship_t *target = &gs->players[best_p];
                int32_t tdist = (int32_t)d64_isqrt64((uint64_t)best_d2);
                int32_t steal_r = 5 + (int32_t)(r->radius >= 3u ? r->radius : 6u) + 4;
                d64_vec3 to = d64_vec3_norm((d64_vec3){
                    target->pos.x - r->pos.x, target->pos.y - r->pos.y, target->pos.z - r->pos.z
                });
                d64_mat3 rm;
                r->fwd = smooth_turn_fwd(r->fwd, to);
                d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                r->up = rm.u;
                robot_move_towards(r, to, diff, mspd, 1);
                if (tdist < steal_r)
                    thief_steal_from_player(r, (unsigned)best_p);
            }
            (void)step_robot_motion(lvl, r, def);
            continue;
        }

        /* --- Kamikaze Robot AI: direct charge & self-destruct detonation on contact --- */
        if ((r->d2_flags & D64_ROB_D2_KAMIKAZE) && best_p >= 0) {
            const d64_ship_t *target = &gs->players[best_p];
            int32_t kdist = (int32_t)d64_isqrt64((uint64_t)best_d2);
            int32_t det_r = 5 + (int32_t)(r->radius >= 3u ? r->radius : 6u) + 4;
            if (kdist < det_r) {
                d64_vec3 dpos = r->pos;
                uint16_t dseg = r->seg;
                int32_t krad = (r->badass > 0u) ? ((int32_t)r->badass * 2 + 10) : 25;
                int16_t kdmg = (r->badass > 0u) ? (int16_t)((int32_t)r->badass * 2) : 35;
                r->active = 0u;
                r->ai_state = D64_AI_DEAD;
                gs->robots_destroyed++;
                spawn_fx_ex(dpos, dseg, 16u, 18u, D64_SPR_EXP_BIG, 0u);
                spawn_robot_debris(r, gs->tick * 1664525u + (uint32_t)i * 40503u + 19u);
                emit_sfx(D64_SFX_EXPLODE_BIG, SHOT_OWNER_ROBOT, dpos);
                apply_splash_ex(lvl, SHOT_OWNER_ROBOT, r->type, dpos, dseg, krad, kdmg);
                continue;
            }
            if (d64_los_clear(lvl, gs, r->seg, r->pos, target->seg, target->pos)) {
                d64_fix mspd = D64_I2F(def && def->max_speed[diff] > 0u ? (int32_t)def->max_speed[diff] : 36);
                d64_vec3 to = d64_vec3_norm((d64_vec3){
                    target->pos.x - r->pos.x, target->pos.y - r->pos.y, target->pos.z - r->pos.z
                });
                d64_mat3 rm;
                r->fwd = smooth_turn_fwd(r->fwd, to);
                d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                r->up = rm.u;
                robot_move_towards(r, to, diff, mspd, 1);
                (void)step_robot_motion(lvl, r, def);
                continue;
            }
        }

        /* --- Boss periodic timers (teleport cooldown, cloak cycle, helper gating) --- */
        if (r->is_boss) {
            if (r->boss_tp_cd > 0u)
                r->boss_tp_cd--;
            if (r->awareness > 0u) {
                if (r->boss_cloak_timer > 0u) {
                    r->boss_cloak_timer--;
                } else if (r->cloak_type == 0u) {
                    r->cloak_type = 1u;
                    r->boss_cloak_timer = (r->boss_flag >= 21u) ? 210u : 120u; /* 7s D2 / 4s D1 */
                } else {
                    r->cloak_type = 0u;
                    r->boss_cloak_timer = (r->boss_flag >= 21u) ? 360u : 180u; /* 12s D2 / 6s D1 */
                }
                if (r->boss_gate_cd > 0u) {
                    r->boss_gate_cd--;
                } else {
                    r->boss_gate_cd = 240u;
                    boss_gate_helper(lvl, r);
                }
            }
        }

        /* --- Visual Sight (FOV cone + Portal-Walked LOS, staggered 1/4 when awareness == 0) --- */
        {
            d64_vec3 dir = { 0, 0, D64_FIX_ONE };

            if (best_p >= 0) {
                const d64_ship_t *target = &gs->players[best_p];
                int do_sight = (r->awareness > 0u) || (((gs->tick + (uint32_t)i) & 3u) == 0u);
                if (do_sight) {
                    dir = d64_vec3_norm((d64_vec3){
                        target->pos.x - r->pos.x, target->pos.y - r->pos.y, target->pos.z - r->pos.z
                    });
                    if (r->awareness > 0u || r->is_boss) {
                        has_los = d64_los_clear(lvl, gs, r->seg, r->pos, target->seg, target->pos);
                    } else {
                        int16_t fov_q14 = def ? def->fov_q14[diff] : 0;
                        int32_t dot_q14 = d64_vec3_dot(r->fwd, dir) >> 2;
                        if (dot_q14 >= (int32_t)fov_q14)
                            has_los = d64_los_clear(lvl, gs, r->seg, r->pos, target->seg, target->pos);
                    }
                    if (has_los) {
                        if (r->awareness < 2u) {
                            if (gs->robot_see_sfx_cd == 0u) {
                                emit_sfx(D64_SFX_ROBOT_SEE, SHOT_OWNER_ROBOT, r->pos);
                                gs->robot_see_sfx_cd = 12u;
                            }
                            r->awareness = 2u;
                        }
                        r->aware_decay   = 300u;
                        r->last_seen_seg = target->seg;
                        dist_i = (int32_t)d64_isqrt64((uint64_t)best_d2);
                    }
                }
            }

            if (!has_los && r->awareness > 0u) {
                if (r->aware_decay > 0u) {
                    r->aware_decay--;
                } else {
                    r->awareness--;
                    r->aware_decay = r->awareness > 0u ? 120u : 0u;
                    if (r->awareness == 0u) {
                        r->ai_state   = D64_AI_STILL;
                        r->burst_left = 0u;
                        r->path_seg   = 0xffffu;
                    }
                }
            }

            if (r->awareness == 0u) {
                r->ai_state = D64_AI_STILL;
            } else if (has_los && best_p >= 0) {
                const d64_ship_t *target = &gs->players[best_p];
                d64_fix mspd;
                uint8_t ev_lvl = def ? def->evade[diff] : 1u;
                int shot_near = (!r->is_boss) && incoming_player_shot_near(r->pos);
                int16_t fov_q14 = def ? def->fov_q14[diff] : 0;
                int facing_player = ((d64_vec3_dot(r->fwd, dir) >> 2) >= (int32_t)fov_q14);
                int32_t hp_ratio_q8 = (r->max_hp > 0 && r->hp > 0)
                                          ? (int32_t)(((int32_t)r->hp * 256) / (int32_t)r->max_hp)
                                          : 0;
                int did_evade = 0;
                d64_mat3 rm;

                if (hp_ratio_q8 > 256)
                    hp_ratio_q8 = 256;
                if (r->is_boss) {
                    mspd = def ? D64_I2F((int32_t)def->max_speed[diff]) : D64_I2F(18);
                    if (mspd > D64_I2F(18))
                        mspd = D64_I2F(18);
                } else {
                    mspd = D64_I2F(def && def->max_speed[diff] > 0u
                                       ? (int32_t)def->max_speed[diff]
                                       : (r->attack_type == 1u ? 36 : 22));
                }

                r->fwd = smooth_turn_fwd(r->fwd, dir);
                d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                r->up = rm.u;

                if (r->evade_dir == 0)
                    r->evade_dir = (i & 1u) ? 1 : -1;
                if (r->evade_timer > 0u)
                    r->evade_timer--;

                if (!r->still_guard && !r->is_boss && shot_near && ev_lvl > 0u && facing_player) {
                    robot_move_around(r, i, gs->tick, dir, &rm, (int)ev_lvl, mspd, hp_ratio_q8);
                    did_evade = 1;
                }

                if (r->attack_type == 1u) {
                    /* Melee Rush (Medium / Cloaked Lifters). */
                    r->ai_state = D64_AI_MELEE;
                    if (!r->still_guard) {
                        if (r->fire_cd > 0u && dist_i < 30) {
                            if ((((uint32_t)i + (gs->tick >> 3)) & 3u) == 0u)
                                robot_move_around(r, i, gs->tick, dir, &rm, -1, mspd, hp_ratio_q8);
                            else
                                robot_move_away(r, i, gs->tick, dir, &rm, 1u, mspd);
                        } else {
                            robot_move_towards(r, dir, diff, mspd, 1);
                        }
                    }
                    if (r->fire_cd > 0u) {
                        r->fire_cd--;
                    } else if (dist_i <= 12) {
                        static const int16_t k_claw_dmg[5] = { 5, 9, 12, 15, 18 };
                        uint8_t cdiff = gs->difficulty > 4u ? 4u : gs->difficulty;
                        int16_t claw_dmg = k_claw_dmg[cdiff];
                        damage_player_impulse((unsigned)best_p, SHOT_OWNER_ROBOT, claw_dmg, dir, 1);
                        if (r->d2_flags & D64_ROB_D2_EDRAIN)
                            gs->players[best_p].energy = (gs->players[best_p].energy > 12)
                                ? (int16_t)(gs->players[best_p].energy - 12) : 0;
                        r->fire_cd = 24u;
                        r->flash_ticks = 24u;
                        robot_set_anim(r, D64_AS_RECOIL, 10u);
                    }
                } else {
                    /* Ranged Combat & Authentic Movement Bands + Rapidfire Bursts. */
                    int32_t cdist = (def && def->circle_dist[diff] > 0u) ? (int32_t)def->circle_dist[diff] : 22;
                    r->ai_state = did_evade ? D64_AI_EVADE : D64_AI_COMBAT;
                    if (!r->still_guard && !did_evade) {
                        if (r->is_boss) {
                            if (dist_i > 45)
                                robot_move_towards(r, dir, diff, mspd, 0);
                            else
                                robot_move_around(r, i, gs->tick, dir, &rm, -1, mspd, hp_ratio_q8);
                        } else if (dist_i < cdist) {
                            robot_move_away(r, i, gs->tick, dir, &rm, 0u, mspd);
                        } else if (dist_i < cdist * 2) {
                            robot_move_around(r, i, gs->tick, dir, &rm, -1, mspd, hp_ratio_q8);
                        } else {
                            robot_move_towards(r, dir, diff, mspd, 0);
                        }
                    }

                    /* Rapidfire burst firing with real DWPN weapons & alternating gun_pts. */
                    if (r->burst_left > 0u) {
                        if (r->burst_cd > 0u) {
                            r->burst_cd--;
                        } else {
                            uint8_t wp_id = (def && def->weapon_type < D64_WPN_MAX) ? def->weapon_type : (r->is_boss ? 17u : 0u);
                            fire_robot_weapon(r, def, wb, diff, target->pos, dir);
                            r->burst_left--;
                            if (r->burst_left > 0u) {
                                r->burst_cd = (wp_id == 11u) ? 2u : 5u;
                            } else {
                                if (r->is_boss)
                                    r->fire_cd = 60u;
                                else if (def && def->fire_wait_ticks[diff] > 0u)
                                    r->fire_cd = def->fire_wait_ticks[diff];
                                else
                                    r->fire_cd = (uint16_t)(58u - diff * 6u);
                            }
                        }
                    } else {
                        if (r->fire_cd > 0u) {
                            r->fire_cd--;
                        } else if (d64_vec3_dot(r->fwd, dir) >= 56756) { /* within ~30 deg */
                            uint8_t rf = r->is_boss ? 3u
                                                    : ((def && def->rapidfire[diff] > 0u) ? def->rapidfire[diff] : 1u);
                            uint8_t wp_id = (def && def->weapon_type < D64_WPN_MAX) ? def->weapon_type : (r->is_boss ? 17u : 0u);
                            fire_robot_weapon(r, def, wb, diff, target->pos, dir);
                            if (rf > 1u) {
                                r->burst_left = (uint8_t)(rf - 1u);
                                r->burst_cd   = (wp_id == 11u) ? 2u : 5u;
                            } else {
                                if (r->is_boss)
                                    r->fire_cd = 60u;
                                else if (def && def->fire_wait_ticks[diff] > 0u)
                                    r->fire_cd = def->fire_wait_ticks[diff];
                                else
                                    r->fire_cd = (uint16_t)(58u - diff * 6u);
                            }
                        }
                    }
                }
            } else if (r->still_guard) {
                /* Stationary AIB_STILL guard holds its post when player is out of sight. */
                r->ai_state   = D64_AI_STILL;
                r->burst_left = 0u;
                if (r->fire_cd > 0u)
                    r->fire_cd--;
            } else {
                /* AI_PURSUE: aware, no direct LOS -> bounded BFS segment-graph pathfinding! */
                r->ai_state   = D64_AI_PURSUE;
                r->burst_left = 0u;
                if (r->fire_cd > 0u)
                    r->fire_cd--;
                if (r->path_cd > 0u)
                    r->path_cd--;
                if (lvl && lvl->loaded && r->last_seen_seg < lvl->hdr->nsegs) {
                    if (r->path_cd == 0u || r->path_seg == 0xffffu || r->path_seg == r->seg) {
                        r->path_seg = bfs_next_seg(lvl, r->seg, r->last_seen_seg);
                        r->path_cd  = 15u;
                    }
                    if (r->path_seg < lvl->hdr->nsegs && r->path_seg != r->seg) {
                        d64_vec3 wp = {
                            D64_I2F(lvl->segs[r->path_seg].sphere_center[0]),
                            D64_I2F(lvl->segs[r->path_seg].sphere_center[1]),
                            D64_I2F(lvl->segs[r->path_seg].sphere_center[2])
                        };
                        d64_vec3 pdir = d64_vec3_norm((d64_vec3){
                            wp.x - r->pos.x, wp.y - r->pos.y, wp.z - r->pos.z
                        });
                        d64_fix mspd;
                        if (r->is_boss) {
                            mspd = def ? D64_I2F((int32_t)def->max_speed[diff]) : D64_I2F(18);
                            if (mspd > D64_I2F(18))
                                mspd = D64_I2F(18);
                        } else {
                            mspd = D64_I2F(def && def->max_speed[diff] > 0u
                                               ? (int32_t)def->max_speed[diff]
                                               : (r->attack_type == 1u ? 32 : 20));
                        }
                        if (!r->still_guard) {
                            d64_mat3 rm;
                            r->fwd = smooth_turn_fwd(r->fwd, pdir);
                            d64_mat3_from_fwd_up(&rm, r->fwd, r->up);
                            r->up = rm.u;
                            robot_move_towards(r, pdir, diff, mspd, 0);
                        }
                    }
                }
            }
        }

        /* Advance articulated submodel joint pose state machine. */
        {
            uint32_t step = (r->attack_type == 1u || r->anim_state == D64_AS_FLINCH ||
                             r->anim_state == D64_AS_RECOIL) ? 28u : 16u;
            if ((uint32_t)r->anim_t + step >= 255u)
                r->anim_t = 255u;
            else
                r->anim_t = (uint8_t)(r->anim_t + step);

            if (r->anim_hold > 0u) {
                r->anim_hold--;
            } else if (r->ai_state == D64_AI_STILL) {
                robot_set_anim(r, D64_AS_REST, 0u);
            } else if (r->attack_type == 1u) {
                if (has_los && dist_i <= 26 && r->fire_cd == 0u)
                    robot_set_anim(r, D64_AS_FIRE, 0u);
                else
                    robot_set_anim(r, D64_AS_ALERT, 0u);
            } else if (r->anim_state == D64_AS_FIRE) {
                robot_set_anim(r, D64_AS_RECOIL, 6u);
            } else if (r->anim_state != D64_AS_ALERT) {
                robot_set_anim(r, D64_AS_ALERT, 0u);
            }
        }

        if (step_robot_motion(lvl, r, def)) {
            r->evade_dir   = (int8_t)-r->evade_dir;
            r->evade_timer = 30u;
        }
    }

    collide_ships_and_robots(lvl);

    /* 2. Projectiles (stuck flares, armed prox bombs, homing, substepped fast bolts, smart children). */
    {
        uint64_t active_start = 0u;
        for (s_idx = 0u; s_idx < D64_MAX_SHOTS; ++s_idx) {
            if (gs->shots[s_idx].active)
                active_start |= (uint64_t)1u << s_idx;
        }
        for (s_idx = 0u; s_idx < D64_MAX_SHOTS; ++s_idx) {
            d64_shot_t *sh = &gs->shots[s_idx];
            d64_fix max_v;
            int sub, nsub;
            if (!(active_start & ((uint64_t)1u << s_idx)) || !sh->active)
                continue;
            if (sh->ttl == 0u) {
                if (!sh->stuck &&
                    (sh->splash > 0u ||
                     sh->kind == D64_SHOT_SMART ||
                     sh->kind == D64_SHOT_PROX ||
                     sh->kind == D64_SHOT_SMART_MINE ||
                     sh->kind == D64_SHOT_EARTHSHAKER ||
                     sh->kind == D64_SHOT_FLASH)) {
                    detonate_shot(lvl, sh, sh->pos);
                } else {
                    sh->active = 0u;
                }
                continue;
            }
            sh->ttl--;

            /* Stuck flares remain pinned to walls illuminating the tunnel until ttl == 0. */
            if (sh->stuck)
                continue;

            /* Proximity Bombs & Smart Mines drift & bounce gently, wait arm_ticks, then detonate
             * when an enemy enters trigger radius (14 u Prox / 18 u Smart Mine). */
            if (sh->kind == D64_SHOT_PROX || sh->kind == D64_SHOT_SMART_MINE) {
                int32_t trig_r = (sh->kind == D64_SHOT_SMART_MINE) ? 18 : 14;
                int32_t trig_r2 = trig_r * trig_r;
                if (sh->vel.x != 0 || sh->vel.y != 0 || sh->vel.z != 0) {
                    d64_vec3 prev = sh->pos;
                    sh->pos.x += sh->vel.x;
                    sh->pos.y += sh->vel.y;
                    sh->pos.z += sh->vel.z;
                    sh->seg = track_segment(lvl, sh->seg, sh->pos);
                    (void)collide_sphere_segment(lvl, sh->seg, prev, &sh->pos, &sh->vel,
                                                 D64_I2F(3), 12, NULL, NULL);
                    sh->seg = track_segment(lvl, sh->seg, sh->pos);
                    sh->vel.x -= sh->vel.x >> 3;
                    sh->vel.y -= sh->vel.y >> 3;
                    sh->vel.z -= sh->vel.z >> 3;
                    if (d64_fix_abs(sh->vel.x) < 256) sh->vel.x = 0;
                    if (d64_fix_abs(sh->vel.y) < 256) sh->vel.y = 0;
                    if (d64_fix_abs(sh->vel.z) < 256) sh->vel.z = 0;
                }
                if (sh->arm_ticks > 0u) {
                    sh->arm_ticks--;
                    continue;
                }
                if (sh->owner < gs->player_count) {
                    int trig = 0;
                    for (i = 0u; i < gs->nrobots; ++i) {
                        d64_robot_t *bot = &gs->robots[i];
                        int32_t dx, dy, dz;
                        if (!bot->active || (bot->d2_flags & D64_ROB_D2_COMPANION)) continue;
                        dx = D64_F2I(sh->pos.x - bot->pos.x);
                        dy = D64_F2I(sh->pos.y - bot->pos.y);
                        dz = D64_F2I(sh->pos.z - bot->pos.z);
                        if (dx * dx + dy * dy + dz * dz <= trig_r2) {
                            damage_robot_ex(lvl, bot, sh->owner, (int16_t)(sh->damage / 2), 1);
                            detonate_shot(lvl, sh, sh->pos);
                            trig = 1;
                            break;
                        }
                    }
                    if (!trig && gs->player_count > 1u &&
                        (gs->match.mode == D64_MODE_ANARCHY || gs->match.mode == D64_MODE_TEAM_ANARCHY)) {
                        unsigned p;
                        for (p = 0u; p < gs->player_count; ++p) {
                            int32_t dx, dy, dz;
                            if (p == sh->owner || !gs->players[p].alive) continue;
                            if (gs->match.mode == D64_MODE_TEAM_ANARCHY &&
                                gs->players[p].team == gs->players[sh->owner].team)
                                continue;
                            dx = D64_F2I(sh->pos.x - gs->players[p].pos.x);
                            dy = D64_F2I(sh->pos.y - gs->players[p].pos.y);
                            dz = D64_F2I(sh->pos.z - gs->players[p].pos.z);
                            if (dx * dx + dy * dy + dz * dz <= trig_r2) {
                                damage_player_impulse(p, sh->owner, sh->damage, (d64_vec3){ 0, 0, 0 }, 1);
                                detonate_shot(lvl, sh, sh->pos);
                                trig = 1;
                                break;
                            }
                        }
                    }
                    if (!trig && sh->kind == D64_SHOT_PROX && gs->players[sh->owner].alive) {
                        int32_t dx = D64_F2I(sh->pos.x - gs->players[sh->owner].pos.x);
                        int32_t dy = D64_F2I(sh->pos.y - gs->players[sh->owner].pos.y);
                        int32_t dz = D64_F2I(sh->pos.z - gs->players[sh->owner].pos.z);
                        if (dx * dx + dy * dy + dz * dz <= trig_r2) {
                            damage_player_impulse(sh->owner, sh->owner, sh->damage, (d64_vec3){ 0, 0, 0 }, 1);
                            detonate_shot(lvl, sh, sh->pos);
                        }
                    }
                } else {
                    /* Robot-owned Prox Bombs (W51) & Smart Mines (W53) detonate when player enters radius. */
                    unsigned p;
                    for (p = 0u; p < gs->player_count; ++p) {
                        int32_t dx, dy, dz;
                        if (!gs->players[p].alive) continue;
                        dx = D64_F2I(sh->pos.x - gs->players[p].pos.x);
                        dy = D64_F2I(sh->pos.y - gs->players[p].pos.y);
                        dz = D64_F2I(sh->pos.z - gs->players[p].pos.z);
                        if (dx * dx + dy * dy + dz * dz <= trig_r2) {
                            damage_player_impulse(p, SHOT_OWNER_ROBOT, sh->damage, (d64_vec3){ 0, 0, 0 }, 1);
                            detonate_shot(lvl, sh, sh->pos);
                            break;
                        }
                    }
                }
                continue;
            }

            /* Homing projectiles steer toward nearest hostile target (high rate for Guided). */
            if (sh->homing) {
                if (sh->owner < gs->player_count) {
                    int best = -1;
                    int32_t bd2 = 180 * 180;
                    for (i = 0u; i < gs->nrobots; ++i) {
                        int32_t dx, dy, dz, d2;
                        if (!gs->robots[i].active || (gs->robots[i].d2_flags & D64_ROB_D2_COMPANION))
                            continue;
                        dx = D64_F2I(gs->robots[i].pos.x - sh->pos.x);
                        dy = D64_F2I(gs->robots[i].pos.y - sh->pos.y);
                        dz = D64_F2I(gs->robots[i].pos.z - sh->pos.z);
                        d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 < bd2) {
                            if (sh->homing < 2u ||
                                d64_los_clear(lvl, gs, sh->seg, sh->pos, gs->robots[i].seg, gs->robots[i].pos)) {
                                bd2 = d2;
                                best = (int)i;
                            }
                        }
                    }
                    if (best >= 0) {
                        d64_vec3 to = d64_vec3_norm((d64_vec3){
                            gs->robots[best].pos.x - sh->pos.x,
                            gs->robots[best].pos.y - sh->pos.y,
                            gs->robots[best].pos.z - sh->pos.z
                        });
                        d64_fix spd = d64_vec3_len(sh->vel);
                        if (spd < D64_I2F(2)) spd = D64_I2F(3);
                        if (sh->homing >= 2u) {
                            /* Guided missile: agile high-turn-rate tracking */
                            sh->vel.x = (sh->vel.x + d64_fix_mul(to.x, spd)) >> 1;
                            sh->vel.y = (sh->vel.y + d64_fix_mul(to.y, spd)) >> 1;
                            sh->vel.z = (sh->vel.z + d64_fix_mul(to.z, spd)) >> 1;
                        } else {
                            sh->vel.x = (sh->vel.x * 3 + d64_fix_mul(to.x, spd)) >> 2;
                            sh->vel.y = (sh->vel.y * 3 + d64_fix_mul(to.y, spd)) >> 2;
                            sh->vel.z = (sh->vel.z * 3 + d64_fix_mul(to.z, spd)) >> 2;
                        }
                    }
                } else {
                    int best = -1;
                    int32_t bd2 = 180 * 180;
                    unsigned p;
                    for (p = 0u; p < gs->player_count; ++p) {
                        int32_t dx, dy, dz, d2;
                        if (!gs->players[p].alive || gs->players[p].cloak_ticks > 0u) continue;
                        dx = D64_F2I(gs->players[p].pos.x - sh->pos.x);
                        dy = D64_F2I(gs->players[p].pos.y - sh->pos.y);
                        dz = D64_F2I(gs->players[p].pos.z - sh->pos.z);
                        d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 < bd2) { bd2 = d2; best = (int)p; }
                    }
                    if (best >= 0) {
                        d64_vec3 to = d64_vec3_norm((d64_vec3){
                            gs->players[best].pos.x - sh->pos.x,
                            gs->players[best].pos.y - sh->pos.y,
                            gs->players[best].pos.z - sh->pos.z
                        });
                        d64_fix spd = d64_vec3_len(sh->vel);
                        if (spd < D64_I2F(2)) spd = D64_I2F(3);
                        sh->vel.x = (sh->vel.x * 7 + d64_fix_mul(to.x, spd)) >> 3;
                        sh->vel.y = (sh->vel.y * 7 + d64_fix_mul(to.y, spd)) >> 3;
                        sh->vel.z = (sh->vel.z * 7 + d64_fix_mul(to.z, spd)) >> 3;
                    }
                }
            }

            max_v = d64_fix_abs(sh->vel.x);
            if (d64_fix_abs(sh->vel.y) > max_v) max_v = d64_fix_abs(sh->vel.y);
            if (d64_fix_abs(sh->vel.z) > max_v) max_v = d64_fix_abs(sh->vel.z);
            nsub = (max_v > D64_I2F(12)) ? 4 : ((max_v > D64_I2F(6)) ? 2 : 1);

            int hit = 0;
            for (sub = 0; sub < nsub && sh->active && !sh->stuck && !hit; ++sub) {
                d64_vec3 prev_pos = sh->pos;
                d64_fix step_x = (nsub == 4) ? (sh->vel.x >> 2) : ((nsub == 2) ? (sh->vel.x >> 1) : sh->vel.x);
                d64_fix step_y = (nsub == 4) ? (sh->vel.y >> 2) : ((nsub == 2) ? (sh->vel.y >> 1) : sh->vel.y);
                d64_fix step_z = (nsub == 4) ? (sh->vel.z >> 2) : ((nsub == 2) ? (sh->vel.z >> 1) : sh->vel.z);
                sh->pos.x += step_x;
                sh->pos.y += step_y;
                sh->pos.z += step_z;
                sh->seg = track_segment(lvl, sh->seg, sh->pos);

                if (lvl && lvl->loaded && sh->seg < lvl->hdr->nsegs) {
                    const d64_seg_t *s = &lvl->segs[sh->seg];
                    uint16_t c;
                    for (c = 0u; c < s->coll_count; ++c) {
                        const d64_coll_tri_t *ct = &lvl->coll[s->coll_first + c];
                        if (plane_dist_q14(ct->n, ct->d, sh->pos) < 0) {
                            uint8_t hit_side = (uint8_t)(ct->side_flags & 7u);
                            int hit_sw = check_shot_hit_side(lvl, sh->seg, hit_side, prev_pos, sh->owner);
                            if (sh->kind == D64_SHOT_FLARE) {
                                sh->pos   = prev_pos;
                                sh->stuck = 1u;
                                sh->vel   = (d64_vec3){ 0, 0, 0 };
                                if (!hit_sw)
                                    emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                            } else {
                                int do_bounce = (sh->bounces_left > 0u);
                                d64_vec3 n_fix = {
                                    (d64_fix)ct->n[0] << 2,
                                    (d64_fix)ct->n[1] << 2,
                                    (d64_fix)ct->n[2] << 2
                                };
                                {
                                    d64_vec3 hit_pt = prev_pos;
                                    int32_t d_prev = plane_dist_q14(ct->n, ct->d, prev_pos);
                                    int32_t d_cur  = plane_dist_q14(ct->n, ct->d, sh->pos);
                                    int heavy;
                                    if (d_prev > 0 && d_prev > d_cur) {
                                        int64_t den = (int64_t)d_prev - (int64_t)d_cur;
                                        hit_pt.x = prev_pos.x + (d64_fix)(((int64_t)(sh->pos.x - prev_pos.x) * d_prev) / den);
                                        hit_pt.y = prev_pos.y + (d64_fix)(((int64_t)(sh->pos.y - prev_pos.y) * d_prev) / den);
                                        hit_pt.z = prev_pos.z + (d64_fix)(((int64_t)(sh->pos.z - prev_pos.z) * d_prev) / den);
                                    }
                                    heavy = (sh->splash > 0u ||
                                             sh->kind == D64_SHOT_PLASMA ||
                                             sh->kind == D64_SHOT_FUSION ||
                                             sh->kind == D64_SHOT_PHOENIX ||
                                             sh->kind == D64_SHOT_CONCUSSION ||
                                             sh->kind == D64_SHOT_HOMING ||
                                             sh->kind == D64_SHOT_SMART ||
                                             sh->kind == D64_SHOT_MEGA ||
                                             sh->kind == D64_SHOT_FLASH ||
                                             sh->kind == D64_SHOT_GUIDED ||
                                             sh->kind == D64_SHOT_MERCURY ||
                                             sh->kind == D64_SHOT_EARTHSHAKER ||
                                             sh->kind == D64_SHOT_SHAKER_SUB ||
                                             sh->kind == D64_SHOT_SMART_PLASMA);
                                    spawn_decal(hit_pt, n_fix, sh->seg, heavy ? 5u : 2u, heavy ? 1u : 0u);
                                }
                                if (do_bounce && sh->kind == D64_SHOT_GUIDED) {
                                    /* Guided missile: 1 glancing wall bounce (dot > -1/6), direct hit detonates. */
                                    d64_vec3 vdir = d64_vec3_norm(sh->vel);
                                    if (d64_vec3_dot(vdir, n_fix) <= -10922) {
                                        sh->bounces_left = 0u;
                                        do_bounce = 0;
                                    }
                                }
                                if (do_bounce) {
                                    d64_fix vn = d64_vec3_dot(sh->vel, n_fix);
                                    if (vn < 0) {
                                        d64_fix two_vn = vn * 2;
                                        sh->vel.x -= d64_fix_mul(n_fix.x, two_vn);
                                        sh->vel.y -= d64_fix_mul(n_fix.y, two_vn);
                                        sh->vel.z -= d64_fix_mul(n_fix.z, two_vn);
                                    }
                                    sh->pos.x = prev_pos.x + (n_fix.x >> 2);
                                    sh->pos.y = prev_pos.y + (n_fix.y >> 2);
                                    sh->pos.z = prev_pos.z + (n_fix.z >> 2);
                                    sh->bounces_left--;
                                    spawn_fx_ex(prev_pos, sh->seg, 6u, 4u, D64_SPR_SPARK_1, D64_FX_TRANSLUCENT);
                                    emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                } else {
                                    if (!hit_sw && sh->splash == 0u)
                                        emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                    detonate_shot(lvl, sh, prev_pos);
                                }
                            }
                            hit = 1;
                            break;
                        }
                    }
                    if (hit) break;
                    /* Blocking portals (doors, closed/blastable walls, forcefields, portal switches):
                     * checked for BOTH player shots and robot shots inside the substep loop! */
                    for (c = 0u; c < s->portal_count; ++c) {
                        const d64_portal_t *pt = &lvl->portals[s->portal_first + c];
                        if (!d64_door_blocks(gs, pt->door_idx))
                            continue;
                        if (plane_dist_q14(pt->plane_n, pt->plane_d, sh->pos) < 0) {
                            d64_door_t *dr = (pt->door_idx < gs->ndoors) ? &gs->doors[pt->door_idx] : NULL;
                            d64_vec3 n_fix = {
                                (d64_fix)pt->plane_n[0] << 2,
                                (d64_fix)pt->plane_n[1] << 2,
                                (d64_fix)pt->plane_n[2] << 2
                            };
                            if (sh->owner < gs->player_count) {
                                int hit_sw = check_shot_hit_side(lvl, sh->seg, pt->side, prev_pos, sh->owner);
                                /* Energy weapons (not matter, not flares) bounce off active forcefields! */
                                if (dr && is_active_forcefield(dr) && !sh->is_matter &&
                                    sh->kind != D64_SHOT_FLARE) {
                                    d64_fix vn = d64_vec3_dot(sh->vel, n_fix);
                                    if (vn < 0) {
                                        d64_fix two_vn = vn * 2;
                                        sh->vel.x -= d64_fix_mul(n_fix.x, two_vn);
                                        sh->vel.y -= d64_fix_mul(n_fix.y, two_vn);
                                        sh->vel.z -= d64_fix_mul(n_fix.z, two_vn);
                                    }
                                    sh->pos.x = prev_pos.x + (n_fix.x >> 2);
                                    sh->pos.y = prev_pos.y + (n_fix.y >> 2);
                                    sh->pos.z = prev_pos.z + (n_fix.z >> 2);
                                    sh->ttl = (sh->ttl > 15u) ? (uint16_t)(sh->ttl - 15u) : 0u;
                                    spawn_fx_ex(prev_pos, sh->seg, 6u, 5u, D64_SPR_SPARK_3, D64_FX_TRANSLUCENT);
                                    emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                    hit = 1;
                                    break;
                                }
                                if (dr && dr->wall_type == D64_WALL_BLASTABLE) {
                                    dr->hp = (int16_t)(dr->hp - sh->damage);
                                    if (dr->hp <= 0) {
                                        dr->state     = 2u;
                                        dr->open_frac = 30u;
                                        gs->doors_opened++;
                                        emit_sfx(D64_SFX_EXPLODE, sh->owner, prev_pos);
                                        spawn_fx(prev_pos, sh->seg, 12u, 12u);
                                        d64_game_notify("WALL DESTROYED!");
                                    } else {
                                        emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                    }
                                } else if (dr && dr->wall_type == D64_WALL_DOOR) {
                                    (void)try_open_door(dr, &gs->players[sh->owner], sh->owner);
                                }
                                if (sh->kind == D64_SHOT_FLARE) {
                                    sh->pos   = prev_pos;
                                    sh->stuck = 1u;
                                    sh->vel   = (d64_vec3){ 0, 0, 0 };
                                    if (!hit_sw)
                                        emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                } else {
                                    int do_bounce = (sh->bounces_left > 0u);
                                    if (do_bounce && sh->kind == D64_SHOT_GUIDED) {
                                        d64_vec3 vdir = d64_vec3_norm(sh->vel);
                                        if (d64_vec3_dot(vdir, n_fix) <= -10922) {
                                            sh->bounces_left = 0u;
                                            do_bounce = 0;
                                        }
                                    }
                                    if (do_bounce) {
                                        d64_fix vn = d64_vec3_dot(sh->vel, n_fix);
                                        if (vn < 0) {
                                            d64_fix two_vn = vn * 2;
                                            sh->vel.x -= d64_fix_mul(n_fix.x, two_vn);
                                            sh->vel.y -= d64_fix_mul(n_fix.y, two_vn);
                                            sh->vel.z -= d64_fix_mul(n_fix.z, two_vn);
                                        }
                                        sh->pos.x = prev_pos.x + (n_fix.x >> 2);
                                        sh->pos.y = prev_pos.y + (n_fix.y >> 2);
                                        sh->pos.z = prev_pos.z + (n_fix.z >> 2);
                                        sh->bounces_left--;
                                        spawn_fx_ex(prev_pos, sh->seg, 6u, 4u, D64_SPR_SPARK_1, D64_FX_TRANSLUCENT);
                                        emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                    } else {
                                        if (!hit_sw && sh->splash == 0u &&
                                            (!dr || dr->wall_type != D64_WALL_BLASTABLE))
                                            emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                        detonate_shot(lvl, sh, prev_pos);
                                    }
                                }
                            } else {
                                /* Robot shot hitting closed portal: Phoenix W44/W45 bounces while bounces_left > 0. */
                                if (sh->bounces_left > 0u) {
                                    d64_fix vn = d64_vec3_dot(sh->vel, n_fix);
                                    if (vn < 0) {
                                        d64_fix two_vn = vn * 2;
                                        sh->vel.x -= d64_fix_mul(n_fix.x, two_vn);
                                        sh->vel.y -= d64_fix_mul(n_fix.y, two_vn);
                                        sh->vel.z -= d64_fix_mul(n_fix.z, two_vn);
                                    }
                                    sh->pos.x = prev_pos.x + (n_fix.x >> 2);
                                    sh->pos.y = prev_pos.y + (n_fix.y >> 2);
                                    sh->pos.z = prev_pos.z + (n_fix.z >> 2);
                                    sh->bounces_left--;
                                    spawn_fx_ex(prev_pos, sh->seg, 6u, 4u, D64_SPR_SPARK_1, D64_FX_TRANSLUCENT);
                                    emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                } else {
                                    if (sh->splash == 0u)
                                        emit_sfx(D64_SFX_HIT, sh->owner, prev_pos);
                                    detonate_shot(lvl, sh, prev_pos);
                                }
                            }
                            hit = 1;
                            break;
                        }
                    }
                    if (hit) break;
                }

                /* Weapon shots can shoot & detonate active Proximity Bombs! */
                if (sh->kind != D64_SHOT_FLARE) {
                    unsigned b_idx;
                    for (b_idx = 0u; b_idx < D64_MAX_SHOTS; ++b_idx) {
                        d64_shot_t *bomb = &gs->shots[b_idx];
                        int32_t dx, dy, dz;
                        if (b_idx == s_idx || !bomb->active ||
                            (bomb->kind != D64_SHOT_PROX && bomb->kind != D64_SHOT_SMART_MINE))
                            continue;
                        if (bomb->owner == sh->owner &&
                            bomb->arm_ticks >= ((bomb->kind == D64_SHOT_SMART_MINE) ? 28u : 58u))
                            continue;
                        dx = D64_F2I(sh->pos.x - bomb->pos.x);
                        dy = D64_F2I(sh->pos.y - bomb->pos.y);
                        dz = D64_F2I(sh->pos.z - bomb->pos.z);
                        if (dx * dx + dy * dy + dz * dz < 6 * 6) {
                            detonate_shot(lvl, bomb, bomb->pos);
                            if (!sh->persistent) {
                                detonate_shot(lvl, sh, prev_pos);
                                hit = 1;
                            }
                            break;
                        }
                    }
                    if (hit) break;
                }

                if (sh->owner < gs->player_count) {
                    uint16_t r_idx;
                    for (r_idx = 0u; r_idx < gs->nrobots; ++r_idx) {
                        d64_robot_t *bot = &gs->robots[r_idx];
                        int32_t dx, dy, dz, hit_r;
                        if (!bot->active || (bot->d2_flags & D64_ROB_D2_COMPANION)) continue;
                        if (sh->persistent && sh->last_hit_r == (uint8_t)r_idx)
                            continue;
                        hit_r = (bot->radius >= 3u) ? ((int32_t)bot->radius + 3)
                                                    : ((bot->ent_type == D64_ENT_REACTOR || bot->is_boss) ? 16 : 10);
                        dx = D64_F2I(sh->pos.x - bot->pos.x);
                        dy = D64_F2I(sh->pos.y - bot->pos.y);
                        dz = D64_F2I(sh->pos.z - bot->pos.z);
                        if (dx * dx + dy * dy + dz * dz < hit_r * hit_r) {
                            int16_t hit_dmg = sh->damage;
                            if (sh->kind == D64_SHOT_GAUSS && bot->is_boss) {
                                uint8_t bdiff = gs->difficulty > 4u ? 4u : gs->difficulty;
                                hit_dmg = (int16_t)(((int32_t)hit_dmg * (int32_t)(10u - bdiff)) / 10);
                                if (hit_dmg < 1) hit_dmg = 1;
                            }
                            damage_robot_ex(lvl, bot, sh->owner, hit_dmg, sh->is_matter);
                            if (sh->persistent) {
                                sh->last_hit_r = (uint8_t)r_idx;
                                spawn_fx_ex(prev_pos, sh->seg, 12u, 6u,
                                            D64_SPR_FUSION_HIT, D64_FX_TRANSLUCENT);
                            } else {
                                detonate_shot(lvl, sh, prev_pos);
                                hit = 1;
                                break;
                            }
                        }
                    }
                    if (hit) break;
                    if (gs->player_count > 1u &&
                        (gs->match.mode == D64_MODE_ANARCHY || gs->match.mode == D64_MODE_TEAM_ANARCHY ||
                         (gs->match.flags & D64_MATCH_FRIENDLY_FIRE))) {
                        unsigned p;
                        for (p = 0u; p < gs->player_count; ++p) {
                            int32_t dx, dy, dz;
                            if (p == sh->owner || !gs->players[p].alive) continue;
                            if (sh->persistent && sh->last_hit_r == (uint8_t)(0x80u | p))
                                continue;
                            if (gs->match.mode == D64_MODE_TEAM_ANARCHY &&
                                gs->players[p].team == gs->players[sh->owner].team)
                                continue;
                            dx = D64_F2I(sh->pos.x - gs->players[p].pos.x);
                            dy = D64_F2I(sh->pos.y - gs->players[p].pos.y);
                            dz = D64_F2I(sh->pos.z - gs->players[p].pos.z);
                            if (dx * dx + dy * dy + dz * dz < 9 * 9) {
                                d64_vec3 hdir = d64_vec3_norm(sh->vel);
                                int16_t pdmg = sh->damage;
                                if (gs->match.mode != D64_MODE_COOP) {
                                    if (sh->kind == D64_SHOT_HELIX)
                                        pdmg = (int16_t)((pdmg * 3 + 2) / 4);
                                    else if (sh->kind == D64_SHOT_PHOENIX)
                                        pdmg = (int16_t)((pdmg * 3 + 2) / 5);
                                    if (pdmg < 1) pdmg = 1;
                                }
                                damage_player_impulse(p, sh->owner, pdmg, hdir, 1);
                                if (sh->persistent) {
                                    sh->last_hit_r = (uint8_t)(0x80u | p);
                                    spawn_fx_ex(prev_pos, sh->seg, 12u, 6u,
                                                D64_SPR_FUSION_HIT, D64_FX_TRANSLUCENT);
                                } else {
                                    detonate_shot(lvl, sh, prev_pos);
                                    hit = 1;
                                    break;
                                }
                            }
                        }
                    }
                } else {
                    unsigned p;
                    for (p = 0u; p < gs->player_count; ++p) {
                        int32_t dx, dy, dz;
                        if (!gs->players[p].alive) continue;
                        dx = D64_F2I(sh->pos.x - gs->players[p].pos.x);
                        dy = D64_F2I(sh->pos.y - gs->players[p].pos.y);
                        dz = D64_F2I(sh->pos.z - gs->players[p].pos.z);
                        if (dx * dx + dy * dy + dz * dz < 8 * 8) {
                            d64_vec3 hdir = d64_vec3_norm(sh->vel);
                            damage_player_impulse(p, SHOT_OWNER_ROBOT, sh->damage, hdir, 1);
                            detonate_shot(lvl, sh, prev_pos);
                            hit = 1;
                            break;
                        }
                    }
                }
            }
        }
    }
}

void d64_game_tick_inputs(const d64_level_view_t *lvl, const d64_input_t *inputs, uint8_t input_count)
{
    unsigned p;
    if (!gs || gs->match_over || gs->level_complete || gs->game_over)
        return;
    gs->sfx_events = 0u;
    gs->sfx_qcount = 0u;
    if (gs->robot_see_sfx_cd > 0u)
        gs->robot_see_sfx_cd--;
    gs->tick++;
    if (gs->hud_msg_ticks > 0u)
        gs->hud_msg_ticks--;
    if (gs->shake_ticks > 0u)
        gs->shake_ticks--;
    if (gs->omega_bolt_ttl > 0u)
        gs->omega_bolt_ttl--;

    if (gs->exit_seq_active) {
        const d64_input_t *p1_in = (inputs && input_count > 0u) ? &inputs[0] : NULL;
        d64_ship_t *sh = &gs->players[0];

        if (gs->exit_seq_ticks >= 20u && p1_in &&
            (p1_in->buttons & (D64_BTN_A | D64_BTN_START))) {
            gs->level_complete = 1u;
            d64_game_notify("MINE EXITED! LEVEL COMPLETE!");
            return;
        }

        gs->exit_seq_ticks++;
        gs->exit_stage_ticks++;
        tick_fx_and_matcens(lvl);
        tick_debris(lvl);

        /* Advance giant exterior exit explosion & flip POF[41] -> POF[42] at half-life. */
        if (gs->exit_expl_active) {
            gs->exit_expl_ticks++;
            if (gs->exit_expl_ticks == 18u) {
                gs->exit_mine_destroyed = 1u;
                emit_sfx(D64_SFX_EXPLODE, 0u, gs->exit_expl_pos);
            }
            if (gs->exit_expl_ticks >= 36u)
                gs->exit_expl_active = 0u;
        }

        if (gs->exit_stage == D64_EXIT_FLYTHROUGH) {
            /* Stage 1: 1st-person autopilot down first 1/3 of exit tunnel at 50 u/s. */
            d64_vec3 dir = sh->orient.f;
            d64_vec3 blended;
            gs->shake_ticks = 4u;
            exit_advance_along_chain(lvl, &sh->pos, &sh->seg, &gs->exit_chain_idx, &dir, D64_I2F(50));

            blended = (d64_vec3){
                (sh->orient.f.x * 3 + dir.x) >> 2,
                (sh->orient.f.y * 3 + dir.y) >> 2,
                (sh->orient.f.z * 3 + dir.z) >> 2
            };
            if (blended.x != 0 || blended.y != 0 || blended.z != 0) {
                d64_fix turn_r = d64_vec3_dot(sh->orient.r, dir);
                sh->orient.f = d64_vec3_norm(blended);
                d64_mat3_orthonormalize(&sh->orient);
                if (turn_r > 4096)
                    d64_mat3_rotate_local(&sh->orient, 0, 0, -220);
                else if (turn_r < -4096)
                    d64_mat3_rotate_local(&sh->orient, 0, 0, 220);
            }

            gs->exit_cam_pos    = sh->pos;
            gs->exit_cam_orient = sh->orient;
            gs->exit_cam_seg    = sh->seg;

            if ((gs->exit_stage_ticks % 7u) == 0u) {
                uint32_t rng = gs->tick * 1664525u + 1013904223u;
                int32_t sx = (rng & (1u << 16)) ? 8 : -8;
                int32_t sy = (rng & (1u << 17)) ? 5 : -5;
                d64_vec3 fx_pos = {
                    sh->pos.x + d64_fix_mul(sh->orient.f.x, D64_I2F(22)) +
                        d64_fix_mul(sh->orient.r.x, D64_I2F(sx)) + d64_fix_mul(sh->orient.u.x, D64_I2F(sy)),
                    sh->pos.y + d64_fix_mul(sh->orient.f.y, D64_I2F(22)) +
                        d64_fix_mul(sh->orient.r.y, D64_I2F(sx)) + d64_fix_mul(sh->orient.u.y, D64_I2F(sy)),
                    sh->pos.z + d64_fix_mul(sh->orient.f.z, D64_I2F(22)) +
                        d64_fix_mul(sh->orient.r.z, D64_I2F(sx)) + d64_fix_mul(sh->orient.u.z, D64_I2F(sy))
                };
                uint16_t fx_seg = ((uint8_t)(gs->exit_chain_idx + 1u) < gs->exit_chain_len)
                                      ? gs->exit_chain[gs->exit_chain_idx + 1u] : sh->seg;
                spawn_fx(fx_pos, fx_seg, 10u, 8u);
            }
            if ((gs->exit_stage_ticks % 12u) == 0u) {
                d64_vec3 fx_pos = {
                    sh->pos.x - d64_fix_mul(sh->orient.f.x, D64_I2F(12)),
                    sh->pos.y - d64_fix_mul(sh->orient.f.y, D64_I2F(12)),
                    sh->pos.z - d64_fix_mul(sh->orient.f.z, D64_I2F(12))
                };
                uint16_t fx_seg = (gs->exit_chain_idx > 0u)
                                      ? gs->exit_chain[gs->exit_chain_idx - 1u] : sh->seg;
                spawn_fx(fx_pos, fx_seg, 14u, 14u);
            }
            if ((gs->exit_stage_ticks % 18u) == 0u)
                emit_sfx(D64_SFX_EXPLODE, 0u, sh->pos);

            if (gs->exit_chain_idx >= gs->exit_transition_idx || gs->exit_stage_ticks >= 90u) {
                /* Transition Stage 1 -> Stage 2: spawn front-facing camera ~7 u AHEAD of ship! */
                uint8_t cidx = gs->exit_chain_idx;
                d64_vec3 ahead_wp, fwd_dir;
                if ((uint8_t)(cidx + 1u) < gs->exit_chain_len)
                    cidx++;
                gs->exit_stage         = D64_EXIT_LOOKBACK;
                gs->exit_stage_ticks   = 0u;
                gs->exit_cam_chain_idx = cidx;
                ahead_wp = seg_center_fix(lvl, gs->exit_chain[cidx]);
                fwd_dir  = (d64_vec3){ ahead_wp.x - sh->pos.x, ahead_wp.y - sh->pos.y, ahead_wp.z - sh->pos.z };
                fwd_dir  = (fwd_dir.x || fwd_dir.y || fwd_dir.z) ? d64_vec3_norm(fwd_dir) : sh->orient.f;
                gs->exit_cam_pos = (d64_vec3){
                    sh->pos.x + d64_fix_mul(fwd_dir.x, D64_I2F(7)) + d64_fix_mul(sh->orient.r.x, D64_I2F(3)),
                    sh->pos.y + d64_fix_mul(fwd_dir.y, D64_I2F(7)) + d64_fix_mul(sh->orient.r.y, D64_I2F(3)),
                    sh->pos.z + d64_fix_mul(fwd_dir.z, D64_I2F(7)) + d64_fix_mul(sh->orient.r.z, D64_I2F(3))
                };
                if (lvl && lvl->loaded) {
                    uint16_t cs = track_segment(lvl, sh->seg, gs->exit_cam_pos);
                    gs->exit_cam_seg = (cs < lvl->hdr->nsegs) ? cs : gs->exit_chain[cidx];
                }
                gs->exit_cam_orient.f = (d64_vec3){ -fwd_dir.x, -fwd_dir.y, -fwd_dir.z };
                gs->exit_cam_orient.r = (d64_vec3){ -sh->orient.r.x, -sh->orient.r.y, -sh->orient.r.z };
                gs->exit_cam_orient.u = sh->orient.u;
                d64_mat3_orthonormalize(&gs->exit_cam_orient);
            }
        } else if (gs->exit_stage == D64_EXIT_LOOKBACK) {
            /* Stage 2: front-facing letterboxed flyby down remaining 2/3 of exit tunnel. */
            d64_vec3 sh_dir = sh->orient.f;
            d64_vec3 cam_dir = (d64_vec3){ -gs->exit_cam_orient.f.x, -gs->exit_cam_orient.f.y, -gs->exit_cam_orient.f.z };
            d64_fix cam_spd = (gs->exit_stage_ticks < 60u) ? (D64_I2F(125) / 2) : D64_I2F(50);
            d64_vec3 blended, cam_to_ship, look_f;
            uint16_t final_seg = gs->exit_chain[gs->exit_chain_len - 1u];
            d64_vec3 end_wp;
            int32_t ex, ey, ez;
            int cam_at_exit;

            gs->shake_ticks = 5u;
            exit_advance_along_chain(lvl, &sh->pos, &sh->seg, &gs->exit_chain_idx, &sh_dir, D64_I2F(50));
            blended = (d64_vec3){
                (sh->orient.f.x * 3 + sh_dir.x) >> 2,
                (sh->orient.f.y * 3 + sh_dir.y) >> 2,
                (sh->orient.f.z * 3 + sh_dir.z) >> 2
            };
            if (blended.x != 0 || blended.y != 0 || blended.z != 0) {
                sh->orient.f = d64_vec3_norm(blended);
                d64_mat3_orthonormalize(&sh->orient);
            }

            exit_advance_along_chain(lvl, &gs->exit_cam_pos, &gs->exit_cam_seg,
                                     &gs->exit_cam_chain_idx, &cam_dir, cam_spd);
            /* Subtle ~25% lateral tunnel offset while staying safely inside the tunnel. */
            {
                d64_vec3 c_wp = seg_center_fix(lvl, gs->exit_chain[gs->exit_cam_chain_idx]);
                d64_vec3 off_pt = {
                    c_wp.x + d64_fix_mul(sh->orient.r.x, D64_I2F(3)),
                    c_wp.y + d64_fix_mul(sh->orient.r.y, D64_I2F(3)),
                    c_wp.z + d64_fix_mul(sh->orient.r.z, D64_I2F(3))
                };
                gs->exit_cam_pos.x = (gs->exit_cam_pos.x * 7 + off_pt.x) >> 3;
                gs->exit_cam_pos.y = (gs->exit_cam_pos.y * 7 + off_pt.y) >> 3;
                gs->exit_cam_pos.z = (gs->exit_cam_pos.z * 7 + off_pt.z) >> 3;
                if (lvl && lvl->loaded) {
                    uint16_t cs = track_segment(lvl, gs->exit_cam_seg, gs->exit_cam_pos);
                    if (cs < lvl->hdr->nsegs)
                        gs->exit_cam_seg = cs;
                }
            }

            /* Camera looks BACKWARD down the tunnel toward the approaching Pyro-GX! */
            cam_to_ship = (d64_vec3){
                sh->pos.x - gs->exit_cam_pos.x,
                sh->pos.y - gs->exit_cam_pos.y,
                sh->pos.z - gs->exit_cam_pos.z
            };
            if (cam_to_ship.x != 0 || cam_to_ship.y != 0 || cam_to_ship.z != 0) {
                d64_vec3 aim = d64_vec3_norm(cam_to_ship);
                look_f = (d64_vec3){
                    (-cam_dir.x + aim.x * 3) >> 2,
                    (-cam_dir.y + aim.y * 3) >> 2,
                    (-cam_dir.z + aim.z * 3) >> 2
                };
            } else {
                look_f = (d64_vec3){ -cam_dir.x, -cam_dir.y, -cam_dir.z };
            }
            if (look_f.x != 0 || look_f.y != 0 || look_f.z != 0) {
                gs->exit_cam_orient.f = d64_vec3_norm(look_f);
                gs->exit_cam_orient.u = sh->orient.u;
                d64_mat3_orthonormalize(&gs->exit_cam_orient);
            }

            if ((gs->exit_stage_ticks % 8u) == 0u) {
                d64_vec3 fx_pos = {
                    sh->pos.x - d64_fix_mul(sh->orient.f.x, D64_I2F(13)),
                    sh->pos.y - d64_fix_mul(sh->orient.f.y, D64_I2F(13)),
                    sh->pos.z - d64_fix_mul(sh->orient.f.z, D64_I2F(13))
                };
                uint16_t fx_seg = (gs->exit_chain_idx > 0u)
                                      ? gs->exit_chain[gs->exit_chain_idx - 1u] : sh->seg;
                spawn_fx(fx_pos, fx_seg, 12u, 15u);
            }
            if ((gs->exit_stage_ticks % 16u) == 0u)
                emit_sfx(D64_SFX_EXPLODE, 0u, sh->pos);

            if (lvl && lvl->loaded && lvl->hdr->exit_ext.valid)
                final_seg = lvl->hdr->exit_ext.exit_seg;
            end_wp = seg_center_fix(lvl, final_seg);
            ex = D64_F2I(end_wp.x - gs->exit_cam_pos.x);
            ey = D64_F2I(end_wp.y - gs->exit_cam_pos.y);
            ez = D64_F2I(end_wp.z - gs->exit_cam_pos.z);
            cam_at_exit = (gs->exit_cam_seg == final_seg) ||
                          ((uint8_t)(gs->exit_cam_chain_idx + 1u) >= gs->exit_chain_len &&
                           ex * ex + ey * ey + ez * ez < 16 * 16) ||
                          (gs->exit_stage_ticks >= 180u);
            if (cam_at_exit)
                enter_exit_outside(lvl);
        } else if (gs->exit_stage == D64_EXIT_OUTSIDE) {
            /* Stage 3 (60 ticks / 2.0 s): planet surface burst-out, pullback, & giant exit blast! */
            const d64_fix cam_back = D64_I2F(100) / (int32_t)D64_TICK_HZ; /* -2 * 50 u/s */
            const d64_fix cam_drop = D64_I2F(5) / (int32_t)D64_TICK_HZ;   /* -50 / 10 u/s */
            const d64_fix ship_step = D64_I2F(50) / (int32_t)D64_TICK_HZ;

            gs->exit_cam_pos.x -= d64_fix_mul(gs->exit_cam_orient.f.x, cam_back) +
                                  d64_fix_mul(gs->exit_cam_orient.u.x, cam_drop);
            gs->exit_cam_pos.y -= d64_fix_mul(gs->exit_cam_orient.f.y, cam_back) +
                                  d64_fix_mul(gs->exit_cam_orient.u.y, cam_drop);
            gs->exit_cam_pos.z -= d64_fix_mul(gs->exit_cam_orient.f.z, cam_back) +
                                  d64_fix_mul(gs->exit_cam_orient.u.z, cam_drop);

            if (lvl && lvl->loaded && lvl->hdr->exit_ext.valid) {
                const d64_exit_exterior_t *ext = &lvl->hdr->exit_ext;
                d64_vec3 surf_u = { ext->surface_orient[3], ext->surface_orient[4], ext->surface_orient[5] };
                gs->exit_cam_orient.u.x = (gs->exit_cam_orient.u.x * 15 + surf_u.x) >> 4;
                gs->exit_cam_orient.u.y = (gs->exit_cam_orient.u.y * 15 + surf_u.y) >> 4;
                gs->exit_cam_orient.u.z = (gs->exit_cam_orient.u.z * 15 + surf_u.z) >> 4;
                d64_mat3_orthonormalize(&gs->exit_cam_orient);
            }

            sh->pos.x += d64_fix_mul(sh->orient.f.x, ship_step);
            sh->pos.y += d64_fix_mul(sh->orient.f.y, ship_step);
            sh->pos.z += d64_fix_mul(sh->orient.f.z, ship_step);

            if (!gs->exit_expl_active && !gs->exit_mine_destroyed) {
                d64_vec3 side_pt = sh->pos;
                d64_vec3 ex_f = sh->orient.f;
                int cleared = (gs->exit_stage_ticks >= 12u);
                if (lvl && lvl->loaded && lvl->hdr->exit_ext.valid) {
                    const d64_exit_exterior_t *ext = &lvl->hdr->exit_ext;
                    d64_vec3 rel;
                    side_pt = (d64_vec3){ ext->exit_side_point[0], ext->exit_side_point[1], ext->exit_side_point[2] };
                    ex_f    = (d64_vec3){ ext->exit_orient[6], ext->exit_orient[7], ext->exit_orient[8] };
                    rel     = (d64_vec3){ sh->pos.x - side_pt.x, sh->pos.y - side_pt.y, sh->pos.z - side_pt.z };
                    if (d64_vec3_dot(rel, ex_f) > 0)
                        cleared = 1;
                }
                if (cleared) {
                    d64_vec3 to_cam = {
                        gs->exit_cam_pos.x - side_pt.x,
                        gs->exit_cam_pos.y - side_pt.y,
                        gs->exit_cam_pos.z - side_pt.z
                    };
                    d64_vec3 tc_dir = (to_cam.x || to_cam.y || to_cam.z) ? d64_vec3_norm(to_cam) : ex_f;
                    gs->exit_expl_active = 1u;
                    gs->exit_expl_ticks  = 0u;
                    gs->exit_expl_pos = (d64_vec3){
                        side_pt.x + d64_fix_mul(tc_dir.x, D64_I2F(30)),
                        side_pt.y + d64_fix_mul(tc_dir.y, D64_I2F(30)),
                        side_pt.z + d64_fix_mul(tc_dir.z, D64_I2F(30))
                    };
                    gs->shake_ticks = 28u;
                    emit_sfx(D64_SFX_EXPLODE_BIG, 0u, gs->exit_expl_pos);
                }
            }

            if (gs->exit_stage_ticks >= 60u) {
                gs->exit_stage       = D64_EXIT_STOPPED;
                gs->exit_stage_ticks = 0u;
            }
        } else {
            /* Stage 4 (90 ticks / 3.0 s): steady camera while Pyro-GX banks toward station_dir! */
            d64_vec3 sta_dir = sh->orient.f;
            int32_t spd_u = 50 + (int32_t)gs->exit_stage_ticks;
            d64_fix step;

            if (lvl && lvl->loaded && lvl->hdr->exit_ext.valid) {
                const d64_exit_exterior_t *ext = &lvl->hdr->exit_ext;
                sta_dir = (d64_vec3){ ext->station_dir[0], ext->station_dir[1], ext->station_dir[2] };
            }
            {
                d64_vec3 blended = {
                    (sh->orient.f.x * 15 + sta_dir.x) >> 4,
                    (sh->orient.f.y * 15 + sta_dir.y) >> 4,
                    (sh->orient.f.z * 15 + sta_dir.z) >> 4
                };
                if (blended.x != 0 || blended.y != 0 || blended.z != 0) {
                    d64_fix turn_r = d64_vec3_dot(sh->orient.r, sta_dir);
                    sh->orient.f = d64_vec3_norm(blended);
                    d64_mat3_orthonormalize(&sh->orient);
                    if (turn_r > 2048)
                        d64_mat3_rotate_local(&sh->orient, 0, 0, -220);
                    else if (turn_r < -2048)
                        d64_mat3_rotate_local(&sh->orient, 0, 0, 220);
                }
            }
            step = D64_I2F(spd_u) / (int32_t)D64_TICK_HZ;
            sh->pos.x += d64_fix_mul(sh->orient.f.x, step);
            sh->pos.y += d64_fix_mul(sh->orient.f.y, step);
            sh->pos.z += d64_fix_mul(sh->orient.f.z, step);

            if (gs->exit_stage_ticks >= 90u) {
                gs->level_complete = 1u;
                d64_game_notify("MINE EXITED! LEVEL COMPLETE!");
            }
        }
        return;
    }

    for (p = 0u; p < gs->player_count; ++p) {
        const d64_input_t *in = (inputs && p < input_count) ? &inputs[p] : NULL;
        tick_player(lvl, p, in);
    }
    tick_doors();
    tick_fx_and_matcens(lvl);
    tick_debris(lvl);
    tick_items(lvl);
    tick_robots_and_shots(lvl);

    /* Reactor self-destruct countdown with periodic rumble & sparks. */
    if (gs->reactor_destroyed && !gs->level_complete) {
        if (gs->countdown_ticks > 0u) {
            gs->countdown_ticks--;
            if ((gs->countdown_ticks % 20u) == 0u) {
                uint32_t rng = gs->tick * 1664525u + 1013904223u;
                int32_t ox = (int32_t)((rng >> 16) & 31u) - 16;
                int32_t oy = (int32_t)((rng >> 21) & 15u) - 8;
                int32_t oz = (int32_t)((rng >> 25) & 31u) - 16;
                d64_vec3 spos = {
                    gs->players[0].pos.x + D64_I2F(ox),
                    gs->players[0].pos.y + D64_I2F(oy),
                    gs->players[0].pos.z + D64_I2F(oz)
                };
                if (gs->shake_ticks < 6u)
                    gs->shake_ticks = 6u;
                spawn_fx(spos, gs->players[0].seg, 10u, 8u);
            }
            if (gs->countdown_ticks <= 10u * D64_TICK_HZ && (gs->countdown_ticks % D64_TICK_HZ) == 0u)
                emit_sfx(D64_SFX_ALARM, 0u, gs->players[0].pos);
        } else {
            emit_sfx(D64_SFX_EXPLODE_BIG, 0u, gs->players[0].pos);
            gs->game_over = 1u;
            d64_game_notify("MINE DESTROYED! MISSION FAILED");
        }
    }
}

void d64_game_tick(const d64_level_view_t *lvl, const d64_pad_t *p1, const d64_pad_t *p2)
{
    d64_input_t in[2];
    if (!gs)
        return;
    d64_pad_to_input(p1, gs->tick + 1u, &in[0]);
    d64_pad_to_input(p2, gs->tick + 1u, &in[1]);
    d64_game_tick_inputs(lvl, in, (gs->player_count >= 2u) ? 2u : 1u);
}

static uint32_t fnv_u32(uint32_t h, uint32_t v)
{
    int i;
    for (i = 0; i < 4; ++i) {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= 16777619u;
    }
    return h;
}

uint32_t d64_game_hash(void)
{
    uint32_t h = 2166136261u;
    unsigned p;
    if (!gs) return 0u;
    h = fnv_u32(h, gs->tick);
    h = fnv_u32(h, gs->level_index);
    h = fnv_u32(h, gs->wall_hits);
    h = fnv_u32(h, gs->items_collected);
    h = fnv_u32(h, gs->doors_opened);
    h = fnv_u32(h, gs->pvp_frags);
    h = fnv_u32(h, (uint32_t)gs->reactor_destroyed | ((uint32_t)gs->level_complete << 8));
    for (p = 0u; p < gs->player_count; ++p) {
        const d64_ship_t *sh = &gs->players[p];
        h = fnv_u32(h, (uint32_t)sh->pos.x);
        h = fnv_u32(h, (uint32_t)sh->pos.y);
        h = fnv_u32(h, (uint32_t)sh->pos.z);
        h = fnv_u32(h, (uint32_t)sh->orient.f.x);
        h = fnv_u32(h, (uint32_t)sh->orient.f.y);
        h = fnv_u32(h, (uint32_t)sh->orient.f.z);
        h = fnv_u32(h, sh->seg);
        h = fnv_u32(h, (uint32_t)(uint16_t)sh->shields);
        h = fnv_u32(h, (uint32_t)(uint16_t)sh->energy);
        h = fnv_u32(h, sh->kills);
        h = fnv_u32(h, sh->deaths);
        h = fnv_u32(h, sh->shots_fired);
    }
    return h;
}

/* --- Compact delta-encoded mid-level save pack / unpack (docs/specs/save-pilot-roster.md §4) --- */
static void save_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xffu);
}

static void save_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static int16_t clamp_i16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767)  return 32767;
    return (int16_t)v;
}

static int8_t clamp_i8_127(int32_t v)
{
    if (v < -127) return -127;
    if (v > 127)  return 127;
    return (int8_t)v;
}

static d64_fix shl_signed(int32_t v, unsigned shift)
{
    return (d64_fix)((uint32_t)v << shift);
}

int d64_game_save_pack(const d64_level_view_t *lvl, const d64_game_state_t *st,
                       uint8_t *buf, uint32_t cap, uint32_t *out_len)
{
    uint8_t pcount, mp_mode, state_flags, n_mc;
    uint16_t n_rob = 0u, n_it = 0u, n_dr, i;
    uint32_t need, off;

    if (!lvl || !lvl->loaded || !st || !buf || !out_len)
        return -1;
    if (st->exit_seq_active || st->level_complete || st->game_over ||
        st->match.mode == D64_MODE_ANARCHY || st->match.mode == D64_MODE_TEAM_ANARCHY)
        return -1;

    pcount = (st->player_count >= 2u) ? 2u : 1u;
    mp_mode = (st->match.mode == D64_MODE_COOP) ? 1u : 0u;
    state_flags = (uint8_t)((st->reactor_destroyed ? 1u : 0u) |
                            ((st->has_reactor ? 1u : 0u) << 1) |
                            ((st->has_boss ? 1u : 0u) << 2));

    for (i = 0u; i < st->nrobots && i < D64_MAX_ROBOTS; ++i) {
        if (st->robots[i].active)
            n_rob++;
    }
    for (i = 0u; i < st->nitems && i < D64_MAX_ITEMS; ++i) {
        if (st->items[i].active)
            n_it++;
    }
    n_dr = (st->ndoors > D64_MAX_DOORS) ? (uint16_t)D64_MAX_DOORS : st->ndoors;
    n_mc = (st->nmatcens > D64_MAX_MATCENS) ? (uint8_t)D64_MAX_MATCENS : st->nmatcens;

    need = 64u + (uint32_t)pcount * 88u + 116u + (uint32_t)n_rob * 16u +
           (uint32_t)n_it * 10u + (uint32_t)n_dr * 4u + (uint32_t)n_mc * 4u + 32u;
    if (cap < need + 4u)
        return -1;

    memset(buf, 0, need);

    /* 1. Fixed Slot Header (64 B) */
    save_put32(buf + 0,  0x44363453u); /* "D64S" */
    save_put16(buf + 4,  1u);
    buf[6]  = 0u;
    buf[7]  = (uint8_t)st->level_index;
    buf[8]  = st->difficulty <= 4u ? st->difficulty : 1u;
    buf[9]  = mp_mode;
    buf[10] = pcount;
    buf[11] = state_flags;
    save_put32(buf + 12, st->tick);
    save_put32(buf + 16, st->countdown_ticks);
    memcpy(buf + 20, st->panel_broken, 4u);
    save_put16(buf + 24, st->robots_total);
    save_put16(buf + 26, st->robots_destroyed);
    save_put16(buf + 28, st->hostages_total);
    save_put16(buf + 30, st->hostages_rescued);
    save_put16(buf + 32, n_rob);
    save_put16(buf + 34, n_it);
    save_put16(buf + 36, n_dr);
    buf[38] = n_mc;
    buf[39] = 0u;
    save_put32(buf + 40, st->players[0].score);
    save_put16(buf + 44, (uint16_t)st->players[0].shields);
    save_put16(buf + 46, (uint16_t)need);
    off = 64u;

    /* 2. Players Section (player_count * 80 B) */
    for (uint8_t p = 0u; p < pcount; ++p) {
        const d64_ship_t *sh = &st->players[p];
        uint8_t *b = buf + off;
        save_put32(b + 0,  (uint32_t)sh->pos.x);
        save_put32(b + 4,  (uint32_t)sh->pos.y);
        save_put32(b + 8,  (uint32_t)sh->pos.z);
        save_put32(b + 12, (uint32_t)sh->vel.x);
        save_put32(b + 16, (uint32_t)sh->vel.y);
        save_put32(b + 20, (uint32_t)sh->vel.z);
        save_put16(b + 24, (uint16_t)clamp_i16(sh->orient.r.x >> 2));
        save_put16(b + 26, (uint16_t)clamp_i16(sh->orient.r.y >> 2));
        save_put16(b + 28, (uint16_t)clamp_i16(sh->orient.r.z >> 2));
        save_put16(b + 30, (uint16_t)clamp_i16(sh->orient.u.x >> 2));
        save_put16(b + 32, (uint16_t)clamp_i16(sh->orient.u.y >> 2));
        save_put16(b + 34, (uint16_t)clamp_i16(sh->orient.u.z >> 2));
        save_put16(b + 36, (uint16_t)clamp_i16(sh->orient.f.x >> 2));
        save_put16(b + 38, (uint16_t)clamp_i16(sh->orient.f.y >> 2));
        save_put16(b + 40, (uint16_t)clamp_i16(sh->orient.f.z >> 2));
        save_put16(b + 42, sh->seg);
        save_put16(b + 44, (uint16_t)sh->shields);
        save_put16(b + 46, (uint16_t)sh->energy);
        save_put16(b + 48, sh->invuln_ticks);
        save_put16(b + 50, sh->cloak_ticks);
        save_put16(b + 52, sh->kills);
        save_put16(b + 54, sh->deaths);
        save_put16(b + 56, sh->vulcan_ammo);
        b[58] = sh->alive;
        b[59] = sh->lives;
        b[60] = sh->team;
        b[61] = sh->keys;
        b[62] = sh->weapon;
        b[63] = (uint8_t)(sh->primary_mask & 0xffu);
        b[64] = sh->laser_level;
        b[65] = sh->quad_lasers;
        b[66] = sh->sec_weapon;
        for (unsigned s = 0u; s < D64_SEC_D1_COUNT; ++s)
            b[67u + s] = sh->sec_ammo[s];
        b[72] = sh->hostages_rescued;
        b[73] = (uint8_t)((sh->primary_mask >> 8) & 0xffu);
        b[74] = sh->d2_flags;
        b[75] = sh->afterburner_charge;
        save_put32(b + 76, sh->score);
        for (unsigned s = D64_SEC_D1_COUNT; s < D64_SEC_COUNT; ++s)
            b[80u + (s - D64_SEC_D1_COUNT)] = sh->sec_ammo[s];
        b[85] = sh->omega_charge;
        off += 88u;
    }

    /* 3. Automap Visited Segments (116 B) */
    memcpy(buf + off, st->visited_segs, sizeof(st->visited_segs));
    off += 116u;

    /* 4. Active Robots Section (n_rob * 16 B) */
    for (i = 0u; i < st->nrobots && i < D64_MAX_ROBOTS; ++i) {
        const d64_robot_t *r = &st->robots[i];
        uint8_t *b;
        uint8_t drop_kind, cnt, flags;
        if (!r->active)
            continue;
        b = buf + off;
        drop_kind = (r->contains_type == D64_ENT_POWERUP) ? 1u
                    : ((r->contains_type == D64_ENT_ROBOT) ? 2u : 0u);
        flags = (uint8_t)(((r->ent_type == D64_ENT_REACTOR) ? 1u : 0u) |
                          ((r->is_boss ? 1u : 0u) << 1) |
                          ((r->still_guard ? 1u : 0u) << 2) |
                          ((r->explicit_contains ? 1u : 0u) << 3) |
                          ((r->cloak_type & 3u) << 4) |
                          ((drop_kind & 3u) << 6));
        cnt = r->contains_count > 3u ? 3u : r->contains_count;
        b[0] = r->type;
        b[1] = flags;
        save_put16(b + 2, r->seg);
        save_put16(b + 4, (uint16_t)r->hp);
        save_put16(b + 6,  (uint16_t)clamp_i16(r->pos.x >> 14));
        save_put16(b + 8,  (uint16_t)clamp_i16(r->pos.y >> 14));
        save_put16(b + 10, (uint16_t)clamp_i16(r->pos.z >> 14));
        b[12] = (uint8_t)clamp_i8_127(r->fwd.x >> 9);
        b[13] = (uint8_t)clamp_i8_127(r->fwd.y >> 9);
        b[14] = (uint8_t)clamp_i8_127(r->fwd.z >> 9);
        b[15] = (uint8_t)((r->contains_id & 0x3fu) | ((cnt & 3u) << 6));
        off += 16u;
    }

    /* 5. Active Items Section (n_it * 10 B) */
    for (i = 0u; i < st->nitems && i < D64_MAX_ITEMS; ++i) {
        const d64_item_t *it = &st->items[i];
        uint8_t *b;
        if (!it->active)
            continue;
        b = buf + off;
        save_put16(b + 0, it->seg);
        b[2] = it->ent_type;
        b[3] = it->id;
        save_put16(b + 4, (uint16_t)clamp_i16(it->pos.x >> 14));
        save_put16(b + 6, (uint16_t)clamp_i16(it->pos.y >> 14));
        save_put16(b + 8, (uint16_t)clamp_i16(it->pos.z >> 14));
        off += 10u;
    }

    /* 6. Doors / Walls / Triggers Mutable State (n_dr * 4 B) */
    for (i = 0u; i < n_dr; ++i) {
        const d64_door_t *d = &st->doors[i];
        uint8_t *b = buf + off;
        uint8_t ofrac = d->open_frac > 31u ? 31u : d->open_frac;
        uint16_t hp12 = (d->hp > 0) ? ((d->hp > 4095) ? 4095u : (uint16_t)d->hp) : 0u;
        uint16_t wt_hp = (uint16_t)(((uint16_t)(d->wall_type & 0x0fu) << 12) | hp12);
        b[0] = (uint8_t)((d->state & 3u) |
                         ((d->trig_fired ? 1u : 0u) << 2) |
                         ((ofrac & 31u) << 3));
        b[1] = d->key_flags;
        save_put16(b + 2, wt_hp);
        off += 4u;
    }

    /* 7. Matcens Section (n_mc * 4 B) */
    for (i = 0u; i < n_mc; ++i) {
        const d64_matcen_t *mc = &st->matcens[i];
        uint8_t *b = buf + off;
        b[0] = mc->active;
        b[1] = mc->remaining;
        save_put16(b + 2, mc->timer);
        off += 4u;
    }

    /* 8. Trigger Disabled (8 B = 64 bits) & Full Panel Broken Bitset (24 B = 192 bits) */
    for (uint16_t ti = 0u; ti < D64_MAX_TRIGGERS; ++ti) {
        if (st->trig_disabled[ti])
            buf[off + (ti >> 3)] |= (uint8_t)(1u << (ti & 7u));
    }
    off += 8u;
    memcpy(buf + off, st->panel_broken, sizeof(st->panel_broken));
    off += 24u;

    *out_len = off;
    return 0;
}

int d64_game_save_unpack(const d64_level_view_t *lvl, const uint8_t *buf, uint32_t len)
{
    d64_match_t m;
    uint8_t lvl_idx, diff, mp_mode, pcount, state_flags, n_mc;
    uint16_t n_rob, n_it, n_dr, plen, i;
    uint16_t robots_total, robots_destroyed, hostages_total, hostages_rescued;
    uint32_t tick, countdown_ticks, need, off;

    if (!lvl || !lvl->loaded || !buf || len < 64u)
        return -1;
    if (d64_be32(buf + 0) != 0x44363453u || d64_be16(buf + 4) != 1u)
        return -1;

    lvl_idx           = buf[7];
    diff              = buf[8] <= 4u ? buf[8] : 1u;
    mp_mode           = buf[9];
    pcount            = buf[10];
    state_flags       = buf[11];
    tick              = d64_be32(buf + 12);
    countdown_ticks   = d64_be32(buf + 16);
    robots_total      = d64_be16(buf + 24);
    robots_destroyed  = d64_be16(buf + 26);
    hostages_total    = d64_be16(buf + 28);
    hostages_rescued  = d64_be16(buf + 30);
    n_rob             = d64_be16(buf + 32);
    n_it              = d64_be16(buf + 34);
    n_dr              = d64_be16(buf + 36);
    n_mc              = buf[38];
    plen              = d64_be16(buf + 46);

    if (lvl_idx != (uint8_t)lvl->level_index)
        return -1;
    if (pcount < 1u || pcount > 2u || mp_mode > 1u)
        return -1;
    if (n_rob > D64_MAX_ROBOTS || n_it > D64_MAX_ITEMS ||
        n_dr > D64_MAX_DOORS || n_mc > D64_MAX_MATCENS)
        return -1;

    need = 64u + (uint32_t)pcount * 88u + 116u + (uint32_t)n_rob * 16u +
           (uint32_t)n_it * 10u + (uint32_t)n_dr * 4u + (uint32_t)n_mc * 4u + 32u;
    if (need > len || plen != need)
        return -1;

    /* Reset match & static level geometry (doors/matcens/transient arrays cleared). */
    memset(&m, 0, sizeof(m));
    m.mode          = (mp_mode == 1u) ? D64_MODE_COOP : D64_MODE_SOLO;
    m.players       = pcount;
    m.local_players = pcount;
    m.difficulty    = diff;
    d64_game_start_match(lvl, &m);

    gs->tick              = tick;
    gs->countdown_ticks   = countdown_ticks;
    memset(gs->panel_broken, 0, sizeof(gs->panel_broken));
    memcpy(gs->panel_broken, buf + 20, 4u);
    gs->reactor_destroyed = (state_flags & 1u) ? 1u : 0u;
    gs->has_reactor       = (state_flags & 2u) ? 1u : 0u;
    gs->has_boss          = (state_flags & 4u) ? 1u : 0u;
    gs->robots_total      = robots_total;
    gs->robots_destroyed  = robots_destroyed;
    gs->hostages_total    = hostages_total;
    gs->hostages_rescued  = hostages_rescued;
    off = 64u;

    /* 2. Players Section */
    for (uint8_t p = 0u; p < pcount; ++p) {
        d64_ship_t *sh = &gs->players[p];
        const uint8_t *b = buf + off;
        sh->pos.x = (d64_fix)d64_be32(b + 0);
        sh->pos.y = (d64_fix)d64_be32(b + 4);
        sh->pos.z = (d64_fix)d64_be32(b + 8);
        sh->vel.x = (d64_fix)d64_be32(b + 12);
        sh->vel.y = (d64_fix)d64_be32(b + 16);
        sh->vel.z = (d64_fix)d64_be32(b + 20);
        sh->orient.r.x = shl_signed((int16_t)d64_be16(b + 24), 2u);
        sh->orient.r.y = shl_signed((int16_t)d64_be16(b + 26), 2u);
        sh->orient.r.z = shl_signed((int16_t)d64_be16(b + 28), 2u);
        sh->orient.u.x = shl_signed((int16_t)d64_be16(b + 30), 2u);
        sh->orient.u.y = shl_signed((int16_t)d64_be16(b + 32), 2u);
        sh->orient.u.z = shl_signed((int16_t)d64_be16(b + 34), 2u);
        sh->orient.f.x = shl_signed((int16_t)d64_be16(b + 36), 2u);
        sh->orient.f.y = shl_signed((int16_t)d64_be16(b + 38), 2u);
        sh->orient.f.z = shl_signed((int16_t)d64_be16(b + 40), 2u);
        d64_mat3_orthonormalize(&sh->orient);
        sh->seg = d64_be16(b + 42);
        if (sh->seg >= lvl->hdr->nsegs)
            sh->seg = lvl->hdr->spawn_seg;
        sh->shields          = (int16_t)d64_be16(b + 44);
        sh->energy           = (int16_t)d64_be16(b + 46);
        sh->invuln_ticks     = d64_be16(b + 48);
        sh->cloak_ticks      = d64_be16(b + 50);
        sh->kills            = d64_be16(b + 52);
        sh->deaths           = d64_be16(b + 54);
        sh->vulcan_ammo      = d64_be16(b + 56);
        sh->alive            = b[58] ? 1u : 0u;
        sh->lives            = b[59];
        sh->team             = b[60];
        sh->keys             = b[61];
        sh->weapon           = b[62] < D64_WP_COUNT ? b[62] : D64_WP_LASER;
        sh->primary_mask     = (uint16_t)((uint16_t)b[63] | ((uint16_t)b[73] << 8));
        if (sh->primary_mask == 0u)
            sh->primary_mask = (uint16_t)(1u << D64_WP_LASER);
        sh->laser_level      = (b[64] >= 1u && b[64] <= 6u) ? b[64] : 1u;
        sh->quad_lasers      = b[65] ? 1u : 0u;
        sh->sec_weapon       = b[66] < D64_SEC_COUNT ? b[66] : D64_SEC_CONCUSSION;
        for (unsigned s = 0u; s < D64_SEC_D1_COUNT; ++s)
            sh->sec_ammo[s] = b[67u + s];
        for (unsigned s = D64_SEC_D1_COUNT; s < D64_SEC_COUNT; ++s)
            sh->sec_ammo[s] = b[80u + (s - D64_SEC_D1_COUNT)];
        sh->hostages_rescued   = b[72];
        sh->d2_flags           = b[74];
        sh->afterburner_charge = b[75];
        sh->omega_charge       = b[85] ? b[85] : 100u;
        sh->score              = d64_be32(b + 76);
        off += 88u;
    }

    /* 3. Automap Visited Segments (116 B) */
    memcpy(gs->visited_segs, buf + off, sizeof(gs->visited_segs));
    off += 116u;

    /* 4. Active Robots Section (n_rob * 16 B) */
    memset(gs->robots, 0, sizeof(gs->robots));
    gs->nrobots = n_rob;
    for (i = 0u; i < n_rob; ++i) {
        const uint8_t *b = buf + off;
        uint8_t type       = b[0];
        uint8_t flags      = b[1];
        uint16_t seg       = d64_be16(b + 2);
        int16_t hp         = (int16_t)d64_be16(b + 4);
        d64_vec3 pos = {
            shl_signed((int16_t)d64_be16(b + 6),  14u),
            shl_signed((int16_t)d64_be16(b + 8),  14u),
            shl_signed((int16_t)d64_be16(b + 10), 14u)
        };
        d64_vec3 fwd = {
            shl_signed((int8_t)b[12], 9u),
            shl_signed((int8_t)b[13], 9u),
            shl_signed((int8_t)b[14], 9u)
        };
        uint8_t drop_id_cnt = b[15];
        uint8_t ent_type    = (flags & 1u) ? (uint8_t)D64_ENT_REACTOR : (uint8_t)D64_ENT_ROBOT;
        uint16_t ent_flags  = 0u;
        uint8_t cloak_type  = (uint8_t)((flags >> 4) & 3u);
        uint8_t drop_kind   = (uint8_t)((flags >> 6) & 3u);
        uint8_t c_type      = (drop_kind == 1u) ? (uint8_t)D64_ENT_POWERUP
                              : ((drop_kind == 2u) ? (uint8_t)D64_ENT_ROBOT : 0u);
        uint8_t c_id        = (uint8_t)(drop_id_cnt & 0x3fu);
        uint8_t c_count     = (uint8_t)((drop_id_cnt >> 6) & 3u);

        if (flags & 2u) ent_flags |= D64_ENT_FLAG_BOSS;
        if (flags & 4u) ent_flags |= D64_ENT_FLAG_STILL;
        if (flags & 8u) ent_flags |= D64_ENT_FLAG_HAS_CONTAINS;
        if (seg >= lvl->hdr->nsegs)
            seg = lvl->hdr->spawn_seg;
        if (fwd.x == 0 && fwd.y == 0 && fwd.z == 0)
            fwd.z = D64_FIX_ONE;
        else
            fwd = d64_vec3_norm(fwd);

        {
            d64_vec3 up = { 0, D64_FIX_ONE, 0 };
            if (i < lvl->hdr->nrobots) {
                const d64_entity_spawn_t *e = &lvl->robots[i];
                if (e->up[0] != 0 || e->up[1] != 0 || e->up[2] != 0) {
                    up.x = (d64_fix)e->up[0] << 2;
                    up.y = (d64_fix)e->up[1] << 2;
                    up.z = (d64_fix)e->up[2] << 2;
                }
            }
            init_robot_from_def(&gs->robots[i], ent_type, type, ent_flags,
                                c_type, c_id, c_count, seg, pos, fwd, up, i);
        }
        gs->robots[i].hp         = hp;
        gs->robots[i].cloak_type = cloak_type;
        gs->robots[i].active     = 1u;
        off += 16u;
    }
    /* Restore saved totals/flags (init_robot_from_def increments robots_total). */
    gs->robots_total = robots_total;
    gs->has_reactor  = (state_flags & 2u) ? 1u : 0u;
    gs->has_boss     = (state_flags & 4u) ? 1u : 0u;

    /* 5. Active Items Section (n_it * 10 B) */
    memset(gs->items, 0, sizeof(gs->items));
    gs->nitems = n_it;
    for (i = 0u; i < n_it; ++i) {
        const uint8_t *b = buf + off;
        d64_item_t *it = &gs->items[i];
        uint16_t seg = d64_be16(b + 0);
        if (seg >= lvl->hdr->nsegs)
            seg = lvl->hdr->spawn_seg;
        it->active   = 1u;
        it->seg      = seg;
        it->ent_type = b[2];
        it->id       = b[3];
        it->kind     = classify_item_kind(it->ent_type, it->id);
        it->pos.x    = shl_signed((int16_t)d64_be16(b + 4), 14u);
        it->pos.y    = shl_signed((int16_t)d64_be16(b + 6), 14u);
        it->pos.z    = shl_signed((int16_t)d64_be16(b + 8), 14u);
        it->vel      = (d64_vec3){ 0, 0, 0 };
        off += 10u;
    }

    /* 6. Doors / Walls / Triggers Mutable State (n_dr * 4 B) */
    for (i = 0u; i < n_dr; ++i) {
        const uint8_t *b = buf + off;
        if (i < gs->ndoors) {
            d64_door_t *d = &gs->doors[i];
            uint8_t packed = b[0];
            d->state       = packed & 3u;
            d->trig_fired  = (packed >> 2) & 1u;
            d->open_frac   = (packed >> 3) & 31u;
            if (d->open_frac > 30u)
                d->open_frac = 30u;
            d->key_flags   = b[1];
            {
                uint16_t wt_hp = d64_be16(b + 2);
                uint8_t wt = (uint8_t)((wt_hp >> 12) & 0x0fu);
                if (wt >= D64_WALL_BLASTABLE && wt <= D64_WALL_CLOAKED)
                    d->wall_type = wt;
                d->hp = (int16_t)(wt_hp & 0x0fffu);
                update_door_see_through(lvl, d);
            }
            if (d->state == 2u && (d->key_flags & D64_DOOR_FLAG_AUTO))
                d->close_timer = 150u;
            else
                d->close_timer = 0u;
        }
        off += 4u;
    }

    /* 7. Matcens Section (n_mc * 4 B) */
    for (i = 0u; i < n_mc; ++i) {
        const uint8_t *b = buf + off;
        if (i < gs->nmatcens) {
            d64_matcen_t *mc = &gs->matcens[i];
            mc->active    = b[0];
            mc->remaining = b[1];
            mc->timer     = d64_be16(b + 2);
        }
        off += 4u;
    }

    /* 8. Trigger Disabled (8 B) & Full Panel Broken Bitset (24 B) */
    for (uint16_t ti = 0u; ti < D64_MAX_TRIGGERS; ++ti)
        gs->trig_disabled[ti] = (buf[off + (ti >> 3)] & (uint8_t)(1u << (ti & 7u))) ? 1u : 0u;
    off += 8u;
    memcpy(gs->panel_broken, buf + off, sizeof(gs->panel_broken));
    off += 24u;

    return 0;
}
