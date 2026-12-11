/* SPDX-License-Identifier: MIT */
#ifndef D64_PACK_H
#define D64_PACK_H

#include <stdint.h>
#include "d64/gpu.h"

/* All pack payloads are big-endian, 16-byte aligned, zero-pointer-fixup. */
#define D64_FTAB_MAGIC  0x44363446u /* "D64F" */
#define D64_LVL_MAGIC   0x444C564Cu /* "DLVL" */
#define D64_TEX_MAGIC   0x44544558u /* "DTEX" */
#define D64_MESH_MAGIC  0x444D5348u /* "DMSH" */
#define D64_UI_MAGIC    0x44554938u /* "DUI8" */
#define D64_BRF_MAGIC   0x44425246u /* "DBRF" */
#define D64_SFX_MAGIC   0x44534658u /* "DSFX" */
#define D64_SPR_MAGIC   0x44535052u /* "DSPR" */
#define D64_ROB_MAGIC   0x44524F42u /* "DROB" */
#define D64_WPN_MAGIC   0x4457504Eu /* "DWPN" */
#define D64_OBJTEX_MAGIC 0x444F424Au /* "DOBJ" */

#define D64_PACK_VERSION 1u
#define D64_MESH_VERSION 2u
#define D64_SPR_VERSION  2u
#define D64_ROB_VERSION  3u

/* File IDs in D64F table (sorted ascending). */
enum {
    D64_FID_MANIFEST  = 0x00000001u,
    D64_FID_MESHES    = 0x00000002u,
    D64_FID_SFX       = 0x00000003u,
    D64_FID_BRIEFING  = 0x00000004u,
    D64_FID_MIDD      = 0x00000005u, /* libn64midi song directory & records */
    D64_FID_MIDB      = 0x00000006u, /* libn64midi B64A 4-bit ADPCM sample bank */
    D64_FID_SPRITES   = 0x00000007u, /* 32x32 CI4 billboard sprite bank (DSPR) */
    D64_FID_ROBOTS    = 0x00000008u, /* 24-entry D1 robot archetype table (DROB v2) */
    D64_FID_WEAPONS   = 0x00000009u, /* 30-entry D1 weapon table (DWPN) */
    D64_FID_OBJTEX    = 0x0000000au, /* 32x32 CI4 POF object texture bank (DOBJ) */
    D64_FID_UI_BASE   = 0x00000010u, /* +0 menu, +1 brief01, +2 brief02, +3 brief03, +4 moon01 */
    D64_FID_LVL_BASE  = 0x00000100u, /* +level_idx (0..31) */
    D64_FID_TEX_BASE  = 0x00000200u  /* +level_idx (0..31) */
};

/* Pack manifest game flags (d64_manifest_hdr_t.flags). */
enum {
    D64_GAME_FLAG_D1    = 1u << 0,
    D64_GAME_FLAG_D2    = 1u << 1,
    D64_GAME_FLAG_MIDI  = 1u << 2
};

enum {
    D64_UI_MENU   = 0,
    D64_UI_BRIEF1 = 1,
    D64_UI_BRIEF2 = 2,
    D64_UI_BRIEF3 = 3,
    D64_UI_MOON1  = 4,
    D64_UI_TITLE  = 5,
    D64_UI_VENUS1 = 6,
    D64_UI_MERC1  = 7,
    D64_UI_SCORES = 8,
    D64_UI_STARS  = 9,
    D64_UI_END1   = 10,
    D64_UI_COUNT  = 11
};

enum {
    D64_MESH_ROBOT_BASE  = 0,  /* 0..23: Full-detail D1 Robot POF models */
    D64_MESH_REACTOR     = 24, /* Mine Reactor (POF[39]) */
    D64_MESH_SHIP        = 25, /* Pyro-GX Player Ship (POF[44] or POF[43]) */
    D64_MESH_LASER          = 26, /* Laser Outer Sheath (POF[46]) */
    D64_MESH_MISSILE        = 27, /* Concussion Missile (POF[62]) */
    D64_MESH_MISSILE_HVY    = 28, /* Mega Missile (POF[70]) */
    D64_MESH_DOOR           = 29, /* Fallback Door / Cube (synth mode) */
    D64_MESH_FUSION         = 30, /* Fusion Outer Sheath (POF[66]) */
    D64_MESH_FLARE          = 31, /* Flare (POF[63]) */
    D64_MESH_EXIT           = 32, /* Intact Mine Exit Structure (POF[41]) */
    D64_MESH_EXIT_DESTROYED = 33, /* Destroyed Mine Exit Crater (POF[42]) */
    D64_MESH_LASER_INNER    = 34, /* Laser Inner Core (POF[49]) */
    D64_MESH_FUSION_INNER   = 35, /* Fusion Inner Core (POF[67]) */
    D64_MESH_HOMING         = 36, /* Homing Missile (POF[68]) */
    D64_MESH_SMART          = 37, /* Smart Missile (POF[69]) */
    D64_MESH_COUNT          = 38, /* Canonical D1/base slot count */
    D64_MESH_MAX            = 128 /* Max cooked DMSH slots (D2 appends 38..N-1) */
};

enum {
    D64_SPR_LIFE      = 0,
    D64_SPR_ENERGY    = 1,
    D64_SPR_SHIELD    = 2,
    D64_SPR_LASER     = 3,
    D64_SPR_KEY_BLUE  = 4,
    D64_SPR_KEY_RED   = 5,
    D64_SPR_KEY_GOLD  = 6,
    D64_SPR_CONC1     = 7,
    D64_SPR_CONC4     = 8,
    D64_SPR_QUAD      = 9,
    D64_SPR_VULCAN    = 10,
    D64_SPR_SPREAD    = 11,
    D64_SPR_PLASMA    = 12,
    D64_SPR_FUSION    = 13,
    D64_SPR_PROX      = 14,
    D64_SPR_HOMING1   = 15,
    D64_SPR_HOMING4   = 16,
    D64_SPR_SMART     = 17,
    D64_SPR_MEGA      = 18,
    D64_SPR_VAMMO     = 19,
    D64_SPR_CLOAK     = 20,
    D64_SPR_INVULN    = 21,
    D64_SPR_HOSTAGE     = 22,
    D64_SPR_EXPLOSION   = 23,
    D64_SPR_SPREAD_BLOB = 24,
    D64_SPR_PLASMA_BLOB = 25,
    D64_SPR_PROX_BOMB   = 26,
    D64_SPR_BLOB_01     = 27,
    D64_SPR_BLOB_02     = 28,
    D64_SPR_BLOB_03     = 29,
    D64_SPR_SPARK_1     = 30,
    D64_SPR_SPARK_2     = 31,
    D64_SPR_SPARK_3     = 32,
    D64_SPR_SPARK_4     = 33,
    D64_SPR_FUSION_HIT  = 34,
    D64_SPR_EXP_BIG     = 35,
    D64_SPR_MUZZLE      = 36,
    D64_SPR_COUNT       = 37,
    /* Descent 2 extended powerups (37..54) & weapon projectile vclips (55..61) */
    D64_SPR_D2_GAUSS        = 37,
    D64_SPR_D2_HELIX        = 38,
    D64_SPR_D2_PHOENIX      = 39,
    D64_SPR_D2_OMEGA        = 40,
    D64_SPR_D2_SUPER_LASER  = 41,
    D64_SPR_D2_FULL_MAP     = 42,
    D64_SPR_D2_CONVERTER    = 43,
    D64_SPR_D2_AMMO_RACK    = 44,
    D64_SPR_D2_AFTERBURNER  = 45,
    D64_SPR_D2_HEADLIGHT    = 46,
    D64_SPR_D2_FLASH1       = 47,
    D64_SPR_D2_FLASH4       = 48,
    D64_SPR_D2_GUIDED1      = 49,
    D64_SPR_D2_GUIDED4      = 50,
    D64_SPR_D2_SMART_MINE4  = 51,
    D64_SPR_D2_MERCURY1     = 52,
    D64_SPR_D2_MERCURY4     = 53,
    D64_SPR_D2_EARTHSHAKER  = 54,
    D64_SPR_D2_HELIX_BLOB   = 55,
    D64_SPR_D2_PHOENIX_BLOB = 56,
    D64_SPR_D2_OMEGA_BLOB   = 57,
    D64_SPR_D2_SMART_MINE   = 58,
    D64_SPR_D2_DIM_BLOB     = 59,
    D64_SPR_D2_ICE_BLOB     = 60,
    D64_SPR_D2_SM_BLOB      = 61,
    D64_SPR_D2_COUNT        = 62
};

#define D64_ROB_COUNT 24u
#define D64_ROB_MAX   72u
#define D64_WPN_COUNT 30u
#define D64_WPN_MAX   64u
#define D64_COLL_FLAG_LAVA 0x8000u

#define D64_SFX_FLAG_ADPCM 1u

enum {
    D64_SFX_LASER       = 0,
    D64_SFX_HIT         = 1,
    D64_SFX_DMG         = 2,
    D64_SFX_MISSILE     = 3,
    D64_SFX_DOOR        = 4,
    D64_SFX_POWERUP     = 5,
    D64_SFX_EXPLODE     = 6,
    D64_SFX_ALARM       = 7,
    D64_SFX_LASER_HI    = 8,
    D64_SFX_VULCAN      = 9,
    D64_SFX_SPREAD      = 10,
    D64_SFX_PLASMA      = 11,
    D64_SFX_FUSION      = 12,
    D64_SFX_FUSION_CHG  = 13,
    D64_SFX_FLARE       = 14,
    D64_SFX_MISSILE_BIG = 15,
    D64_SFX_PROX        = 16,
    D64_SFX_EXPLODE_BIG = 17,
    D64_SFX_BUMP        = 18,
    D64_SFX_DOOR_CLOSE  = 19,
    D64_SFX_HOSTAGE     = 20,
    D64_SFX_FUEL        = 21,
    D64_SFX_MONITOR     = 22,
    D64_SFX_MATCEN      = 23,
    D64_SFX_ROBOT_LASER = 24,
    D64_SFX_ROBOT_SEE   = 25,
    D64_SFX_CLOAK       = 26,
    D64_SFX_WPN_SW      = 27,
    D64_SFX_COUNT       = 28
};

/* Segment special flags (d64_seg_t.flags). */
enum {
    D64_SEG_FLAG_FUELCEN  = 1u << 0,
    D64_SEG_FLAG_REPAIR   = 1u << 1,
    D64_SEG_FLAG_CNTRLCEN = 1u << 2,
    D64_SEG_FLAG_MATCEN   = 1u << 3
};

/* Wall/door types (d64_door_spawn_t.wall_type). */
enum {
    D64_WALL_BLASTABLE = 1u,
    D64_WALL_DOOR      = 2u,
    D64_WALL_ILLUSION  = 3u,
    D64_WALL_OPEN      = 4u,
    D64_WALL_CLOSED    = 5u,
    D64_WALL_OVERLAY   = 6u,
    D64_WALL_CLOAKED   = 7u
};

/* Key & door behavior flags (d64_door_spawn_t.key_flags). */
enum {
    D64_KEY_BLUE            = 1u << 0,
    D64_KEY_GOLD            = 1u << 1,
    D64_KEY_RED             = 1u << 2,
    D64_DOOR_FLAG_AUTO      = 1u << 3,
    D64_DOOR_FLAG_LOCKED    = 1u << 4,
    D64_DOOR_FLAG_REACTOR   = 1u << 5,
    D64_DOOR_FLAG_EXIT_TRIG = 1u << 6,
    D64_DOOR_FLAG_CTRL_TRIG = 1u << 7
};

/* Extended Descent 2 door/wall flags (d64_door_spawn_t.d2_flags). */
enum {
    D64_DOOR_FLAG_FORCEFIELD = 1u << 0,
    D64_DOOR_FLAG_CLOAKED    = 1u << 1,
    D64_DOOR_FLAG_HIDDEN     = 1u << 2
};

#define D64_DOOR_MAX_FRAMES 12u
#define D64_PANEL_FLAG_LIGHT 0x01u

/* Material surface hazard/behavior flags packed in d64_tex_entry_t.flags bits 4..6. */
enum {
    D64_MAT_LAVA       = 1u << 0,
    D64_MAT_WATER      = 1u << 1,
    D64_MAT_FORCEFIELD = 1u << 2
};
#define D64_TEX_MAT_SHIFT 4u
#define D64_TEX_MAT_MASK  0x70u
#define D64_TEX_MAT_FLAGS(te) ((uint8_t)(((te)->flags & D64_TEX_MAT_MASK) >> D64_TEX_MAT_SHIFT))

/* Descent 2 robot archetype flags (d64_rob_def_t.d2_flags). */
enum {
    D64_ROB_D2_COMPANION = 1u << 0,
    D64_ROB_D2_THIEF     = 1u << 1,
    D64_ROB_D2_KAMIKAZE  = 1u << 2,
    D64_ROB_D2_EDRAIN    = 1u << 3
};

/* Entity spawn types & flags (d64_entity_spawn_t). */
enum {
    D64_ENT_ROBOT             = 2u,
    D64_ENT_HOSTAGE           = 3u,
    D64_ENT_POWERUP           = 7u,
    D64_ENT_REACTOR           = 9u,
    D64_ENT_FLAG_BOSS         = 1u << 0,
    D64_ENT_FLAG_STILL        = 1u << 1,
    D64_ENT_FLAG_HAS_CONTAINS = 1u << 2
};

#define D64_MAX_PANELS     192u
#define D64_MAX_TRIGGERS   64u
#define D64_MAX_TRIG_LINKS 10u

/* Authentic D1 & D2 trigger actions (d64_trig_spawn_t.action). */
enum {
    D64_TACT_OPEN_DOOR     = 0u,
    D64_TACT_CLOSE_DOOR    = 1u,
    D64_TACT_MATCEN        = 2u,
    D64_TACT_EXIT          = 3u,
    D64_TACT_SECRET_EXIT   = 4u,
    D64_TACT_ILLUSION_OFF  = 5u,
    D64_TACT_ILLUSION_ON   = 6u,
    D64_TACT_UNLOCK_DOOR   = 7u,
    D64_TACT_LOCK_DOOR     = 8u,
    D64_TACT_OPEN_WALL     = 9u,
    D64_TACT_CLOSE_WALL    = 10u,
    D64_TACT_ILLUSORY_WALL = 11u,
    D64_TACT_LIGHT_OFF     = 12u,
    D64_TACT_LIGHT_ON      = 13u
};

/* Cooked trigger behavior flags (d64_trig_spawn_t.flags). */
enum {
    D64_TFLAG_NO_MESSAGE = 1u << 0,
    D64_TFLAG_ONE_SHOT   = 1u << 1,
    D64_TFLAG_SHOOTABLE  = 1u << 2
};

/* Trigger kinds on door/wall records. */
enum {
    D64_TRIG_NONE         = 0u,
    D64_TRIG_EXIT         = 1u,
    D64_TRIG_OPEN_DOORS   = 2u,
    D64_TRIG_MATCEN       = 3u,
    D64_TRIG_SECRET_EXIT  = 4u,
    D64_TRIG_CLOSE_DOOR   = 5u, /* D2 trigger_action 1, 8, 10 */
    D64_TRIG_UNLOCK_OPEN  = 6u, /* D2 trigger_action 7, 9, 11 */
    D64_TRIG_LIGHT_TOGGLE = 7u  /* D2 trigger_action 12, 13 */
};

/* Briefing page category (d64_brf_page_t.category). */
enum {
    D64_BRF_CAT_INTRO   = 0u,
    D64_BRF_CAT_LVL_MIN = 1u,
    D64_BRF_CAT_LVL_MAX = 32u,
    D64_BRF_CAT_CREDITS = 254u,
    D64_BRF_CAT_ENDING  = 255u
};

/* Pack manifest (D64_FID_MANIFEST, 64 bytes). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t level_count;
    uint32_t ui_count;
    uint32_t sfx_count;
    uint32_t flags;               /* bit 0: D1, bit 1: D2, bit 2: MIDI */
    uint32_t reactor_mesh_base;   /* D2: first appended reactor DMSH slot (0 = none) */
    uint8_t  reactor_meshes[8];   /* D2: DMSH slot for reactor 0..7 (0 = D64_MESH_REACTOR) */
    uint8_t  main_level_count;    /* main campaign levels [0 .. main_level_count-1] */
    uint8_t  secret_count;        /* secret levels [main_level_count .. level_count-1] */
    uint8_t  secret_entry_lvl[6]; /* 0-based main level containing secret exit (0xFF = unused) */
    uint32_t pad[5];
} d64_manifest_hdr_t;

extern char d64_chk_manifest_hdr_size[(sizeof(d64_manifest_hdr_t) == 64u) ? 1 : -1];

/* Precomputed planet-surface exterior exit metadata (152 bytes, big-endian on cart). */
typedef struct {
    uint16_t valid;                /* 1 if exterior terrain & metadata are cooked */
    uint16_t exit_seg;             /* tunnel exit segment (child == -2) */
    uint8_t  exit_side;            /* side index 0..5 facing exterior */
    uint8_t  pad0[3];
    int32_t  exit_point[3];        /* Q16.16: center of exit_seg */
    int32_t  exit_side_point[3];   /* Q16.16: center of exterior side */
    int32_t  exit_ground_point[3]; /* Q16.16: exit_point - 20 * exit_orient.u */
    int32_t  exit_orient[9];       /* Q16.16: right, up, fwd (outward from mine) */
    int32_t  surface_orient[9];    /* Q16.16: right, up, fwd (terrain local -> world) */
    int32_t  sat_dir[3];           /* Q16.16: world unit vector toward Earth / Sun */
    int32_t  station_dir[3];       /* Q16.16: world unit vector toward escape destination */
    uint16_t sat_size;             /* sky billboard world radius at distance 1024 */
    uint16_t terrain_mat;          /* DTEX material ID for planet surface (moon01..03.bbm) */
    uint16_t sat_mat;              /* DTEX material ID for sky billboard (earth/sun.bbm) */
    uint16_t terr_part_first;      /* first RSP part in DLVL parts[] for 16x16 terrain */
    uint16_t terr_part_count;      /* RSP part count for terrain (16) */
    uint16_t pad1;
} d64_exit_exterior_t;

/* Cooked Level Header (DLVL, big-endian on cart / native after load on LE host). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t level_index;
    uint16_t nsegs;
    uint16_t nbatches;
    uint16_t nparts;
    uint32_t nverts;
    uint32_t nindices;
    uint16_t nportals;
    uint16_t ncoll_tris;
    uint16_t nrobots;
    uint16_t nitems;
    uint16_t ndoors;
    uint16_t nmaterials;
    uint16_t spawn_seg;
    uint16_t flags;
    int32_t  spawn_pos[3];    /* Q16.16 */
    int32_t  spawn_orient[9]; /* Q16.16 right, up, fwd */
    int16_t  aabb_min[3];
    int16_t  aabb_max[3];
    uint32_t off_segs;        /* byte offsets from start of DLVL */
    uint32_t off_batches;
    uint32_t off_parts;
    uint32_t off_verts;
    uint32_t off_indices;
    uint32_t off_portals;
    uint32_t off_coll;
    uint32_t off_robots;
    uint32_t off_items;
    uint32_t off_doors;
    uint32_t total_bytes;
    uint16_t nmatcens;
    uint16_t npanels;
    uint32_t off_matcens;
    uint32_t off_panels;
    uint16_t ntriggers;
    uint16_t pad_trig;
    uint32_t off_triggers;
    uint32_t pad_hdr;
    d64_exit_exterior_t exit_ext;
} d64_lvl_hdr_t;

/* Precomputed segment record (48 bytes). */
typedef struct {
    int16_t  sphere_center[3];
    uint16_t sphere_radius;
    int16_t  aabb_min[3];
    int16_t  aabb_max[3];
    uint16_t children[6];     /* 0xFFFF = solid/none */
    uint16_t batch_first;
    uint16_t batch_count;
    uint16_t portal_first;
    uint16_t portal_count;
    uint16_t coll_first;
    uint16_t coll_count;
    int16_t  static_light;
    uint16_t flags;
} d64_seg_t;

/* Material-grouped batch inside a segment (8 bytes). */
typedef struct {
    uint16_t material_id;
    uint16_t part_first;
    uint16_t part_count;
    uint16_t flags;
} d64_seg_batch_t;

/* Precomputed portal quad & plane (40 bytes). */
typedef struct {
    uint16_t neighbor_seg;
    uint8_t  side;
    uint8_t  door_idx;        /* 0xFF = open, else index in doors[] */
    int16_t  plane_n[3];      /* Q2.14 inward normal */
    int16_t  pad0;
    int32_t  plane_d;         /* dot(n_q14, p_int) */
    int16_t  verts[4][3];     /* 4 world-space portal corners */
} d64_portal_t;

/* Precomputed solid-wall collision triangle (32 bytes). */
typedef struct {
    int16_t v0[3];
    int16_t v1[3];
    int16_t v2[3];
    int16_t n[3];             /* Q2.14 inward unit normal */
    int32_t d;                /* dot(n_q14, v0) */
    int16_t radius_pad;
    uint16_t side_flags;
} d64_coll_tri_t;

/* Precomputed entity placement (32 bytes). */
typedef struct {
    uint8_t  type;
    uint8_t  id;
    uint16_t segnum;
    int32_t  pos[3];          /* Q16.16 */
    int16_t  fwd[3];          /* Q2.14 */
    int16_t  up[3];           /* Q2.14 */
    uint8_t  flags;
    uint8_t  contains_type;
    uint8_t  contains_id;
    uint8_t  contains_count;
} d64_entity_spawn_t;

extern char d64_chk_entity_spawn_size[(sizeof(d64_entity_spawn_t) == 32u) ? 1 : -1];

/* Precomputed door / wall / trigger placement (72 bytes). */
typedef struct {
    uint16_t seg0;
    uint16_t seg1;
    uint8_t  side0;
    uint8_t  side1;
    uint8_t  wall_type;    /* D64_WALL_* */
    uint8_t  key_flags;    /* D64_KEY_* | D64_DOOR_FLAG_* */
    int16_t  center[3];
    int16_t  half_extents[3];
    uint16_t material_id;
    uint8_t  trig_kind;    /* D64_TRIG_* */
    uint8_t  initial_open; /* 1 if passable at level start */
    int16_t  hp;           /* blastable wall HP */
    uint16_t trig_mask;    /* trigger group bit(s) emitted when activated */
    uint16_t unlock_mask;  /* trigger group bit(s) that open this door */
    uint16_t part_idx;     /* 0xFFFF = none, else DLVL parts[] index for textured quad */
    int16_t  verts[4][3];  /* 4 world-space portal corners */
    int16_t  uv[4][2];     /* 4 RSP texture coordinates (1024 = 1 repeat) */
    uint16_t anim_mats[D64_DOOR_MAX_FRAMES]; /* WallAnims DTEX material IDs (0=closed .. anim_count-1=open) */
    uint8_t  anim_count;   /* 1..D64_DOOR_MAX_FRAMES */
    uint8_t  d2_flags;     /* D64_DOOR_FLAG_FORCEFIELD | D64_DOOR_FLAG_CLOAKED | D64_DOOR_FLAG_HIDDEN */
} d64_door_spawn_t;

/* Cooked robot materialization center record (12 bytes). */
typedef struct {
    uint32_t robot_flags;
    uint32_t robot_flags_hi;
    uint16_t segnum;
    uint16_t pad;
} d64_matcen_spawn_t;

/* Destructible wall display / monitor / light panel (16 bytes). */
typedef struct d64_panel_s {
    uint16_t seg;
    uint16_t batch_idx;
    uint16_t dest_mat;
    uint8_t  side;
    uint8_t  flags;        /* D64_PANEL_FLAG_LIGHT etc. */
    int16_t  center[3];
    int16_t  pad2;
} d64_panel_t;

/* Cooked per-face trigger record (40 bytes, big-endian on cart). */
typedef struct d64_trig_spawn_s {
    uint16_t src_seg;
    uint8_t  src_side;
    uint8_t  action;
    uint8_t  flags;
    uint8_t  nlinks;
    uint16_t src_door_idx;
    uint16_t src_panel_idx;
    uint16_t dest_mat;
    int16_t  src_center[3];
    uint16_t targets[D64_MAX_TRIG_LINKS];
    uint16_t pad;
} d64_trig_spawn_t;

extern char d64_chk_trig_spawn_size[(sizeof(d64_trig_spawn_t) == 40u) ? 1 : -1];

/* Cooked Texture Bank (DTEX, 16-byte aligned).
 * Stores N materials, each 64x64 CI4 (2048 B texels + 32 B RGBA5551 TLUT = 2080 B)
 * or 32x32 CI8 (1024 B + 512 B TLUT). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t count;
    uint16_t pad;
    uint32_t total_bytes;
} d64_tex_hdr_t;

typedef struct {
    uint32_t texel_off;
    uint32_t tlut_off;
    uint16_t width;
    uint16_t height;
    uint8_t  format;     /* D64_GPU_CI4 or D64_GPU_CI8 */
    uint8_t  flags;      /* D64_GPU_CUTOUT etc. */
    uint16_t avg_color;
    uint8_t  anim_count; /* 1 = static, 4 = ECLIP animated frames [mid..mid+anim_count-1] */
    uint8_t  anim_ticks; /* ticks per frame @ 30 Hz */
    int8_t   slide_u;    /* D2 UV scroll velocity U (RSP texels/tick) */
    int8_t   slide_v;    /* D2 UV scroll velocity V (RSP texels/tick) */
} d64_tex_entry_t;

/* Cooked Entity Mesh Bank (DMSH v2: textured multi-part POFs + submodel tags + optional rigs). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t count;
    uint16_t nparts;
    uint32_t off_entries;
    uint32_t off_parts;
    uint32_t off_part_meta;
    uint32_t off_verts;
    uint32_t off_indices;
    uint32_t total_bytes;
    uint16_t nrigs;
    uint16_t pad_rig;
    uint32_t off_rigs;
} d64_mesh_hdr_t;

typedef struct {
    uint8_t parent[10];
    uint8_t pad[2];
    int16_t offset[10][3]; /* Q13.3 local units relative to parent submodel */
} d64_mesh_rig_t;

extern char d64_chk_mesh_rig_size[(sizeof(d64_mesh_rig_t) == 72u) ? 1 : -1];

typedef struct {
    uint16_t tex_id;   /* 0xffff = D64_GPU_FLAT, else index into DOBJ */
    uint8_t  submodel; /* POF submodel index 0..9 */
    uint8_t  flags;
} d64_mesh_part_meta_t;

typedef struct {
    uint16_t part_first;
    uint16_t part_count;
    uint16_t flat_color;
    int8_t   shift;       /* vertex fractional bits right-shift (3 = Q13.3 for POF, 0 = integer) */
    uint8_t  flags;
    uint8_t  n_submodels; /* 1..10 POF submodels */
    uint8_t  rig_idx;     /* 0xFF = static, else index into DMSH rigs[] */
    uint8_t  pad[2];
} d64_mesh_entry_t;

/* Cooked Multi-Frame Billboard Sprite Bank (DSPR v2, 16-byte aligned).
 * Stores D64_SPR_COUNT logical slots pointing into N 32x32 CI4 frames (544 B each). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t count;   /* D64_SPR_COUNT (37) logical slots */
    uint16_t nframes; /* total cooked frames */
    uint32_t total_bytes;
} d64_spr_hdr_t;

typedef struct {
    uint16_t frame_first;
    uint8_t  frame_count;
    uint8_t  frame_ticks; /* ticks per frame @ 30 Hz */
    uint16_t avg_color;
    uint16_t pad;
} d64_spr_slot_t;

typedef struct {
    uint32_t texel_off;
    uint32_t tlut_off;
    uint16_t width;
    uint16_t height;
    uint8_t  format;  /* D64_GPU_CI4 */
    uint8_t  flags;   /* D64_GPU_CUTOUT | D64_GPU_CLAMP_S | D64_GPU_CLAMP_T */
    uint16_t avg_color;
} d64_spr_entry_t;

/* Cooked Robot Archetype Table (DROB v3: stats + articulated joint poses, 16-byte aligned). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t count;
    uint16_t pad;
    uint32_t total_bytes;
    uint16_t njoints;
    uint16_t pad_j;
    uint32_t off_joints;
} d64_rob_hdr_t;

typedef struct {
    uint8_t sm;
    uint8_t pad;
    int16_t p;
    int16_t b;
    int16_t h;
} d64_rob_joint_t;

extern char d64_chk_rob_joint_size[(sizeof(d64_rob_joint_t) == 8u) ? 1 : -1];

typedef struct {
    uint16_t hp;
    uint16_t score;
    uint8_t  mesh_id;
    uint8_t  radius;
    uint8_t  weapon_type;
    uint8_t  n_guns;
    uint8_t  cloak_type;
    uint8_t  attack_type;
    uint8_t  boss_flag;
    uint8_t  mass;
    uint8_t  contains_type;
    uint8_t  contains_id;
    uint8_t  contains_count;
    uint8_t  contains_prob;
    int16_t  fov_q14[5];
    uint16_t fire_wait_ticks[5];
    int16_t  gun_pts[2][3];
    uint8_t  max_speed[5];
    uint8_t  circle_dist[5];
    uint8_t  rapidfire[5];
    uint8_t  evade[5];
    uint8_t  weapon_type2; /* 0xff = none, else D2 secondary robot weapon */
    uint8_t  d2_flags;     /* D64_ROB_D2_* */
    uint8_t  energy_blobs; /* low nibble: D2 energy_blobs, high nibble: D2 smart_blobs */
    uint8_t  badass;       /* D2 death explosion radius/damage scale (0 = none) */
    uint16_t anim_off[5];  /* starting index into DROB joints[] for AS_REST..AS_FLINCH */
    uint8_t  anim_cnt[5];  /* joint count for each state 0..4 */
    uint8_t  pad_anim;
} d64_rob_def_t;

/* Cooked Weapon Definition Table (DWPN, 16-byte aligned, 32 B per entry). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t count;
    uint16_t pad;
    uint32_t total_bytes;
} d64_wpn_hdr_t;

typedef struct {
    uint8_t  render_type;
    uint8_t  model_id;
    uint8_t  homing;
    uint8_t  fire_count;
    uint8_t  ammo_usage;
    uint8_t  splash_radius;
    uint8_t  energy_q4;
    uint8_t  pad;
    uint16_t fire_wait_ticks;
    uint16_t lifetime_ticks;
    uint16_t damage[5];
    uint16_t speed[5];
} d64_wpn_def_t;

/* Cooked UI Backdrop (DUI8): 320x200 CI8 + 512B RGBA5551 TLUT. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t width;
    uint16_t height;
    uint32_t tlut_off;
    uint32_t pixel_off;
    uint32_t total_bytes;
    uint32_t pad[3];
} d64_ui_hdr_t;

/* Cooked Briefing (DBRF): pre-parsed & pre-wrapped pages (zero runtime strstr!). */
#define D64_BRF_MAX_PAGES 64u
#define D64_BRF_MAX_LINES 16u
#define D64_BRF_LINE_CHARS 52u

typedef struct {
    uint8_t  screen_id;   /* 1..43 */
    uint8_t  ui_backdrop; /* D64_UI_* */
    uint8_t  box_x;
    uint8_t  box_y;
    uint8_t  line_count;
    uint8_t  colors[D64_BRF_MAX_LINES]; /* 0=green, 1=white, 2=yellow */
    uint8_t  category;    /* D64_BRF_CAT_* */
    int8_t   robot_id;    /* -1 = none, 0..23 = $R<id> robot preview */
    uint8_t  pad0;
    char     lines[D64_BRF_MAX_LINES][D64_BRF_LINE_CHARS];
} d64_brf_page_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t page_count;
    uint32_t total_bytes;
} d64_brf_hdr_t;

/* Cooked SFX Bank (DSFX): 11025 Hz mono signed 8-bit PCM or 4-bit IMA-ADPCM. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t total_bytes;
} d64_sfx_hdr_t;

typedef struct {
    uint32_t data_off;
    uint32_t sample_count;
    uint32_t rate_hz;
    uint32_t flags; /* 0 = s8 PCM, D64_SFX_FLAG_ADPCM = 4-bit IMA-ADPCM */
} d64_sfx_entry_t;

#endif
