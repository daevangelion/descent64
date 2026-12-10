/* SPDX-License-Identifier: MIT */
/* Deterministic integer / Q16.16 fixed-point math (zero float in game/). */
#include "d64/fixed.h"

/* Quarter-wave sine table: 257 entries for [0 .. pi/2], Q16.16. */
static const uint16_t sin_q16[257] = {
    0, 402, 804, 1206, 1608, 2010, 2412, 2814,
    3216, 3617, 4019, 4420, 4821, 5222, 5623, 6023,
    6424, 6824, 7224, 7623, 8022, 8421, 8820, 9218,
    9616, 10014, 10411, 10808, 11204, 11600, 11996, 12391,
    12785, 13180, 13573, 13966, 14359, 14751, 15143, 15534,
    15924, 16314, 16703, 17091, 17479, 17866, 18253, 18639,
    19024, 19408, 19792, 20175, 20557, 20939, 21320, 21699,
    22078, 22457, 22834, 23210, 23586, 23961, 24335, 24708,
    25080, 25451, 25821, 26190, 26558, 26925, 27291, 27656,
    28020, 28383, 28745, 29106, 29466, 29824, 30182, 30538,
    30893, 31248, 31600, 31952, 32303, 32652, 33000, 33347,
    33692, 34036, 34380, 34721, 35062, 35401, 35738, 36075,
    36410, 36744, 37076, 37407, 37736, 38065, 38391, 38716,
    39040, 39362, 39683, 40002, 40320, 40636, 40951, 41264,
    41576, 41886, 42194, 42501, 42806, 43110, 43412, 43713,
    44011, 44309, 44604, 44898, 45190, 45480, 45769, 46056,
    46341, 46624, 46906, 47186, 47464, 47741, 48015, 48288,
    48559, 48828, 49095, 49361, 49624, 49886, 50146, 50404,
    50660, 50914, 51166, 51417, 51665, 51912, 52156, 52399,
    52639, 52878, 53114, 53349, 53581, 53811, 54040, 54266,
    54491, 54713, 54934, 55152, 55368, 55582, 55794, 56004,
    56212, 56418, 56621, 56823, 57022, 57219, 57414, 57607,
    57798, 57986, 58172, 58356, 58538, 58718, 58896, 59071,
    59244, 59414, 59583, 59749, 59914, 60076, 60235, 60392,
    60547, 60700, 60851, 60999, 61145, 61288, 61429, 61568,
    61705, 61839, 61971, 62101, 62228, 62353, 62476, 62596,
    62714, 62830, 62943, 63054, 63162, 63268, 63372, 63473,
    63572, 63668, 63763, 63854, 63944, 64031, 64115, 64197,
    64277, 64354, 64429, 64501, 64571, 64639, 64704, 64766,
    64827, 64884, 64940, 64993, 65043, 65091, 65137, 65180,
    65220, 65259, 65294, 65328, 65358, 65387, 65413, 65436,
    65457, 65476, 65492, 65506, 65517, 65526, 65532, 65535,
    65535
};

d64_fix d64_sin(int32_t angle)
{
    uint32_t a = (uint32_t)angle & 65535u;
    uint32_t quad = a >> 14;
    uint32_t idx = (a >> 6) & 255u;
    uint32_t frac = a & 63u;
    uint32_t i0, i1;
    int32_t v0, v1, v;

    if (quad == 0u || quad == 2u) {
        i0 = idx;
        i1 = idx + 1u;
    } else {
        i0 = 256u - idx;
        i1 = 255u - idx;
    }
    v0 = (i0 == 256u) ? 65536 : (int32_t)sin_q16[i0];
    v1 = (i1 == 256u) ? 65536 : (int32_t)sin_q16[i1];
    v = v0 + (((v1 - v0) * (int32_t)frac) >> 6);
    return (quad >= 2u) ? -v : v;
}

d64_fix d64_cos(int32_t angle)
{
    return d64_sin(angle + 16384);
}

uint32_t d64_isqrt64(uint64_t v)
{
    uint64_t bit = UINT64_C(1) << 62;
    uint64_t res = 0;
    while (bit > v)
        bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

d64_fix d64_fix_sqrt(d64_fix v)
{
    if (v <= 0)
        return 0;
    return (d64_fix)d64_isqrt64((uint64_t)(uint32_t)v << 16);
}

d64_fix d64_vec3_dot(d64_vec3 a, d64_vec3 b)
{
    int64_t s = (int64_t)a.x * b.x + (int64_t)a.y * b.y + (int64_t)a.z * b.z;
    return (d64_fix)(s >> 16);
}

d64_vec3 d64_vec3_cross(d64_vec3 a, d64_vec3 b)
{
    d64_vec3 r;
    r.x = (d64_fix)(((int64_t)a.y * b.z - (int64_t)a.z * b.y) >> 16);
    r.y = (d64_fix)(((int64_t)a.z * b.x - (int64_t)a.x * b.z) >> 16);
    r.z = (d64_fix)(((int64_t)a.x * b.y - (int64_t)a.y * b.x) >> 16);
    return r;
}

d64_fix d64_vec3_len(d64_vec3 v)
{
    uint64_t sq = (uint64_t)((int64_t)v.x * v.x + (int64_t)v.y * v.y + (int64_t)v.z * v.z);
    return (d64_fix)d64_isqrt64(sq);
}

d64_vec3 d64_vec3_norm(d64_vec3 v)
{
    d64_fix len = d64_vec3_len(v);
    if (len < 64)
        return (d64_vec3){0, 0, D64_FIX_ONE};
    return (d64_vec3){
        d64_fix_div(v.x, len),
        d64_fix_div(v.y, len),
        d64_fix_div(v.z, len)
    };
}

void d64_mat3_identity(d64_mat3 *m)
{
    m->r = (d64_vec3){D64_FIX_ONE, 0, 0};
    m->u = (d64_vec3){0, D64_FIX_ONE, 0};
    m->f = (d64_vec3){0, 0, D64_FIX_ONE};
}

void d64_mat3_orthonormalize(d64_mat3 *m)
{
    m->f = d64_vec3_norm(m->f);
    m->r = d64_vec3_cross(m->u, m->f);
    if (d64_vec3_len(m->r) < 256) {
        d64_vec3 alt = d64_fix_abs(m->f.y) < 58000
            ? (d64_vec3){0, D64_FIX_ONE, 0}
            : (d64_vec3){D64_FIX_ONE, 0, 0};
        m->r = d64_vec3_cross(alt, m->f);
    }
    m->r = d64_vec3_norm(m->r);
    m->u = d64_vec3_cross(m->f, m->r);
    m->u = d64_vec3_norm(m->u);
}

static void rot_pair(d64_vec3 *a, d64_vec3 *b, int32_t ang)
{
    if (ang == 0)
        return;
    d64_fix c = d64_cos(ang);
    d64_fix s = d64_sin(ang);
    d64_vec3 na = {
        d64_fix_mul(a->x, c) + d64_fix_mul(b->x, s),
        d64_fix_mul(a->y, c) + d64_fix_mul(b->y, s),
        d64_fix_mul(a->z, c) + d64_fix_mul(b->z, s)
    };
    d64_vec3 nb = {
        d64_fix_mul(b->x, c) - d64_fix_mul(a->x, s),
        d64_fix_mul(b->y, c) - d64_fix_mul(a->y, s),
        d64_fix_mul(b->z, c) - d64_fix_mul(a->z, s)
    };
    *a = na;
    *b = nb;
}

void d64_mat3_rotate_local(d64_mat3 *m, int32_t pitch, int32_t yaw, int32_t roll)
{
    rot_pair(&m->f, &m->r, yaw);
    rot_pair(&m->f, &m->u, pitch);
    rot_pair(&m->r, &m->u, roll);
    d64_mat3_orthonormalize(m);
}

void d64_mat3_from_fwd(d64_mat3 *m, d64_vec3 fwd)
{
    m->f = d64_vec3_norm(fwd);
    m->u = d64_fix_abs(m->f.y) < 58000
        ? (d64_vec3){0, D64_FIX_ONE, 0}
        : (d64_vec3){0, 0, D64_FIX_ONE};
    d64_mat3_orthonormalize(m);
}

void d64_mat3_from_fwd_up(d64_mat3 *m, d64_vec3 fwd, d64_vec3 up)
{
    m->f = d64_vec3_norm(fwd);
    if (d64_vec3_len(up) >= 64) {
        m->u = d64_vec3_norm(up);
    } else {
        m->u = d64_fix_abs(m->f.y) < 58000
            ? (d64_vec3){0, D64_FIX_ONE, 0}
            : (d64_vec3){0, 0, D64_FIX_ONE};
    }
    d64_mat3_orthonormalize(m);
}
