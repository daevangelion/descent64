/* SPDX-License-Identifier: MIT */
#ifndef D64_FIXED_H
#define D64_FIXED_H

#include <stdint.h>

/* Q16.16 fixed-point scalar, 3-vector, and 3x3 row/basis matrix (right, up, fwd). */
typedef int32_t d64_fix;

#define D64_FIX_ONE   65536
#define D64_FIX_HALF  32768
#define D64_I2F(i)    ((d64_fix)((int32_t)(i) << 16))
#define D64_F2I(f)    ((int32_t)((f) >> 16))

typedef struct {
    d64_fix x;
    d64_fix y;
    d64_fix z;
} d64_vec3;

typedef struct {
    d64_vec3 r; /* right (+X) */
    d64_vec3 u; /* up    (+Y) */
    d64_vec3 f; /* fwd   (+Z) */
} d64_mat3;

static inline d64_fix d64_fix_mul(d64_fix a, d64_fix b)
{
    return (d64_fix)(((int64_t)a * (int64_t)b) >> 16);
}

static inline d64_fix d64_fix_div(d64_fix a, d64_fix b)
{
    if (b == 0)
        return a >= 0 ? INT32_MAX : INT32_MIN;
    return (d64_fix)(((int64_t)a << 16) / (int64_t)b);
}

static inline d64_fix d64_fix_abs(d64_fix v)
{
    return v < 0 ? -v : v;
}

static inline d64_fix d64_fix_clamp(d64_fix v, d64_fix lo, d64_fix hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Angle units: 0..65535 = full circle (2*pi). */
d64_fix d64_sin(int32_t angle);
d64_fix d64_cos(int32_t angle);
uint32_t d64_isqrt64(uint64_t v);
d64_fix d64_fix_sqrt(d64_fix v);

d64_fix d64_vec3_dot(d64_vec3 a, d64_vec3 b);
d64_vec3 d64_vec3_cross(d64_vec3 a, d64_vec3 b);
d64_fix d64_vec3_len(d64_vec3 v);
d64_vec3 d64_vec3_norm(d64_vec3 v);

void d64_mat3_identity(d64_mat3 *m);
void d64_mat3_orthonormalize(d64_mat3 *m);
void d64_mat3_rotate_local(d64_mat3 *m, int32_t pitch, int32_t yaw, int32_t roll);
void d64_mat3_from_fwd(d64_mat3 *m, d64_vec3 fwd);
void d64_mat3_from_fwd_up(d64_mat3 *m, d64_vec3 fwd, d64_vec3 up);

#endif
