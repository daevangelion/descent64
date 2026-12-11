/* SPDX-License-Identifier: MIT */
/* Ported from MIT d3n64 bc17338. */
/* The cart 3D back end's RSP microcode: an rspq overlay (libdragon) that
 * turns cooked vertex buffers into RDP triangles. plat/n64/gpu/gpu.c composes the
 * constants; rsp_d3gpu.h is what the two agree on.
 *
 * A MESH command draws a few parts. For each: DMA its record and up to 32
 * ss2_gpu_vtx_t into DMEM; per pair of
 * vertices transform to clip space (x, y, w, w/64: s15.16), take the clip
 * codes, divide (2^30 / w by a table reciprocal and one Newton step), write
 * screen x, y (s13.2), depth (s15.16), colour * tint, texture coordinates
 * (s10.5) and the perspective pair into the vertex cache; then DMA the index
 * bytes and send each triangle through the triangle routine
 * (rsp_d3gpu_tri.inc), which rejects, culls, or branches to the clipper.
 * The clipper cuts the triangle against the near and far planes and the
 * four guard planes in clip space, projects the new vertices and draws the
 * polygon as a fan.
 *
 * Vector lanes: the two halves of a register are the two vertices of a
 * pair; in each half the lanes are x, y, w, w/64. A 32-bit quantity is two
 * registers: "I" its high halfword, "F" its low. */
#include <rsp_queue.inc>
#include "rsp_d3gpu.h"

/* A vertex cache slot (also the VTX_ATTR_* of the triangle routine). */
#define SLOT_XY      0      /* screen x, y: s13.2 */
#define SLOT_Z       4      /* s15.16 */
#define SLOT_RGBA    8
#define SLOT_ST     12      /* s10.5 texels */
#define SLOT_W      16      /* 4 w, s15.16, saturated */
#define SLOT_INVW   20      /* 2^30 / w */
#define SLOT_CLIPI  24      /* clip x, y, w, w/64: high halfwords */
#define SLOT_CLIPF  32      /* ... low halfwords */
#define SLOT_FLAGS  40      /* clip byte, reject byte */
#define SLOT_SIZE   48
/* Bits of the clip byte, and the clipper's planes. The reject byte has the
 * same bits for the frustum planes (1 and 5 exchanged: it is taken in clip
 * space, where y points up), inverted. */
#define PLANE_LEFT    0x01
#define PLANE_TOP     0x02
#define PLANE_NEAR    0x04
#define PLANE_FAR     0x08
#define PLANE_RIGHT   0x10
#define PLANE_BOTTOM  0x20
#define CLIP_TEMPS   12     /* two new vertices a plane */
#define TRI_BYTES    176    /* a shaded, textured, depth-buffered RDP triangle */
/* rspq's scratch bytes, ours for the length of a command: the parts left,
 * the RDRAM address of the next record, and the record itself. */
#define MESH_LEFT    RSPQ_SCRATCH_MEM
#define MESH_NEXT    (RSPQ_SCRATCH_MEM + 4)
#define MESH_RECORD  (RSPQ_SCRATCH_MEM + 8)
/* The words of the MESH command, which stay in rspq's buffer. */
#define MESH_VERTICES CMD_ADDR(4, 16)
#define MESH_INDICES  CMD_ADDR(12, 16)

    .data

    RSPQ_BeginOverlayHeader
        RSPQ_DefineCommand SS2Cmd_SetVecs, 4 + 8*SS2GPU_XFORM_VECS
        RSPQ_DefineCommand SS2Cmd_SetVecs, 4 + 8*SS2GPU_VIEW_VECS
        RSPQ_DefineCommand SS2Cmd_SetVecs, 4 + 8*SS2GPU_MATERIAL_VECS
        RSPQ_DefineCommand SS2Cmd_Mesh,    16
        RSPQ_DefineCommand SS2Cmd_SetVecs, 4 + 8*SS2GPU_TRANSLATION_VECS
        RSPQ_DefineCommand SS2Cmd_SetPosition, 24
    RSPQ_EndOverlayHeader

    RSPQ_BeginSavedState
SS2_STATE:
    .fill SS2GPU_ST_BYTES, 1, 0
    RSPQ_EndSavedState

    .align 4
/* The second stage of the projection: lanes x, y, depth (SCALE/GUARD/CENTER live in SET_VIEW state). */
SS2_K_OFFI:   .half 0, 0, SS2GPU_Z_FAR >> 16, 0, 0, 0, SS2GPU_Z_FAR >> 16, 0
SS2_K_OFFF:   .half 0x8000, 0x8000, 0, 0, 0x8000, 0x8000, 0, 0
/* Vertex index to cache slot address (a word each: the low half is read). */
SS2_SLOT_TABLE:
    .set ss2_slot, 0
    .rept SS2GPU_PART_VERTS + 1
    .long SS2_VCACHE - 0xA4000000 + ss2_slot * SLOT_SIZE
    .set ss2_slot, ss2_slot + 1
    .endr

    .bss
    .align 6
/* The clipper's two vertex lists (slot addresses), 32 bytes each: the
 * address of one is the other's with bit 5 changed. */
SS2_CLIP_LIST:   .ds.b 64
/* One slot more than a part: an odd count computes a pair too many. */
SS2_VCACHE:      .ds.b SLOT_SIZE * (SS2GPU_PART_VERTS + 1)
SS2_CLIP_TEMP:   .ds.b SLOT_SIZE * CLIP_TEMPS
SS2_CLIP_TEMP_END:
/* The vertices as they come from RDRAM; once they are in the cache the same
 * bytes hold the index bytes and the two RDP triangles being assembled. */
SS2_VTX_IN:
SS2_IDX_BUF:     .ds.b 8 + 3*SS2GPU_PART_TRIS + 4
SS2_TRI_BUF:     .ds.b 2*TRI_BYTES
SS2_SCRATCH_END:
    .if (SS2_SCRATCH_END - SS2_VTX_IN) < 16*(SS2GPU_PART_VERTS + 2)
    .error "the vertex input does not fit its scratch"
    .endif

    .text

/* Constants of a part, all persistent through the vertex loop. */
#define vM0I     $v01
#define vM0F     $v02
#define vM1I     $v03
#define vM1F     $v04
#define vM2I     $v05
#define vM2F     $v06
#define vTI      $v07
#define vTF      $v08
#define vXK      $v09
#define vNFI     $v10
#define vNFF     $v11
/* Constants of SS2_ProjectPair. */
#define vNUMI    $v12
#define vNUMF    $v13
#define vOFFI    $v14
#define vOFFF    $v15
#define vSCALE   $v16
#define vGUARD   $v17
#define vCENTER  $v18
/* A pair's values. */
#define vT0      $v19
#define vCI      $v20
#define vCF      $v21
#define vT1      $v22
#define vT2      $v23
#define vT3      $v24
#define vT4      $v25
#define vRI      $v26
#define vRF      $v27
#define vT5      $v28
#define vSCR     $v29

    #############################################################
    # SS2Cmd_SetVecs: write state vectors.
    #   a0: low 12 bits, the byte offset of the first vector in the state
    #   then one half vector (8 bytes) per vector, stored twice
    #############################################################
    .func SS2Cmd_SetVecs
SS2Cmd_SetVecs:
    andi s0, a0, 0xFFF
    addiu s0, %lo(SS2_STATE)
    addiu s2, rspq_dmem_buf_ptr, %lo(RSPQ_DMEM_BUFFER)
    sub s1, s2, rspq_cmd_size
    addiu s1, 4
1:  ldv $v01.e0, 0,s1
    ldv $v01.e4, 0,s1
    addiu s1, 8
    sqv $v01, 0,s0
    bne s1, s2, 1b
    addiu s0, 16
    jr ra
    nop
    .endfunc

    #############################################################
    # SS2Cmd_SetPosition: load the exact camera matrix for this shift
    # from an immutable frame-local record, then write the translation.
    #############################################################
    .func SS2Cmd_SetPosition
SS2Cmd_SetPosition:
    move s0, a1
    li s4, %lo(SS2_STATE)
    jal DMAIn
    li t0, DMA_SIZE(SS2GPU_POSITION_MATRIX_BYTES, 1)
    li s0, %lo(SS2_STATE)
    addiu s1, rspq_dmem_buf_ptr, %lo(RSPQ_DMEM_BUFFER) - 16
    lqv $v01, SS2GPU_ST_TI,s0
    ldv $v02.e0, 0,s1
    ldv $v02.e4, 0,s1
    ldv $v03.e0, 8,s1
    ldv $v03.e4, 8,s1
    sqv $v01, SS2GPU_ST_XK,s0
    sqv $v02, SS2GPU_ST_TI,s0
    j RSPQ_Loop
    sqv $v03, SS2GPU_ST_TF,s0
    .endfunc

    #############################################################
    # SS2_ProjConsts: the constants of SS2_ProjectPair. Clobbers s7, t3.
    #############################################################
    .func SS2_ProjConsts
SS2_ProjConsts:
    li s7, %lo(SS2_STATE)
    li t3, %lo(SS2_K_OFFI)
    lqv vXK,     SS2GPU_ST_XK,s7
    lqv vNUMI,   SS2GPU_ST_NUMI,s7
    lqv vNUMF,   SS2GPU_ST_NUMF,s7
    lqv vOFFI,   0x00,t3
    lqv vOFFF,   0x10,t3
    lqv vSCALE,  SS2GPU_ST_SCALE,s7
    lqv vGUARD,  SS2GPU_ST_GUARD,s7
    jr ra
    lqv vCENTER, SS2GPU_ST_CENTER,s7
    .endfunc

    #############################################################
    # SS2_ProjectPair: clip space to the screen, for two vertices.
    #   vCI:vCF  clip x, y, w, w/64 (s15.16) of the two; overwritten
    #   s2, s5   their slots
    # Writes SLOT_XY, SLOT_Z, SLOT_W, SLOT_INVW of both.
    # Returns t2 = the guard test: bit 0, 1 = x, y at or below minus the
    # limit; bit 8, 9 = at or above it; bits 4, 5, 12, 13 the second vertex.
    # Clobbers t3, vT0-vT5, vRI, vRF, vSCR.
    #############################################################
    .func SS2_ProjectPair
SS2_ProjectPair:
    # r0 = 2^31 / (w/64 as an integer) = 2^21 / w: at most 2^-8 off.
    vrcph vT1.e3, vCI.e3
    vrcpl vT2.e3, vCF.e3
    vrcph vT1.e3, vCI.e7
    vrcpl vT2.e7, vCF.e7
    vrcph vT1.e7, vzero.e0
    # R0 = 2^30 / w (vRI:vRF), lanes 3 and 7 (stays positive s16 down to w > 0.5).
    vmudn vRF, vT2, K512
    vmadh vRI, vT1, K512
    # delta = (w * R0 >> 16) - 2^30: error in lanes 2 and 6 (vXK.e2 = -16384).
    vmudh vSCR, vXK, K1
    vmadl vSCR, vCF, vRF.h3
    vmadm vSCR, vCI, vRF.h3
    vmadn vT5, vCF, vRI.h3
    vmadh vT0, vCI, vRI.h3
    # delta4 = 4 * delta (lanes 2 and 6).
    vmudn vT5, vT5, K4
    vmadh vT0, vT0, K4
    # One Newton step: R = R0 - (R0 * delta4 >> 32) - 8 (vXK.e3 = 1). The 8 keeps
    # R strictly below 2^30 / w so (min_Wq * INVW) >> 32 <= 0xFFFF with zero wrap.
    vmudh vSCR, vXK, K8
    vmadm vSCR, vRI, vT5.h2
    vmadn vSCR, vRF, vT0.h2
    vmadh vSCR, vRI, vT0.h2
    vsar vT1, COP2_ACC_HI
    vsar vT2, COP2_ACC_MD
    vsubc vRF, vRF, vT2
    vsub vRI, vRI, vT1
    # Wq = 4 w, saturated (lanes 2 and 6).
    vmudn vT4, vCF, K4
    vmadh vT3, vCI, K4
    # Numerators x, y, the depth constant, 0; times R; >> 32: x/w, y/w and
    # depth/w with 14 fraction bits (vT1:vT2).
    li t3, 0x33
    ctc2 t3, COP2_CTRL_VCC
    vmrg vCI, vCI, vNUMI
    vmrg vCF, vCF, vNUMF
    vmudl vSCR, vCF, vRF.h3
    vmadm vSCR, vCI, vRF.h3
    vmadn vSCR, vCF, vRI.h3
    vmadh vSCR, vCI, vRI.h3
    vsar vT1, COP2_ACC_HI
    vsar vT2, COP2_ACC_MD
    # Times (2560, -1920, -8), plus (0.5, 0.5, far depth): quarter pixels
    # from the centre, rounded, and depth s15.16.
    vmudn vSCR, vOFFF, K1
    vmadh vSCR, vOFFI, K1
    vmadn vT2, vT2, vSCALE
    vmadh vT1, vT1, vSCALE
    vcr vSCR, vT1, vGUARD
    cfc2 t2, COP2_CTRL_VCC
    vadd vT1, vT1, vCENTER
    slv vT1.e0, SLOT_XY,s2
    slv vT1.e4, SLOT_XY,s5
    ssv vT1.e2, SLOT_Z,s2
    ssv vT2.e2, SLOT_Z+2,s2
    ssv vT1.e6, SLOT_Z,s5
    ssv vT2.e6, SLOT_Z+2,s5
    ssv vT3.e2, SLOT_W,s2
    ssv vT4.e2, SLOT_W+2,s2
    ssv vT3.e6, SLOT_W,s5
    ssv vT4.e6, SLOT_W+2,s5
    ssv vRI.e3, SLOT_INVW,s2
    ssv vRF.e3, SLOT_INVW+2,s2
    ssv vRI.e7, SLOT_INVW,s5
    jr ra
    ssv vRF.e7, SLOT_INVW+2,s5
    .endfunc

    #############################################################
    # SS2Cmd_Mesh: for each of a few parts, load its vertices and draw its
    # triangles.
    #   a0: low byte, the number of parts (at least 1)
    #   a1: RDRAM address of the mesh's vertices (16 bytes each, 16-byte
    #       aligned)
    #   a2: RDRAM address of the part records, 8-byte aligned: four
    #       halfwords each, the first vertex, the vertex count (1..32), the
    #       offset of the first index byte, the triangle count (1..84)
    #   a3: RDRAM address of the mesh's index bytes (three a triangle)
    #############################################################
    .func SS2Cmd_Mesh
SS2Cmd_Mesh:
    andi t0, a0, 0xFF
    sh t0, %lo(MESH_LEFT)(zero)
    sw a2, %lo(MESH_NEXT)(zero)
ss2_mesh_part:
    lw s0, %lo(MESH_NEXT)(zero)
    li s4, %lo(MESH_RECORD)
    jal DMAIn
    li t0, DMA_SIZE(8, 1)
    # a0 = vertex count << 16 | triangle count, a1 = the first vertex,
    # a2 = the first index byte.
    lhu t1, %lo(MESH_RECORD + 0)(zero)
    lhu t0, %lo(MESH_RECORD + 2)(zero)
    lhu t3, %lo(MESH_RECORD + 4)(zero)
    lhu a0, %lo(MESH_RECORD + 6)(zero)
    lw a1, MESH_VERTICES
    lw a2, MESH_INDICES
    sll t1, 4
    addu a1, t1
    addu a2, t3
    sll t1, t0, 16
    or a0, t1
    sll t0, 4
    li s4, %lo(SS2_VTX_IN)
    addu k0, s4, t0                 # the end of the input
    move s0, a1
    jal DMAIn
    addiu t0, -1

    jal SS2_ProjConsts
    li s7, %lo(SS2_STATE)
    lqv vM0I, SS2GPU_ST_M0I,s7
    lqv vM0F, SS2GPU_ST_M0F,s7
    lqv vM1I, SS2GPU_ST_M1I,s7
    lqv vM1F, SS2GPU_ST_M1F,s7
    lqv vM2I, SS2GPU_ST_M2I,s7
    lqv vM2F, SS2GPU_ST_M2F,s7
    lqv vTI,  SS2GPU_ST_TI,s7
    lqv vTF,  SS2GPU_ST_TF,s7
    lqv vNFI, SS2GPU_ST_NFI,s7
    lqv vNFF, SS2GPU_ST_NFF,s7

    li s1, %lo(SS2_VTX_IN)
    addiu s6, s1, 4
    li s2, %lo(SS2_VCACHE)
    addiu s5, s2, SLOT_SIZE
    # The loop is laid out for the RSP's pipeline: a vector operation and a
    # scalar one side by side issue in one cycle, and a vector register is
    # read four operations or more after the one that writes it (sooner
    # stalls). The accumulator chains cannot be interleaved with each
    # other, so the gaps hold the loads, the stores and the flag arithmetic.
    # The projection is SS2_ProjectPair's, with the numerators in vT5:vT0.
ss2_vtx_loop:
    ldv vT0.e0, 0,s1
    ldv vT0.e4, 16,s1
    luv vT3, 8,s6                               # colour (bytes << 7): lanes 0-3
    luv vT4, 24,s1                              # ... lanes 4-7
    llv vT5.e0, 8,s1                            # s, t
    # Rotate: the matrix is 32 bits a cell and the accumulator's upper 32
    # bits are the result (s15.16 before the power-of-two scale 2^h).
    vmudn vSCR, vM0F, vT0.h0;                   llv vT5.e4, 24,s1
    vmadh vSCR, vM0I, vT0.h0;                   lqv vT1, SS2GPU_ST_TEXF,s7
    vmadn vSCR, vM1F, vT0.h1;                   lqv vT2, SS2GPU_ST_TEXI,s7
    vmadh vSCR, vM1I, vT0.h1;                   lqv vRI, SS2GPU_ST_AFORCE,s7
    vmadn vSCR, vM2F, vT0.h2;                   lqv vRF, SS2GPU_ST_TINT,s7
    vmadh vSCR, vM2I, vT0.h2;                   li t3, 0x0F
    vsar vCF, COP2_ACC_MD;                      ctc2 t3, COP2_CTRL_VCC
    vsar vCI, COP2_ACC_HI;                      addiu s1, 32
    # clip = translation + rotated * 2^h, saturated.
    vmudn vSCR, vTF, K1;                        addiu s6, 32
    vmadh vSCR, vTI, K1
    vmadn vCF, vCF, vXK.e0
    vmadh vCI, vCI, vXK.e0
    # Colour of the two; texture coordinates, 1/1024 of a repeat to s10.5
    # texels, saturated.
    vmrg vT0, vT3, vT4
    vmudm vSCR, vT5, vT1
    vmadh vT5, vT5, vT2
    # Frustum: x, y against -w and w (t0: bits 0, 1 at or below -w; bits 8,
    # 9 at or above w); w below near (t1 bit 2); w/64 below far/64 (bit 3).
    vch vSCR, vCI, vCI.h2;                      sdv vCI.e0, SLOT_CLIPI,s2
    vcl vSCR, vCF, vCF.h2;                      sdv vCI.e4, SLOT_CLIPI,s5
    cfc2 t0, COP2_CTRL_VCC
    vsubc vSCR, vCF, vNFF;                      sdv vCF.e0, SLOT_CLIPF,s2
    vlt vSCR, vCI, vNFI;                        sdv vCF.e4, SLOT_CLIPF,s5
    cfc2 t1, COP2_CTRL_VCC
    # Depth fog alpha (lanes 3, 7): 0x7fff - sat_s16(max(w_i - fog_near, 0) * fog_scale).
    # vSCALE.e3 = fog_near, vCENTER.e3 = fog_scale (0 when off -> alpha 255).
    vsub vSCR, vCI, vSCALE.e3
    vge vSCR, vSCR, vzero
    vmudh vSCR, vSCR, vCENTER.e3
    vxor vSCR, vSCR, vGUARD.e3
    vmov vT0.e3, vSCR.e2
    vmov vT0.e7, vSCR.e6
    vor vT0, vT0, vRI
    # Vertex colour; opaque alpha is forced by AFORCE when fog is off.
    vmulf vT0, vT0, vRF;                        li t5, 0x33
    # The reciprocal (see SS2_ProjectPair; the error term is in vT1:vT2
    # here). Beside it, the flags: six bits a vertex, 0 and 1 from the low
    # test bits, 2 near, 3 far, 4 and 5 from the high test bits. The reject
    # byte is the frustum's, inverted. The colour store writes eight bytes:
    # the texture coordinates go over its second half.
    ctc2 t5, COP2_CTRL_VCC;                     vrcph vT1.e3, vCI.e3
    xori t1, 0x88;                              vrcpl vT2.e3, vCF.e3
    andi t1, 0xCC;                              vrcph vT1.e3, vCI.e7
    andi t0, 0x3333;                            vrcpl vT2.e7, vCF.e7
    or t0, t1;                                  vrcph vT1.e7, vzero.e0
    andi t3, t0, 0x030F;                        vadd vT0, vT0, K64
    srl t4, t3, 4;                              vmudn vRF, vT2, K512
    or t3, t4;                                  vmadh vRI, vT1, K512
    xori t3, 0x3F;                              vmudh vSCR, vXK, K1
    sb t3, SLOT_FLAGS+1(s2);                    vmadl vSCR, vCF, vRF.h3
    srl t0, 4;                                  vmadm vSCR, vCI, vRF.h3
    suv vT0.e0, SLOT_RGBA,s2;                   vmadn vT2, vCF, vRI.h3
    suv vT0.e4, SLOT_RGBA,s5;                   vmadh vT1, vCI, vRI.h3
    slv vT5.e0, SLOT_ST,s2;                     vmudn vT4, vT2, K4
    slv vT5.e4, SLOT_ST,s5;                     vmadh vT3, vT1, K4
    andi t3, t0, 0x030F;                        vmudh vSCR, vXK, K8
    srl t4, t3, 4;                              vmadm vSCR, vRI, vT4.h2
    or t3, t4;                                  vmadn vSCR, vRF, vT3.h2
    xori t3, 0x3F;                              vmadh vSCR, vRI, vT3.h2
    sb t3, SLOT_FLAGS+1(s5);                    vsar vT2, COP2_ACC_MD
    vsar vT1, COP2_ACC_HI
    vmrg vT5, vCI, vNUMI
    vmrg vT0, vCF, vNUMF
    vsubc vRF, vRF, vT2
    vsub vRI, vRI, vT1
    vmudn vT4, vCF, K4                          # Wq = 4 w, saturated
    vmadh vT3, vCI, K4
    vmudl vSCR, vT0, vRF.h3
    vmadm vSCR, vT5, vRF.h3;                    ssv vRF.e3, SLOT_INVW+2,s2
    vmadn vSCR, vT0, vRI.h3;                    ssv vRF.e7, SLOT_INVW+2,s5
    vmadh vSCR, vT5, vRI.h3;                    ssv vRI.e3, SLOT_INVW,s2
    vsar vT2, COP2_ACC_MD;                      ssv vRI.e7, SLOT_INVW,s5
    vsar vT1, COP2_ACC_HI;                      ssv vT4.e2, SLOT_W+2,s2
    vmudn vSCR, vOFFF, K1;                      ssv vT4.e6, SLOT_W+2,s5
    vmadh vSCR, vOFFI, K1;                      ssv vT3.e2, SLOT_W,s2
    vmadn vT2, vT2, vSCALE;                     ssv vT3.e6, SLOT_W,s5
    vmadh vT1, vT1, vSCALE;                     sltu t3, s1, k0
    # (The guard test waits for the screen coordinates; nothing is left to
    # do meanwhile.) The clip byte is the guard band's.
    vcr vSCR, vT1, vGUARD;                      ssv vT2.e2, SLOT_Z+2,s2
    cfc2 t2, COP2_CTRL_VCC;                     vadd vT1, vT1, vCENTER
    ssv vT2.e6, SLOT_Z+2,s5
    andi t2, 0x3333
    or t2, t1
    andi t5, t2, 0x030F
    srl t4, t5, 4
    or t5, t4
    sb t5, SLOT_FLAGS(s2)
    srl t2, 4
    andi t5, t2, 0x030F
    srl t4, t5, 4
    or t5, t4
    sb t5, SLOT_FLAGS(s5)
    slv vT1.e0, SLOT_XY,s2
    slv vT1.e4, SLOT_XY,s5
    ssv vT1.e2, SLOT_Z,s2
    ssv vT1.e6, SLOT_Z,s5
    addiu s2, 2*SLOT_SIZE
    bnez t3, ss2_vtx_loop
    addiu s5, 2*SLOT_SIZE

    # Sky projects an eye-centred cube for texture perspective. Its
    # preclipped vertices store the independent aperture Z in RG/BA.
    lhu t2, SS2GPU_ST_MODE+4(s7)
    beqz t2, 2f
    li t0, %lo(SS2_VTX_IN)
    li t1, %lo(SS2_VCACHE)
1:  lw t5, 12(t0)
    sw t5, SLOT_Z(t1)
    addiu t0, 16
    bne t0, s1, 1b
    addiu t1, SLOT_SIZE
2:
    # The index bytes. k1 = their end, s6 = the cursor.
    andi k1, a0, 0xFFFF
    sll t1, k1, 1
    addu k1, t1
    andi t0, a2, 7
    addu t0, k1
    li s4, %lo(SS2_IDX_BUF)
    move s0, a2
    jal DMAIn
    addiu t0, -1
    move s6, s4
    addu k1, s4
    li t3, %lo(SS2_STATE)
    lhu fp, SS2GPU_ST_MODE(t3)       # the RDP triangle command
    lhu v0, SS2GPU_ST_MODE+2(t3)     # culling
    li v1, 0x3F00                   # clip when a clip flag is set
    li k0, 0
ss2_tri_loop:
    lbu t0, 0(s6)
    lbu t1, 1(s6)
    lbu t2, 2(s6)
    sll t0, 2
    sll t1, 2
    sll t2, 2
    lhu a1, %lo(SS2_SLOT_TABLE)+2(t0)
    lhu a2, %lo(SS2_SLOT_TABLE)+2(t1)
    lhu a3, %lo(SS2_SLOT_TABLE)+2(t2)
    # k0 always indexes the free double-buffer slot; RDPQ_TRIANGLE_ON_EMIT flips
    # it only when a new async DMA is actually launched.
    addiu s3, k0, %lo(SS2_TRI_BUF)
    addiu s6, 3
    jal RDPQ_Triangle_Send_Async
    move a0, fp
ss2_tri_next:
    bne s6, k1, ss2_tri_loop
    nop
    # The last triangle goes to the RDP before the next part's work.
    jal RDPQ_Triangle_Send_End
    nop
    lhu t0, %lo(MESH_LEFT)(zero)
    lw t1, %lo(MESH_NEXT)(zero)
    addiu t0, -1
    addiu t1, 8
    sh t0, %lo(MESH_LEFT)(zero)
    bnez t0, ss2_mesh_part
    sw t1, %lo(MESH_NEXT)(zero)
    j RSPQ_Loop
    nop
    .endfunc

    #############################################################
    # RDPQ_Triangle_Clip: the triangle routine comes here with the three
    # slots in a1, a2, a3 when one of them has a clip flag.
    # Sutherland-Hodgman over the flagged planes; the lists hold slot
    # addresses. A cache vertex is outside a plane when its flag says so (so
    # that two triangles sharing an edge cut it, or not, together); a new
    # vertex by the sign of its distance. Near and far go first: a vertex
    # behind the near plane has no screen position, so its guard flags mean
    # nothing, and what the near plane leaves may be anywhere: a triangle
    # cut by it is cut by all four guard planes.
    #############################################################
    .func RDPQ_Triangle_Clip
RDPQ_Triangle_Clip:
    lbu t0, SLOT_FLAGS(a1)
    lbu t1, SLOT_FLAGS(a2)
    lbu t2, SLOT_FLAGS(a3)
    or t0, t1
    or sp, t0, t2                   # the planes to cut against
    andi t0, sp, PLANE_NEAR
    beqz t0, 1f
    li s0, %lo(SS2_CLIP_LIST)        # the list read
    ori sp, PLANE_LEFT|PLANE_TOP|PLANE_RIGHT|PLANE_BOTTOM
1:  sh a1, 0(s0)
    sh a2, 2(s0)
    sh a3, 4(s0)
    addiu s1, s0, 6                 # ... and its end
    li s7, %lo(SS2_CLIP_TEMP)        # the next new vertex
    li t9, PLANE_NEAR
ss2_clip_plane:
    and t0, sp, t9
    beqz t0, ss2_clip_plane_next
    xori s2, s0, 32                 # the list written
    lhu a1, -2(s1)                  # the previous vertex: the last
    jal SS2_ClipDist
    move a0, a1
    move t7, t0
    move t8, t1
    move s4, s0
ss2_clip_vertex:
    lhu a2, 0(s4)
    jal SS2_ClipDist
    move a0, a2
    move s3, t0
    beq t1, t8, ss2_clip_same
    move t6, t1
    # The edge crosses: cut it from its inside end.
    beqz t6, ss2_clip_in_cur
    sltiu t0, s7, %lo(SS2_CLIP_TEMP_END)
    move a0, a1
    move a3, a2
    move t2, t7
    b ss2_clip_cut
    move t3, s3
ss2_clip_in_cur:
    move a0, a2
    move a3, a1
    move t2, s3
    move t3, t7
ss2_clip_cut:
    beqz t0, ss2_clip_done           # out of new vertices: drop the triangle
    nop
    jal SS2_ClipIntersect
    nop
    sh s7, 0(s2)
    addiu s2, 2
    addiu s7, SLOT_SIZE
ss2_clip_same:
    bnez t6, ss2_clip_skip
    nop
    sh a2, 0(s2)
    addiu s2, 2
ss2_clip_skip:
    move a1, a2
    move t7, s3
    move t8, t6
    addiu s4, 2
    bne s4, s1, ss2_clip_vertex
    nop
    xori s0, 32
    move s1, s2
    subu t0, s1, s0
    sltiu t0, t0, 6
    bnez t0, ss2_clip_done           # fewer than three vertices are left
    nop
ss2_clip_plane_next:
    # Near, far, right, bottom, left, top.
    sll t9, 1
    andi t0, t9, 0x40
    beqz t0, 2f
    li t0, PLANE_NEAR
    li t9, PLANE_LEFT
2:  bne t9, t0, ss2_clip_plane
    nop

    # Project the new vertices of the final list.
    jal SS2_ProjConsts
    move s4, s0
ss2_clip_project:
    lhu s2, 0(s4)
    sltiu t0, s2, %lo(SS2_CLIP_TEMP)
    bnez t0, 1f
    addiu s4, 2
    ldv vCI.e0, SLOT_CLIPI,s2
    ldv vCI.e4, SLOT_CLIPI,s2
    ldv vCF.e0, SLOT_CLIPF,s2
    ldv vCF.e4, SLOT_CLIPF,s2
    jal SS2_ProjectPair
    move s5, s2
1:  bne s4, s1, ss2_clip_project
    nop

    # A fan from the first vertex; the clip flags no longer count.
    lhu s2, 0(s0)
    addiu s4, s0, 2
    addiu s1, -2
    li v1, 0
ss2_clip_fan:
    lhu a2, 0(s4)
    lhu a3, 2(s4)
    move a1, s2
    addiu s3, k0, %lo(SS2_TRI_BUF)
    addiu s4, 2
    jal RDPQ_Triangle_Send_Async
    move a0, fp
    bne s4, s1, ss2_clip_fan
    nop
ss2_clip_done:
    j ss2_tri_next
    li v1, 0x3F00
    .endfunc

    #############################################################
    # SS2_ClipDist: a vertex against the plane t9.
    #   a0: slot    t9: plane bit
    # Returns t0 = the distance (positive inside; clip units, s15.16, >> 2
    # for near and far, 9w/32 +- x/4 or y/4 for the guard planes at 9/8 w),
    # t1 = 1 when the vertex is outside. Clobbers t2-t4.
    #############################################################
    .func SS2_ClipDist
SS2_ClipDist:
    lh t2, SLOT_CLIPI+4(a0)
    lhu t3, SLOT_CLIPF+4(a0)
    sll t2, 16
    or t2, t3
    sra t2, 2                       # w >> 2
    andi t3, t9, PLANE_NEAR|PLANE_FAR
    beqz t3, ss2_dist_side
    li t4, %lo(SS2_STATE)
    andi t3, t9, PLANE_NEAR
    beqz t3, ss2_dist_far
    lw t0, SS2GPU_ST_CLIPC(t4)
    b ss2_dist_done
    subu t0, t2, t0                 # w - near
ss2_dist_far:
    lw t0, SS2GPU_ST_CLIPC+4(t4)
    b ss2_dist_done
    subu t0, t0, t2                 # far - w
ss2_dist_side:
    sra t3, t2, 3                   # (w >> 2) >> 3
    addu t2, t2, t3                 # 9w / 32
    andi t3, t9, PLANE_TOP|PLANE_BOTTOM
    sltu t3, zero, t3
    sll t3, 1
    addu t3, a0                     # x, or y two bytes on
    lh t0, SLOT_CLIPI(t3)
    lhu t4, SLOT_CLIPF(t3)
    sll t0, 16
    or t0, t4
    sra t0, 2                       # coord >> 2 (8 * coord / 32)
    andi t3, t9, PLANE_TOP|PLANE_RIGHT
    beqz t3, 1f
    nop
    subu t0, zero, t0
1:  addu t0, t2, t0                 # 9w/32 + coord/4 (left, bottom) or - (right, top)
ss2_dist_done:
    sltiu t3, a0, %lo(SS2_CLIP_TEMP)
    beqz t3, 2f
    lbu t1, SLOT_FLAGS(a0)
    and t1, t9
    jr ra
    sltu t1, zero, t1
2:  jr ra
    srl t1, t0, 31
    .endfunc

    #############################################################
    # SS2_ClipIntersect: the point where an edge leaves a plane.
    #   a0: the inside slot    a3: the outside slot
    #   t2, t3: their distances    s7: the slot written
    # q = floor(65536 * din / (din - dout)), 1..65535; every attribute is
    # (inside * (65536 - q) + outside * q) >> 16, so the new vertex is on
    # the edge whatever the rounding of q. Clobbers t0-t5, $v01-$v08, vT0.
    #############################################################
    .func SS2_ClipIntersect
SS2_ClipIntersect:
    bgez t2, 1f
    nop
    move t2, zero
1:  bltz t3, 2f
    nop
    li t3, -1
2:  subu t3, t2, t3                 # din - dout: at least 1
    li t4, 0
    li t5, 16
3:  sll t2, 1
    sltu t0, t2, t3
    sll t4, 1
    bnez t0, 4f
    addiu t5, -1
    subu t2, t3
    ori t4, 1
4:  bnez t5, 3b
    nop
    sltiu t0, t4, 1
    or t4, t0
    subu t5, zero, t4
    mtc2 t4, vT0.e0                 # q
    mtc2 t5, vT0.e1                 # 65536 - q
    vxor $v02, $v02, $v02
    vxor $v04, $v04, $v04
    # Seed ST fractional halves (lanes 4-5) with 0x8000 so interpolated s10.5 rounds to nearest.
    li t0, %lo(SS2_K_OFFF)
    llv $v02.e4, 0,t0
    llv $v04.e4, 0,t0
    # x, y, w, w/64 (s15.16) and s, t (as integers) of the two ends.
    ldv $v01.e0, SLOT_CLIPI,a0
    llv $v01.e4, SLOT_ST,a0
    ldv $v02.e0, SLOT_CLIPF,a0
    ldv $v03.e0, SLOT_CLIPI,a3
    llv $v03.e4, SLOT_ST,a3
    ldv $v04.e0, SLOT_CLIPF,a3
    luv $v05, SLOT_RGBA,a0
    luv $v06, SLOT_RGBA,a3
    vmudl vSCR, $v02, vT0.e1
    vmadm vSCR, $v01, vT0.e1
    vmadl vSCR, $v04, vT0.e0
    vmadm $v07, $v03, vT0.e0
    vmadn $v08, vzero, vzero
    vmudm vSCR, $v05, vT0.e1
    vmadm $v05, $v06, vT0.e0
    sdv $v07.e0, SLOT_CLIPI,s7
    sdv $v08.e0, SLOT_CLIPF,s7
    suv $v05, SLOT_RGBA,s7
    slv $v07.e4, SLOT_ST,s7
    li t0, 0x003F                   # inside everything
    jr ra
    sh t0, SLOT_FLAGS(s7)
    .endfunc

/* The triangle routine; a rejected or culled triangle returns to the caller. */
#define RDPQ_Triangle_Cull   JrRa
#define VTX_ATTR_XY          SLOT_XY
#define VTX_ATTR_Z           SLOT_Z
#define VTX_ATTR_RGBA        SLOT_RGBA
#define VTX_ATTR_ST          SLOT_ST
#define VTX_ATTR_Wi          SLOT_W
#define VTX_ATTR_Wf          (SLOT_W+2)
#define VTX_ATTR_INVWi       SLOT_INVW
#define VTX_ATTR_INVWf       (SLOT_INVW+2)
#define VTX_ATTR_CLIPFLAGS   SLOT_FLAGS
#define RDPQ_TRIANGLE_ON_EMIT xori k0, TRI_BYTES
#include "rsp_d3gpu_tri.inc"
