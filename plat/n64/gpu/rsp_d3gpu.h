/* SPDX-License-Identifier: MIT */
/* Ported from MIT d3n64/ss2n64, extended with dynamic viewport SCALE/GUARD/CENTER in SET_VIEW. */
#ifndef D64_RSP_D3GPU_H
#define D64_RSP_D3GPU_H

#define SS2GPU_CMD_SET_XFORM       0
#define SS2GPU_CMD_SET_VIEW        1
#define SS2GPU_CMD_SET_MATERIAL    2
#define SS2GPU_CMD_MESH            3
#define SS2GPU_CMD_SET_TRANSLATION 4
#define SS2GPU_CMD_SET_POSITION    5

#define SS2GPU_PART_VERTS 32
#define SS2GPU_PART_TRIS  84
#define SS2GPU_MESH_PARTS 8

/* SET_XFORM */
#define SS2GPU_ST_M0I   0x000
#define SS2GPU_ST_M0F   0x010
#define SS2GPU_ST_M1I   0x020
#define SS2GPU_ST_M1F   0x030
#define SS2GPU_ST_M2I   0x040
#define SS2GPU_ST_M2F   0x050
#define SS2GPU_ST_TI    0x060
#define SS2GPU_ST_TF    0x070
#define SS2GPU_ST_XK    0x080
#define SS2GPU_XFORM_VECS 9
#define SS2GPU_TRANSLATION_VECS 2
#define SS2GPU_POSITION_MATRIX_BYTES 112

/* SET_VIEW (extended: dynamic SCALE, GUARD, CENTER for 320x240, 640x240, 640x400, split-screen) */
#define SS2GPU_ST_NFI    0x090
#define SS2GPU_ST_NFF    0x0A0
#define SS2GPU_ST_NUMI   0x0B0
#define SS2GPU_ST_NUMF   0x0C0
#define SS2GPU_ST_CLIPC  0x0D0
#define SS2GPU_ST_SCALE  0x0E0
#define SS2GPU_ST_GUARD  0x0F0
#define SS2GPU_ST_CENTER 0x100
#define SS2GPU_VIEW_VECS 8

/* SET_MATERIAL */
#define SS2GPU_ST_TINT   0x110
#define SS2GPU_ST_AFORCE 0x120
#define SS2GPU_ST_TEXF   0x130
#define SS2GPU_ST_TEXI   0x140
#define SS2GPU_ST_MODE   0x150
#define SS2GPU_MATERIAL_VECS 5
#define SS2GPU_ST_BYTES  0x160

/* Front faces are CCW in screen space (area < 0), matching rsp_d3gpu_tri.inc v0=1 (cull back). */
#define SS2GPU_CULL_BACK 1
#define SS2GPU_CULL_NONE 2

#define SS2GPU_GUARD_X 2560
#define SS2GPU_GUARD_Y 1920
#define SS2GPU_Z_FAR   0x7FFF0000

#endif
