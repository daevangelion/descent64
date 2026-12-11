/* SPDX-License-Identifier: MIT */
/*
 * d64_formats.h — Clean-room offline parsers for Descent 1/2 asset archives.
 *
 * Implements the binary format specifications in:
 *   - docs/formats/hog-pig-txb.md        (HOG, PIG, VGA6 palette, ZSoft PCX8, IMA ADPCM)
 *   - docs/formats/rdl-rl2.md            (RDL v1 / RL2 v2..8 compiled mine, game data, synth)
 *   - docs/formats/pof-sprites-tables.md (D1 PIG game tables, Vclip, Robot/Powerup, POF)
 *   - docs/formats/shareware-d1.md       (Shareware D1 desc14sw bitmaps.bin & PSPO POFs)
 *   - docs/formats/d2-ham-pig-snd.md     (D2 HAM! v3, PPIG v2 planet PIGs, DSND v1 audio)
 */
#ifndef D64_FORMATS_H
#define D64_FORMATS_H

#include <stddef.h>
#include <stdint.h>

/* --- PIG bitmap & sound constants --- */
#define D64_PIG_BM_TRANSPARENT       0x01u
#define D64_PIG_BM_SUPER_TRANSPARENT 0x02u
#define D64_PIG_BM_RLE               0x08u
#define D64_PIG_BM_RLE_BIG           0x20u
#define D64_PIG_SFX_RATE             11025u

typedef struct {
    char     name[9];
    uint8_t  dflags;
    uint16_t width;
    uint16_t height;
    uint8_t  flags;
    uint8_t  avg_color;
    int32_t  rel_off;
} d64_pig_bm_hdr_t;

typedef struct {
    char     name[9];
    uint32_t length;      /* uncompressed sample count */
    uint32_t data_length; /* stored payload bytes */
    uint32_t offset;      /* relative to payload_base */
} d64_pig_snd_hdr_t;

typedef struct {
    char     name[14];
    size_t   offset;
    uint32_t size;
} d64_hog_entry_t;

typedef struct {
    const uint8_t   *file_data;
    size_t           file_len;
    int              owns_buf;
    uint32_t         nentries;
    d64_hog_entry_t *entries;
} d64_hog_t;

typedef struct {
    const uint8_t     *file_data;
    size_t             file_len;
    int                owns_buf;
    int                is_d2_ppig; /* 1 for D2 "PPIG" v2 planet PIG */
    size_t             data_off;
    size_t             payload_base;
    uint32_t           ntex;      /* 0 for shareware PIG / raw PPIG until attached, >0 for registered */
    uint16_t          *textures;  /* 1-based bitmap IDs (length = ntex) */
    uint32_t           nbitmaps;
    d64_pig_bm_hdr_t  *bitmaps;
    uint32_t           nsounds;
    d64_pig_snd_hdr_t *sounds;
} d64_pig_t;

/* --- Descent 2 DSND v1 sound archive (DESCENT2.S11 / DESCENT2.S22) --- */
typedef struct {
    const uint8_t     *file_data;
    size_t             file_len;
    int                owns_buf;
    size_t             payload_base;
    uint32_t           nsounds;
    d64_pig_snd_hdr_t *sounds;
} d64_snd_t;

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t  flags;
    uint8_t  avg_color;
    uint8_t *pixels; /* CI8 width * height, owned by caller (free via d64_pig_bitmap_free) */
} d64_pig_bitmap_t;

/* --- Unified D1 PIG / D2 HAM! game-table capacities (docs/formats/d2-ham-pig-snd.md) --- */
#define D64_MAX_TMAPS          1200u
#define D64_MAX_VCLIPS         128u
#define D64_MAX_ECLIPS         128u
#define D64_MAX_WCLIPS         64u
#define D64_MAX_WCLIP_FRAMES   50u
#define D64_MAX_ROBOT_TYPES    72u
#define D64_MAX_WEAPON_TYPES   72u
#define D64_MAX_POWERUP_TYPES  64u
#define D64_MAX_POF_MODELS     200u
#define D64_MAX_OBJ_BITMAPS    600u
#define D64_MAX_REACTORS       8u
#define D64_MAX_SOUNDS         256u
#define D64_MAX_ROBOT_JOINTS   2048u

#define D64_PIG_MAX_VCLIPS     D64_MAX_VCLIPS
#define D64_PIG_MAX_EFFECTS    D64_MAX_ECLIPS
#define D64_PIG_MAX_WALL_ANIMS D64_MAX_WCLIPS
#define D64_PIG_MAX_ROBOTS     D64_MAX_ROBOT_TYPES
#define D64_PIG_MAX_WEAPONS    D64_MAX_WEAPON_TYPES
#define D64_PIG_MAX_POWERUPS   D64_MAX_POWERUP_TYPES
#define D64_PIG_MAX_POFS       D64_MAX_POF_MODELS
#define D64_PIG_MAX_OBJBMS     D64_MAX_OBJ_BITMAPS

#define D64_PIG_WCF_TMAP1      0x04
#define D64_PIG_WCF_HIDDEN     0x08

typedef struct {
    int32_t  play_time;
    int32_t  num_frames;
    uint16_t frames[30]; /* 1-based PIG bitmap indices */
} d64_pig_vclip_t;

typedef struct {
    int32_t  play_time;
    int32_t  num_frames;
    uint16_t frames[30]; /* 1-based PIG bitmap indices */
    int16_t  changing_wall_texture;
    int16_t  changing_object_texture;
    uint32_t flags;
    int32_t  crit_clip;
    int32_t  dest_bm_num;
    int32_t  dest_vclip;
    int32_t  dest_eclip;
    int32_t  dest_size;
} d64_pig_effect_t;

typedef struct {
    int32_t play_time;
    int16_t num_frames;
    int16_t frames[D64_MAX_WCLIP_FRAMES]; /* logical tmap indices into Textures[] (20 D1, 50 D2) */
    int16_t flags;                        /* bit 2 = 0x04 = WCF_TMAP1 */
} d64_pig_wall_anim_t;

typedef struct {
    int16_t n_joints;
    int16_t offset;
} d64_pig_jointlist_t;

typedef struct {
    int16_t jointnum;
    int16_t p;
    int16_t b;
    int16_t h;
} d64_pig_jointpos_t;

typedef struct {
    int32_t model_num;
    int32_t n_guns;
    int32_t gun_points[2][3];
    int8_t  weapon_type;
    int8_t  weapon_type2;
    int8_t  contains_id;
    int8_t  contains_count;
    int8_t  contains_prob;
    int8_t  contains_type;
    int32_t score_value;
    int32_t lighting;
    int32_t strength;
    int32_t mass;
    int32_t drag;
    int32_t fov[5];
    int32_t firing_wait[5];
    int32_t max_speed[5];
    int32_t circle_dist[5];
    int8_t  rapidfire[5];
    int8_t  evade[5];
    uint8_t cloak_type;
    uint8_t attack_type;
    uint8_t boss_flag;
    uint8_t kamikaze;
    uint8_t energy_drain;
    uint8_t companion;
    uint8_t smart_blobs;
    uint8_t energy_blobs;
    uint8_t thief;
    uint8_t badass;
    d64_pig_jointlist_t anim_states[9][5];
} d64_pig_robot_t;

typedef struct {
    uint8_t  render_type;
    int16_t  model_num;
    uint8_t  fire_count;
    uint8_t  ammo_usage;
    uint8_t  homing_flag;
    uint16_t bitmap;
    int32_t  energy_usage;
    int32_t  fire_wait;
    int32_t  strength[5];
    int32_t  speed[5];
    int32_t  lifetime;
    int32_t  damage_radius;
} d64_pig_weapon_t;

typedef struct {
    int32_t vclip_num;
    int32_t hit_sound;
    int32_t size;
    int32_t light;
} d64_pig_powerup_t;

typedef struct {
    int32_t        n_submodels;
    int32_t        model_data_size;
    size_t         data_off; /* absolute byte offset inside pig/ham buffer */
    const uint8_t *blob_ptr; /* direct pointer to POF bytecode */
    int32_t        submodel_ptrs[10];
    int32_t        submodel_offsets[10][3];
    uint8_t        submodel_parents[10];
    int32_t        rad;
    uint8_t        n_textures;
    uint16_t       first_texture;
    uint8_t        simpler_model;
} d64_pig_pof_t;

typedef struct {
    uint32_t            ntmaps;
    uint16_t            tmap_bm[D64_MAX_TMAPS];
    uint8_t             tmap_flags[D64_MAX_TMAPS];
    uint8_t             tmap_lit[D64_MAX_TMAPS];
    int16_t             tmap_eclip[D64_MAX_TMAPS];
    int16_t             tmap_destroyed[D64_MAX_TMAPS];
    int16_t             tmap_slide_u[D64_MAX_TMAPS];
    int16_t             tmap_slide_v[D64_MAX_TMAPS];
    uint32_t            nsounds;
    uint8_t             sounds[D64_MAX_SOUNDS];
    uint8_t             alt_sounds[D64_MAX_SOUNDS];
    uint32_t            nvclips;
    d64_pig_vclip_t     vclips[D64_MAX_VCLIPS];
    uint32_t            neffects;
    d64_pig_effect_t    effects[D64_MAX_ECLIPS];
    uint32_t            nwall_anims;
    d64_pig_wall_anim_t wall_anims[D64_MAX_WCLIPS];
    uint32_t            nrobots;
    d64_pig_robot_t     robots[D64_MAX_ROBOT_TYPES];
    uint32_t            njoints;
    d64_pig_jointpos_t  joints[D64_MAX_ROBOT_JOINTS];
    uint32_t            nweapons;
    d64_pig_weapon_t    weapons[D64_MAX_WEAPON_TYPES];
    int32_t             weapon_model_inner[D64_MAX_WEAPON_TYPES];
    uint32_t            npowerups;
    d64_pig_powerup_t   powerups[D64_MAX_POWERUP_TYPES];
    uint32_t            npofs;
    d64_pig_pof_t       pofs[D64_MAX_POF_MODELS];
    uint32_t            nobj_bitmaps;
    uint16_t            obj_bitmaps[D64_MAX_OBJ_BITMAPS];
    uint16_t            obj_bitmap_ptrs[D64_MAX_OBJ_BITMAPS];
    int32_t             player_ship_model;
    int32_t             reactor_modelnum;
    uint32_t            nreactors;
    int32_t             reactor_models[D64_MAX_REACTORS];
    int32_t             marker_modelnum;
    int32_t             exit_modelnum;
    int32_t             destroyed_exit_modelnum;
} d64_pig_tables_t;

/* Parses embedded D1 v1.4a game tables (Vclip, Robot_info, Powerup_info, POF headers).
 * Returns 0 on success, -1 if PIG has no registered game-table block. */
int d64_pig_parse_tables(const d64_pig_t *pig, d64_pig_tables_t *out);

/* Parses Shareware D1 (desc14sw) bitmaps.bin + standalone PSPO .pof files from HOG,
 * populating pig->textures/ntex and out tables. Returns 0 on success. */
int d64_pig_parse_shareware_tables(const d64_hog_t *hog, d64_pig_t *pig, d64_pig_tables_t *out);

/* Parses Descent 2 HAM! v3 (DESCENT2.HAM) tables and POF bytecode pointers.
 * Note: out->pofs[i].blob_ptr points into ham_data; caller must keep ham_data alive. */
int d64_ham_parse(const uint8_t *ham_data, size_t ham_len, d64_pig_tables_t *out);

/* Copies HAM! wall texture index table into a D2 PPIG so d64_pig_decode_tmap works seamlessly. */
int d64_pig_attach_ham_textures(d64_pig_t *pig, const d64_pig_tables_t *tbl);

/* --- RDL v1 compiled mine structures --- */
#define D64_RDL_MAX_VERTS    4096u
#define D64_RDL_MAX_SEGS     1024u
#define D64_RDL_WALL_NONE    0xffu
#define D64_RDL_CHILD_NONE   0xffffu
#define D64_RDL_CHILD_EXIT   0xfffeu
#define D64_RDL_F2I(v)       ((v) >> 16)

typedef struct {
    int32_t x;
    int32_t y;
    int32_t z;
} d64_rdl_vert_t;

typedef struct {
    int16_t  u;
    int16_t  v;
    uint16_t light;
} d64_rdl_uvl_t;

typedef struct {
    uint8_t       wall_num; /* 0xff = none */
    uint8_t       has_tex;
    uint16_t      tmap1;
    uint16_t      tmap2;    /* low 14 bits = overlay slot, top 2 bits = 90 deg CW rot */
    d64_rdl_uvl_t uvls[4];
} d64_rdl_side_t;

typedef struct {
    uint16_t       children[6];
    uint16_t       verts[8];
    uint8_t        special;
    uint8_t        matcen;
    int16_t        value;
    int16_t        static_light;
    d64_rdl_side_t sides[6];
} d64_rdl_seg_t;

typedef struct {
    int32_t        version;
    char           palette_name[32];
    int32_t        reactor_countdown;
    int32_t        reactor_strength;
    uint16_t       nverts;
    uint16_t       nsegs;
    d64_rdl_vert_t verts[D64_RDL_MAX_VERTS];
    d64_rdl_seg_t  segs[D64_RDL_MAX_SEGS];
} d64_rdl_mine_t;

/* --- RDL game-data structures --- */
#define D64_RDL_MAX_OBJECTS  350u
#define D64_RDL_MAX_WALLS    255u
#define D64_RDL_MAX_TRIGGERS 255u
#define D64_RDL_MAX_LINKS    10u
#define D64_RDL_MAX_MATCENS  20u

/* Object types */
#define D64_RDL_OBJ_ROBOT    2u
#define D64_RDL_OBJ_HOSTAGE  3u
#define D64_RDL_OBJ_PLAYER   4u
#define D64_RDL_OBJ_POWERUP  7u
#define D64_RDL_OBJ_CNTRLCEN 9u

/* Wall flags & key bits */
#define D64_RDL_WFLAG_BLASTED     0x01u
#define D64_RDL_WFLAG_DOOR_OPENED 0x02u
#define D64_RDL_WFLAG_DOOR_LOCKED 0x08u
#define D64_RDL_WFLAG_DOOR_AUTO   0x10u

#define D64_RDL_WKEY_NONE 0x01u
#define D64_RDL_WKEY_BLUE 0x02u
#define D64_RDL_WKEY_RED  0x04u
#define D64_RDL_WKEY_GOLD 0x08u

/* Trigger flags */
#define D64_RDL_TFLAG_CONTROL_DOORS 0x0001u
#define D64_RDL_TFLAG_ONE_SHOT      0x0002u
#define D64_RDL_TFLAG_EXIT          0x0008u
#define D64_RDL_TFLAG_ILLUSION_ON   0x0020u
#define D64_RDL_TFLAG_MATCEN        0x0040u
#define D64_RDL_TFLAG_ILLUSION_OFF  0x0080u
#define D64_RDL_TFLAG_SECRET_EXIT   0x0100u
#define D64_RDL_TFLAG_CLOSE_DOOR    0x0200u
#define D64_RDL_TFLAG_UNLOCK_OPEN   0x0400u
#define D64_RDL_TFLAG_LIGHT_TOGGLE  0x0800u

typedef struct {
    uint8_t  type;
    uint8_t  id;
    uint8_t  control_type;
    uint8_t  movement_type;
    uint8_t  render_type;
    uint8_t  flags;
    uint16_t segnum;
    int32_t  pos[3];
    int32_t  orient[9];
    uint8_t  contains_type;
    uint8_t  contains_id;
    uint8_t  contains_count;
    uint8_t  ai_behavior;
} d64_rdl_object_t;

typedef struct {
    int32_t segnum;
    int32_t sidenum;
    int32_t hps;
    int32_t linked_wall;
    uint8_t type;
    uint8_t flags;
    uint8_t state;
    uint8_t trigger; /* 0xff = none */
    uint8_t clip_num;
    uint8_t keys;
} d64_rdl_wall_t;

typedef struct {
    uint8_t  type;        /* D2 raw trigger action 0..13 (gver >= 31); D1 type byte (gver <= 30) */
    uint8_t  behav_flags; /* D2 p[1]: NO_MESSAGE=1, ONE_SHOT=2, DISABLED=4; D1: ONE_SHOT from 0x0002 */
    uint8_t  is_d2;       /* 1 if parsed from gver >= 31 (52 B), 0 if gver <= 30 (54 B) */
    uint16_t flags;
    uint16_t num_links;
    int16_t  seg[D64_RDL_MAX_LINKS];
    int16_t  side[D64_RDL_MAX_LINKS];
} d64_rdl_trigger_t;

typedef struct {
    uint32_t robot_flags;
    uint32_t robot_flags_hi;
    int16_t  segnum;
    int16_t  fuelcen_num;
} d64_rdl_matcen_t;

typedef struct {
    uint16_t          version;
    uint16_t          nobjects;
    uint16_t          nwalls;
    uint16_t          ntriggers;
    uint16_t          nmatcens;
    uint16_t          rctrl_nlinks;
    int16_t           rctrl_seg[D64_RDL_MAX_LINKS];
    int16_t           rctrl_side[D64_RDL_MAX_LINKS];
    d64_rdl_object_t  objects[D64_RDL_MAX_OBJECTS];
    d64_rdl_wall_t    walls[D64_RDL_MAX_WALLS];
    d64_rdl_trigger_t triggers[D64_RDL_MAX_TRIGGERS];
    d64_rdl_matcen_t  matcens[D64_RDL_MAX_MATCENS];
} d64_rdl_game_t;

/* --- HOG archive (in-memory & file) --- */
int            d64_hog_open_mem(const uint8_t *buf, size_t len, d64_hog_t *out);
int            d64_hog_open(const char *hog_path, d64_hog_t *out);
void           d64_hog_close(d64_hog_t *hog);
const uint8_t *d64_hog_find(const d64_hog_t *hog, const char *member_name, size_t *out_size);
int            d64_hog_extract_mem(const d64_hog_t *hog, const char *member_name,
                                   uint8_t **out_data, size_t *out_size);
/* Returns 0 on success (caller must free *out_data), non-zero on failure. */
int            d64_hog_extract(const char *hog_path, const char *member_name,
                               uint8_t **out_data, size_t *out_size);

/* Decodes Descent TXB obfuscated text (dst must hold len + 1 bytes). */
void           d64_txb_decode(const uint8_t *src, size_t len, char *dst);

/* --- VGA6 palette & RGBA5551 TLUT conversion --- */
/* Loads palette.256 (or named .256) 768-byte 6-bit VGA palette from HOG and scales to RGB888. */
int  d64_pal_load_named_mem(const d64_hog_t *hog, const char *pal_name, uint8_t out_rgb[768]);
int  d64_pal_load_vga6_mem(const d64_hog_t *hog, uint8_t out_rgb[768]);
int  d64_pal_load_vga6_hog(const char *hog_path, uint8_t out_rgb[768]);

/* Converts 768-byte RGB888 palette to 512-byte big-endian RGBA5551 TLUT. */
void d64_pal_rgb888_to_tlut5551_be(const uint8_t rgb[768], uint8_t out_tlut[512], int opaque255);

/* --- 8-bit ZSoft PCX decoding --- */
/* Decodes 8-bit RLE PCX image + trailing 768-byte RGB888 palette. Returns 0 on success. */
int d64_pcx8_decode(const uint8_t *src, size_t src_len,
                    uint8_t *out_pixels, size_t out_cap,
                    uint16_t *out_w, uint16_t *out_h,
                    uint8_t out_pal[768]);

/* --- IFF PBM (.bbm) decoding --- */
typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t  masking;
    uint16_t transparent_color;
    uint8_t  pal_rgb[768]; /* 8-bit RGB888 */
    uint8_t *pixels;       /* width * height CI8, caller frees via d64_bbm_free */
} d64_bbm_image_t;

int  d64_bbm_decode(const uint8_t *src, size_t src_len, d64_bbm_image_t *out);
void d64_bbm_free(d64_bbm_image_t *img);

/* --- PIG texture & sound archive --- */
int      d64_pig_open_mem(const uint8_t *buf, size_t len, d64_pig_t *out);
int      d64_pig_open(const char *pig_path, d64_pig_t *out);
void     d64_pig_close(d64_pig_t *pig);
void     d64_pig_bitmap_free(d64_pig_bitmap_t *bm);
uint16_t d64_pig_find_bitmap(const d64_pig_t *pig, const char *name);

/* Decodes bitmap by 0-based header index, logical tmap slot, or case-insensitive name. */
int d64_pig_decode_bitmap(const d64_pig_t *pig, uint32_t bm_idx, d64_pig_bitmap_t *out);
int d64_pig_decode_tmap(const d64_pig_t *pig, uint16_t tmap_idx, d64_pig_bitmap_t *out);
int d64_pig_decode_named(const d64_pig_t *pig, const char *name, d64_pig_bitmap_t *out);

/* Extracts sound by case-insensitive name into unsigned 8-bit 11025 Hz PCM. */
int d64_pig_extract_sfx(const d64_pig_t *pig, const char *name,
                        uint8_t *out_u8, size_t out_cap, size_t *out_len);

/* --- Descent 2 DSND v1 sound archive --- */
int  d64_snd_open_mem(const uint8_t *buf, size_t len, d64_snd_t *out);
int  d64_snd_open(const char *snd_path, d64_snd_t *out);
void d64_snd_close(d64_snd_t *snd);
int  d64_snd_read_pcm(const d64_snd_t *snd, uint32_t snd_idx,
                      uint8_t *out_u8, size_t out_cap, size_t *out_len);

/* --- RDL v1 mine & game-data parsers --- */
int d64_rdl_parse_mine(const uint8_t *buf, size_t len, d64_rdl_mine_t *out);
int d64_rdl_parse_game(const uint8_t *buf, size_t len, d64_rdl_game_t *out);
const d64_rdl_object_t *d64_rdl_game_find_player(const d64_rdl_game_t *game);

/* Generates a deterministic PLVL v1 corridor (nsegs segments along +Z) into buf. */
int d64_rdl_make_synth_corridor_plvl(uint8_t *out_buf, size_t out_cap, size_t *out_len,
                                     int16_t half_width, int16_t spacing, uint16_t nsegs);

#endif /* D64_FORMATS_H */
