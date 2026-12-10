/* SPDX-License-Identifier: MIT */
/* Integer/fixed-point portal visibility walk with 2D screen-rect clipping. */
#include <string.h>
#include "d64/fixed.h"
#include "engine/render/render.h"

typedef struct {
    uint16_t seg;
    int16_t  x0, y0, x1, y1;
    uint8_t  depth;
} portal_node_t;

static int project_portal_rect(const d64_portal_t *pt, const d64_ship_t *cam,
                               const d64_gpu_viewport_t *vp,
                               int16_t *rx0, int16_t *ry0, int16_t *rx1, int16_t *ry1)
{
    int32_t cx[4], cy[4], cz[4];
    int behind = 0;

    for (int i = 0; i < 4; ++i) {
        d64_vec3 d = {
            D64_I2F(pt->verts[i][0]) - cam->pos.x,
            D64_I2F(pt->verts[i][1]) - cam->pos.y,
            D64_I2F(pt->verts[i][2]) - cam->pos.z
        };
        cx[i] = d64_vec3_dot(d, cam->orient.r);
        cy[i] = d64_vec3_dot(d, cam->orient.u);
        cz[i] = d64_vec3_dot(d, cam->orient.f);
        if (cz[i] <= D64_FIX_ONE)
            behind++;
    }
    if (behind == 4)
        return 0; /* Entire portal behind camera near plane. */
    if (behind > 0) {
        /* Portal straddles the near plane: conservatively open full viewport. */
        *rx0 = vp->x;
        *ry0 = vp->y;
        *rx1 = (int16_t)(vp->x + vp->w);
        *ry1 = (int16_t)(vp->y + vp->h);
        return 1;
    }

    int32_t minx = 32767, miny = 32767, maxx = -32768, maxy = -32768;
    int32_t half_w = vp->w / 2;
    int32_t half_h = vp->h / 2;
    int32_t mid_x = vp->x + half_w;
    int32_t mid_y = vp->y + half_h;

    for (int i = 0; i < 4; ++i) {
        int32_t sx = mid_x + (int32_t)(((int64_t)cx[i] * half_w * 4) / ((int64_t)cz[i] * 3));
        int32_t sy = mid_y - (int32_t)(((int64_t)cy[i] * half_h * 16) / ((int64_t)cz[i] * 9));
        if (sx < minx) minx = sx;
        if (sx > maxx) maxx = sx;
        if (sy < miny) miny = sy;
        if (sy > maxy) maxy = sy;
    }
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
    portal_node_t queue[D64_VIS_MAX_SEGS];
    unsigned head = 0, tail = 0;

    memset(out, 0, sizeof(*out));
    if (!lvl || !lvl->loaded || !cam || cam->seg >= lvl->hdr->nsegs)
        return;

    memset(seen_idx, 0xff, lvl->hdr->nsegs * sizeof(uint16_t));

    seen_idx[cam->seg] = 0u;
    out->list[0].seg = cam->seg;
    out->list[0].x0 = vp->x;
    out->list[0].y0 = vp->y;
    out->list[0].x1 = (int16_t)(vp->x + vp->w);
    out->list[0].y1 = (int16_t)(vp->y + vp->h);
    out->count = 1u;

    queue[tail++] = (portal_node_t){
        cam->seg, vp->x, vp->y, (int16_t)(vp->x + vp->w), (int16_t)(vp->y + vp->h), 0u
    };

    while (head < tail) {
        portal_node_t cur = queue[head++];
        if (cur.depth >= 12u)
            continue;
        const d64_seg_t *seg = &lvl->segs[cur.seg];
        for (uint16_t i = 0; i < seg->portal_count; ++i) {
            const d64_portal_t *pt = &lvl->portals[seg->portal_first + i];
            out->portals_tested++;
            if (pt->neighbor_seg >= lvl->hdr->nsegs) {
                out->portals_culled++;
                continue;
            }
            if (d64_door_blocks_vis(gs, pt->door_idx)) {
                out->portals_culled++;
                continue;
            }

            int16_t px0, py0, px1, py1;
            if (!project_portal_rect(pt, cam, vp, &px0, &py0, &px1, &py1)) {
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

            uint16_t idx = seen_idx[pt->neighbor_seg];
            if (idx == 0xffffu) {
                if (out->count >= D64_VIS_MAX_SEGS)
                    continue;
                idx = out->count++;
                seen_idx[pt->neighbor_seg] = idx;
                out->list[idx].seg = pt->neighbor_seg;
                out->list[idx].x0 = px0;
                out->list[idx].y0 = py0;
                out->list[idx].x1 = px1;
                out->list[idx].y1 = py1;
                if (tail < D64_VIS_MAX_SEGS)
                    queue[tail++] = (portal_node_t){ pt->neighbor_seg, px0, py0, px1, py1, (uint8_t)(cur.depth + 1u) };
            } else {
                /* Union screen aperture if reachable via multiple portals. */
                if (px0 < out->list[idx].x0) out->list[idx].x0 = px0;
                if (py0 < out->list[idx].y0) out->list[idx].y0 = py0;
                if (px1 > out->list[idx].x1) out->list[idx].x1 = px1;
                if (py1 > out->list[idx].y1) out->list[idx].y1 = py1;
            }
        }
    }
}
