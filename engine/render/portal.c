/* SPDX-License-Identifier: MIT */
/* Integer/fixed-point portal visibility walk with 2D screen-rect clipping. */
#include <string.h>
#include "d64/fixed.h"
#include "engine/core/sys.h"
#include "engine/render/render.h"

#define PORTAL_MAX_DEPTH      16u
#define PORTAL_QUEUE_SIZE     256u
#define PORTAL_MAX_EXPANSIONS 256u

static int project_portal_rect(const d64_portal_t *pt, const d64_ship_t *cam,
                               const d64_gpu_viewport_t *vp, int64_t fx_i, int64_t fy_i,
                               uint8_t depth,
                               int16_t *rx0, int16_t *ry0, int16_t *rx1, int16_t *ry1)
{
    const int32_t near_thresh = 2 * D64_FIX_ONE;
    int32_t cx[4], cy[4], cz[4];
    int in_front = 0;
    int32_t max_cz = INT32_MIN;

    for (int i = 0; i < 4; ++i) {
        d64_vec3 d = {
            D64_I2F(pt->verts[i][0]) - cam->pos.x,
            D64_I2F(pt->verts[i][1]) - cam->pos.y,
            D64_I2F(pt->verts[i][2]) - cam->pos.z
        };
        cx[i] = d64_vec3_dot(d, cam->orient.r);
        cy[i] = d64_vec3_dot(d, cam->orient.u);
        cz[i] = d64_vec3_dot(d, cam->orient.f);
        if (cz[i] > near_thresh)
            in_front++;
        if (cz[i] > max_cz)
            max_cz = cz[i];
    }

    if (in_front == 0) {
        /* Close-proximity guard: never pop immediate or grazing doorways black. */
        if (depth == 0u ? (max_cz > -4 * D64_FIX_ONE) : (max_cz > 0)) {
            *rx0 = vp->x;
            *ry0 = vp->y;
            *rx1 = (int16_t)(vp->x + vp->w);
            *ry1 = (int16_t)(vp->y + vp->h);
            return 1;
        }
        return 0;
    }
    if (in_front < 4) {
        /* Portal straddles the near threshold: conservatively open full viewport. */
        *rx0 = vp->x;
        *ry0 = vp->y;
        *rx1 = (int16_t)(vp->x + vp->w);
        *ry1 = (int16_t)(vp->y + vp->h);
        return 1;
    }

    int64_t minx = 32767, miny = 32767, maxx = -32768, maxy = -32768;
    int64_t half_w = vp->w / 2;
    int64_t half_h = vp->h / 2;
    int64_t mid_x = vp->x + half_w;
    int64_t mid_y = vp->y + half_h;

    for (int i = 0; i < 4; ++i) {
        /* Exact renderer focal ratios: view.focal_x / 160, view.focal_y / 120. */
        int64_t sx = mid_x + (((int64_t)cx[i] * half_w * fx_i) / ((int64_t)cz[i] * 160));
        int64_t sy = mid_y - (((int64_t)cy[i] * half_h * fy_i) / ((int64_t)cz[i] * 120));
        if (sx < minx) minx = sx;
        if (sx > maxx) maxx = sx;
        if (sy < miny) miny = sy;
        if (sy > maxy) maxy = sy;
    }
    /* Conservative 4 px guard pad before clamping to viewport. */
    minx -= 4;
    miny -= 4;
    maxx += 4;
    maxy += 4;

    if (minx < vp->x) minx = vp->x;
    if (miny < vp->y) miny = vp->y;
    if (maxx > vp->x + vp->w) maxx = vp->x + vp->w;
    if (maxy > vp->y + vp->h) maxy = vp->y + vp->h;
    if (minx >= maxx || miny >= maxy)
        return 0;

    *rx0 = (int16_t)minx;
    *ry0 = (int16_t)miny;
    *rx1 = (int16_t)maxx;
    *ry1 = (int16_t)maxy;
    return 1;
}

void d64_portal_walk(const d64_level_view_t *lvl, const d64_game_state_t *gs,
                     const d64_ship_t *cam, const d64_gpu_viewport_t *vp,
                     d64_vis_set_t *out)
{
    static uint16_t seen_idx[D64_MAX_SEGS];
    uint16_t queue[PORTAL_QUEUE_SIZE];
    uint8_t best_depth[D64_VIS_MAX_SEGS];
    uint8_t queued[D64_VIS_MAX_SEGS];
    unsigned head = 0u, tail = 0u, expansions = 0u;
    int is_pip = d64_render_is_pip_pass();
    uint16_t max_segs = is_pip ? 24u : D64_VIS_MAX_SEGS;
    unsigned max_exp  = is_pip ? 64u : PORTAL_MAX_EXPANSIONS;
    d64_fix fx_fix, fy_fix;
    int64_t fx_i, fy_i;

    memset(out, 0, sizeof(*out));
    if (!lvl || !lvl->loaded || !cam || cam->seg >= lvl->hdr->nsegs)
        return;

    d64_compute_view_focal(vp, (int)sys_display_width(), (int)sys_display_height(),
                           &fx_fix, &fy_fix);
    fx_i = (int64_t)(fx_fix / D64_FIX_ONE);
    fy_i = (int64_t)(fy_fix / D64_FIX_ONE);

    memset(seen_idx, 0xff, lvl->hdr->nsegs * sizeof(uint16_t));

    seen_idx[cam->seg] = 0u;
    out->list[0].seg = cam->seg;
    out->list[0].x0 = vp->x;
    out->list[0].y0 = vp->y;
    out->list[0].x1 = (int16_t)(vp->x + vp->w);
    out->list[0].y1 = (int16_t)(vp->y + vp->h);
    out->count = 1u;

    best_depth[0] = 0u;
    queued[0] = 1u;
    queue[tail] = 0u;
    tail = (tail + 1u) & (PORTAL_QUEUE_SIZE - 1u);

    while (head != tail && expansions < max_exp) {
        uint16_t cur_idx = queue[head];
        uint8_t cur_depth;
        d64_vis_seg_t cur;
        const d64_seg_t *seg;

        head = (head + 1u) & (PORTAL_QUEUE_SIZE - 1u);
        queued[cur_idx] = 0u;

        cur_depth = best_depth[cur_idx];
        if (cur_depth >= PORTAL_MAX_DEPTH)
            continue;
        expansions++;

        cur = out->list[cur_idx];
        seg = &lvl->segs[cur.seg];
        for (uint16_t i = 0; i < seg->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[seg->portal_first + i];
            int16_t px0, py0, px1, py1;
            uint8_t next_depth;
            uint16_t idx;

            out->portals_tested++;
            if (pt->neighbor_seg >= lvl->hdr->nsegs) {
                out->portals_culled++;
                continue;
            }
            if (d64_door_blocks_vis(gs, pt->door_idx)) {
                out->portals_culled++;
                continue;
            }

            if (!project_portal_rect(pt, cam, vp, fx_i, fy_i, cur_depth, &px0, &py0, &px1, &py1)) {
                out->portals_culled++;
                continue;
            }
            /* Intersect with current portal aperture. */
            if (px0 < cur.x0) px0 = cur.x0;
            if (py0 < cur.y0) py0 = cur.y0;
            if (px1 > cur.x1) px1 = cur.x1;
            if (py1 > cur.y1) py1 = cur.y1;
            if (px0 >= px1 || py0 >= py1) {
                out->portals_culled++;
                continue;
            }

            next_depth = (uint8_t)(cur_depth + 1u);
            idx = seen_idx[pt->neighbor_seg];
            if (idx == 0xffffu) {
                if (out->count >= max_segs)
                    continue;
                idx = out->count++;
                seen_idx[pt->neighbor_seg] = idx;
                out->list[idx].seg = pt->neighbor_seg;
                out->list[idx].x0 = px0;
                out->list[idx].y0 = py0;
                out->list[idx].x1 = px1;
                out->list[idx].y1 = py1;
                best_depth[idx] = next_depth;
                queued[idx] = 0u;
                if (next_depth < PORTAL_MAX_DEPTH) {
                    queued[idx] = 1u;
                    queue[tail] = idx;
                    tail = (tail + 1u) & (PORTAL_QUEUE_SIZE - 1u);
                }
            } else {
                /* Union screen aperture and re-queue if aperture expanded or depth improved. */
                int expanded = 0;
                if (px0 < out->list[idx].x0) { out->list[idx].x0 = px0; expanded = 1; }
                if (py0 < out->list[idx].y0) { out->list[idx].y0 = py0; expanded = 1; }
                if (px1 > out->list[idx].x1) { out->list[idx].x1 = px1; expanded = 1; }
                if (py1 > out->list[idx].y1) { out->list[idx].y1 = py1; expanded = 1; }
                if (next_depth < best_depth[idx]) {
                    best_depth[idx] = next_depth;
                    expanded = 1;
                }
                if (expanded && best_depth[idx] < PORTAL_MAX_DEPTH && !queued[idx]) {
                    queued[idx] = 1u;
                    queue[tail] = idx;
                    tail = (tail + 1u) & (PORTAL_QUEUE_SIZE - 1u);
                }
            }
        }
    }
}
