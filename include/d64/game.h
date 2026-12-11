/* SPDX-License-Identifier: MIT */
#ifndef D64_GAME_H
#define D64_GAME_H

#include <stdint.h>
#include "d64/fixed.h"
#include "d64/limits.h"
#include "d64/net.h"
#include "d64/res.h"

/* N64 controller button bits (matching libdragon joypad_buttons_t.raw). */
enum {
    D64_BTN_C_RIGHT = 1u << 0,
    D64_BTN_C_LEFT  = 1u << 1,
    D64_BTN_C_DOWN  = 1u << 2,
    D64_BTN_C_UP    = 1u << 3,
    D64_BTN_R       = 1u << 4,
    D64_BTN_L       = 1u << 5,
    D64_BTN_D_RIGHT = 1u << 8,
    D64_BTN_D_LEFT  = 1u << 9,
    D64_BTN_D_DOWN  = 1u << 10,
    D64_BTN_D_UP    = 1u << 11,
    D64_BTN_START   = 1u << 12,
    D64_BTN_Z       = 1u << 13,
    D64_BTN_B       = 1u << 14,
    D64_BTN_A       = 1u << 15
};

/* Primary weapons (Descent 1 + Descent 2). */
enum {
    D64_WP_LASER      = 0u,
    D64_WP_VULCAN     = 1u,
    D64_WP_SPREADFIRE = 2u,
    D64_WP_PLASMA     = 3u,
    D64_WP_FUSION     = 4u,
    D64_WP_GAUSS      = 5u,
    D64_WP_HELIX      = 6u,
    D64_WP_PHOENIX    = 7u,
    D64_WP_OMEGA      = 8u,
    D64_WP_D1_COUNT   = 5u,
    D64_WP_COUNT      = 9u
};

/* Secondary weapons (Descent 1 + Descent 2). */
enum {
    D64_SEC_CONCUSSION  = 0u,
    D64_SEC_HOMING      = 1u,
    D64_SEC_PROX        = 2u,
    D64_SEC_SMART       = 3u,
    D64_SEC_MEGA        = 4u,
    D64_SEC_FLASH       = 5u,
    D64_SEC_GUIDED      = 6u,
    D64_SEC_SMART_MINE  = 7u,
    D64_SEC_MERCURY     = 8u,
    D64_SEC_EARTHSHAKER = 9u,
    D64_SEC_D1_COUNT    = 5u,
    D64_SEC_COUNT       = 10u
};

/* Descent 2 ship system flags (d64_ship_t.d2_flags). */
enum {
    D64_D2_AFTERBURNER  = 1u << 0,
    D64_D2_HEADLIGHT    = 1u << 1,
    D64_D2_CONVERTER    = 1u << 2,
    D64_D2_AMMO_RACK    = 1u << 3,
    D64_D2_HEADLIGHT_ON = 1u << 4
};

/* Shot visual/behavior kinds. */
enum {
    D64_SHOT_LASER        = 0u,
    D64_SHOT_VULCAN       = 1u,
    D64_SHOT_SPREAD       = 2u,
    D64_SHOT_PLASMA       = 3u,
    D64_SHOT_FUSION       = 4u,
    D64_SHOT_CONCUSSION   = 5u,
    D64_SHOT_HOMING       = 6u,
    D64_SHOT_PROX         = 7u,
    D64_SHOT_SMART        = 8u,
    D64_SHOT_MEGA         = 9u,
    D64_SHOT_ROBOT        = 10u,
    D64_SHOT_FLARE        = 11u,
    D64_SHOT_SMART_PLASMA = 12u,
    D64_SHOT_GAUSS        = 13u,
    D64_SHOT_HELIX        = 14u,
    D64_SHOT_PHOENIX      = 15u,
    D64_SHOT_FLASH        = 16u,
    D64_SHOT_GUIDED       = 17u,
    D64_SHOT_SMART_MINE   = 18u,
    D64_SHOT_MERCURY      = 19u,
    D64_SHOT_EARTHSHAKER  = 20u,
    D64_SHOT_SHAKER_SUB   = 21u
};

/* Robot AI states. */
enum {
    D64_AI_STILL  = 0u,
    D64_AI_PURSUE = 1u,
    D64_AI_COMBAT = 2u,
    D64_AI_EVADE  = 3u,
    D64_AI_MELEE  = 4u,
    D64_AI_DEAD   = 5u
};

/* Robot articulated submodel animation states. */
enum {
    D64_AS_REST   = 0u,
    D64_AS_ALERT  = 1u,
    D64_AS_FIRE   = 2u,
    D64_AS_RECOIL = 3u,
    D64_AS_FLINCH = 4u
};

/* Authentic 4-stage Descent 1 exit tunnel & planet surface escape sequence. */
enum {
    D64_EXIT_NONE       = 0u,
    D64_EXIT_FLYTHROUGH = 1u, /* 1st-person autopilot down first 1/3 of exit tunnel */
    D64_EXIT_LOOKBACK   = 2u, /* front-facing letterboxed flyby down remaining 2/3 */
    D64_EXIT_OUTSIDE    = 3u, /* 2.0s planet surface burst-out & giant exit explosion */
    D64_EXIT_STOPPED    = 4u  /* 3.0s steady exterior shot while ship banks into space */
};

/* User music source preference (d64_options_t.music_source). */
enum {
    D64_MUSIC_SRC_AUTO    = 0u, /* Flashcart SD Redbook/WAV if present, else libn64midi GM MIDI */
    D64_MUSIC_SRC_MIDI    = 1u, /* Force libn64midi GM MIDI even when SD tracks exist */
    D64_MUSIC_SRC_SD_MIDI = 2u  /* Flashcart SD pre-rendered MIDI-WAV first, else libn64midi GM MIDI */
};

/* User gameplay options persisted across levels. */
typedef struct {
    uint8_t invert_pitch; /* 0=normal, 1=inverted */
    uint8_t music_on;     /* 1=on, 0=muted */
    uint8_t sfx_on;       /* 1=on, 0=muted */
    uint8_t music_source; /* D64_MUSIC_SRC_AUTO, D64_MUSIC_SRC_MIDI, or D64_MUSIC_SRC_SD_MIDI */
    uint8_t tex_filter;   /* 1=BILINEAR (default), 0=POINT */
    uint8_t vi_filter;    /* 0=OFF, 1=DEDITHER, 2=AA+DEDITHER */
    uint8_t rdp_dither;   /* 0=OFF, 1=BAYER, 2=MAGIC */
    uint8_t rdp_aa;       /* 0=OFF, 1=REDUCED */
    uint8_t fog_on;       /* 0=OFF, 1=ON */
    uint8_t widescreen;   /* 0=4:3, 1=16:9 */
    uint8_t decals_on;    /* 0=OFF, 1=ON (default 1) */
    uint8_t emissive_on;  /* 0=OFF, 1=ON (default 1) */
    uint8_t pip_mode;     /* 0=OFF, 1=MISSILE (default 1), 2=REAR+MSL */
} d64_options_t;

typedef struct {
    uint16_t buttons;
    int8_t   stick_x;
    int8_t   stick_y;
} d64_pad_t;

typedef struct {
    d64_vec3 pos;
    d64_vec3 vel;
    d64_vec3 rotvel;
    d64_mat3 orient;
    uint16_t seg;
    int16_t  shields;
    int16_t  energy;
    uint16_t fire_cd;
    uint16_t sec_cd;
    uint16_t flash_ticks;
    uint16_t respawn_ticks;
    uint16_t invuln_ticks;
    uint16_t cloak_ticks;
    uint16_t kills;
    uint16_t deaths;
    uint16_t shots_fired;
    uint16_t hits_taken;
    uint16_t vulcan_ammo;
    uint16_t prev_buttons;
    uint16_t fusion_charge;
    uint8_t  spread_phase;
    uint8_t  energy_half;
    uint8_t  flare_cd;
    uint8_t  alive;
    uint8_t  lives;
    uint8_t  team;         /* 0=blue/solo, 1=red (team anarchy) */
    uint8_t  keys;         /* D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED */
    uint8_t  weapon;       /* D64_WP_* */
    uint16_t primary_mask; /* owned primary weapon bitmask (bits 0..8) */
    uint8_t  laser_level;  /* 1..6 (5..6 = Super Laser) */
    uint8_t  quad_lasers;  /* 0 or 1 */
    uint8_t  sec_weapon;   /* D64_SEC_* */
    uint8_t  sec_ammo[D64_SEC_COUNT];
    uint8_t  omega_charge;       /* 0..100 */
    uint8_t  helix_phase;        /* 0..9 (36 deg/shot) */
    uint8_t  d2_flags;           /* D64_D2_* */
    uint8_t  afterburner_charge; /* 0..255 */
    uint8_t  ab_active;          /* 1 while afterburner thrusting */
    uint8_t  ab_en_accum;        /* fractional recharge energy counter */
    uint8_t  hl_tick;            /* headlight energy drain tick counter */
    uint8_t  hostages_rescued;
    uint8_t  lava_cd;
    uint8_t  bump_sfx_cd;
    uint8_t  fuel_sfx_cd;
    uint8_t  fusion_sfx_cd;
    uint8_t  missile_toggle;
    uint32_t score;
} d64_ship_t;

typedef struct {
    d64_vec3 pos;
    d64_vec3 vel;
    uint16_t seg;
    uint8_t  active;
    uint8_t  owner;      /* 0..7 = player slot, 0xFF = robot */
    uint8_t  kind;       /* D64_SHOT_* */
    uint8_t  wp_id;      /* authentic D1 Weapon_info index 0..29 */
    uint8_t  splash;     /* splash radius in world units */
    uint8_t  homing;     /* 1 = steers toward target */
    uint8_t  arm_ticks;  /* proximity bomb arming delay */
    uint8_t  stuck;      /* 1 = flare stuck to wall */
    uint8_t  persistent;   /* 1 = pierces through robots (Fusion) */
    uint8_t  last_hit_r;   /* last hit robot index (0xFF = none) */
    uint8_t  bounces_left; /* Phoenix Cannon wall bounces remaining */
    uint8_t  is_matter;    /* 1 = matter/missile weapon (for D2 boss gating) */
    uint8_t  src_rob_type; /* source robot type when owner == SHOT_OWNER_ROBOT (0xFF = none) */
    uint16_t ttl;
    int16_t  damage;
} d64_shot_t;

#define D64_MAX_FX         32u
#define D64_FX_TRANSLUCENT 1u
#define D64_FX_HIDE_VIEW(p) ((uint8_t)(1u << (4u + ((p) & 3u))))
#define D64_MAX_DECALS     32u
#define D64_MAX_MATCENS    8u

typedef struct {
    int16_t  pos[3];    /* world units */
    int8_t   normal[3]; /* Q0.7 unit normal */
    uint8_t  radius;    /* world units (2..6) */
    uint16_t seg;
    uint16_t ttl;       /* ticks remaining (up to 900) */
    uint8_t  active;
    uint8_t  kind;      /* 0 = laser/small burn, 1 = missile/heavy scorch */
} d64_decal_t;

typedef struct {
    d64_vec3 pos;
    d64_vec3 vel;
    d64_vec3 fwd;
    d64_vec3 up;
    uint16_t seg;
    uint8_t  active;
    uint8_t  type;           /* RDL robot ID */
    uint8_t  ent_type;       /* D64_ENT_ROBOT or D64_ENT_REACTOR */
    uint8_t  is_boss;        /* 1 for Level 7 / 27 boss */
    uint8_t  cloak_type;     /* 0=none, 1=cloaked, 2=cloaks between shots */
    uint8_t  attack_type;    /* 0=ranged, 1=melee rush/claw */
    uint8_t  radius;         /* collision radius in world units */
    uint8_t  flash_ticks;    /* visibility flash on hit/fire */
    uint8_t  contains_type;  /* 7=powerup, 2=robot, 0=none */
    uint8_t  contains_id;
    uint8_t  contains_count;
    uint8_t  contains_prob;  /* 0..16 drop probability (prob / 16) */
    uint16_t score_value;
    int16_t  hp;
    int16_t  max_hp;
    uint16_t fire_cd;
    uint16_t anim;
    uint8_t  ai_state;       /* D64_AI_* */
    uint8_t  awareness;      /* 0=NONE, 1=NOISE, 2=SEEN, 3=SHOT */
    uint8_t  burst_left;     /* remaining shots in rapidfire burst */
    uint8_t  burst_cd;       /* ticks until next shot in burst */
    uint8_t  gun_toggle;     /* alternating gun point / reactor barrel */
    int8_t   evade_dir;      /* -1 or +1 lateral strafe direction */
    uint8_t  evade_timer;    /* ticks until strafe direction flips */
    uint8_t  path_cd;        /* ticks until bounded BFS path refresh */
    uint8_t  still_guard;    /* 1 = AIB_STILL stationary guard until hit or reactor destroyed */
    uint8_t  explicit_contains; /* 1 = guaranteed .rdl contains drop count */
    uint16_t aware_decay;    /* ticks without LOS before awareness decays */
    uint16_t last_seen_seg;  /* last known player segment (0xFFFF = none) */
    uint16_t path_seg;       /* immediate BFS waypoint segment (0xFFFF = none) */
    uint16_t boss_hit_accum; /* accumulated boss damage toward teleport */
    uint16_t boss_tp_cd;     /* boss teleport cooldown ticks */
    uint16_t boss_gate_cd;   /* boss helper gating cooldown ticks */
    uint16_t boss_cloak_timer; /* boss cloak/decloak cycle timer */
    uint8_t  d2_flags;       /* D64_ROB_D2_* */
    uint8_t  boss_flag;      /* 0, 1..2 (D1), 21..26 (D2) */
    uint8_t  blind_ticks;    /* Flash missile stun duration */
    uint8_t  thief_flee_ticks; /* Thief-Bot flee timer after steal */
    uint8_t  weapon_toggle;  /* dual-weapon alternating index */
    uint8_t  energy_blobs;   /* D2 boss energy_blobs burst count */
    uint8_t  badass;         /* D2 death explosion radius/damage scale (0 = none) */
    uint8_t  anim_state;     /* D64_AS_* current target pose */
    uint8_t  anim_prev;      /* D64_AS_* previous pose */
    uint8_t  anim_t;         /* 0..255 interpolation fraction */
    uint8_t  anim_hold;      /* ticks remaining to hold current pose */
    uint16_t guide_goal_seg; /* Guide-Bot current BFS target segment */
} d64_robot_t;

typedef struct {
    d64_vec3 pos;
    d64_vec3 vel;
    d64_vec3 rotvel;
    d64_mat3 orient;
    uint16_t seg;
    uint8_t  mesh_id;
    uint8_t  submodel;
    uint8_t  active;
    uint8_t  ttl;
    uint8_t  max_ttl;
    uint8_t  pad;
} d64_debris_t;

typedef struct {
    d64_vec3 pos;
    uint16_t seg;
    uint8_t  active;
    uint8_t  ttl;
    uint8_t  max_ttl;
    uint8_t  size;
    uint8_t  spr_slot; /* D64_SPR_* */
    uint8_t  flags;    /* D64_FX_TRANSLUCENT etc. */
} d64_fx_t;

typedef struct {
    uint32_t robot_flags;
    uint32_t robot_flags_hi;
    uint16_t seg;
    uint16_t timer;
    uint16_t cooldown;
    uint8_t  active;
    uint8_t  remaining;
    uint8_t  robot_type;
    uint8_t  pad[3];
} d64_matcen_t;

typedef struct {
    d64_vec3 pos;
    d64_vec3 vel;
    uint16_t seg;
    uint8_t  active;
    uint8_t  ent_type; /* D64_ENT_POWERUP or D64_ENT_HOSTAGE */
    uint8_t  kind;     /* 0=energy, 1=shield, 2=key, 3=hostage, 4=weapon, 5=missile, 6=special */
    uint8_t  id;       /* original D1 powerup ID */
} d64_item_t;

typedef struct {
    uint16_t seg0;
    uint16_t seg1;
    uint8_t  side0;
    uint8_t  side1;
    uint8_t  wall_type;    /* D64_WALL_* */
    uint8_t  key_flags;    /* D64_KEY_* | D64_DOOR_FLAG_* */
    uint8_t  state;        /* 0=closed, 1=opening, 2=open, 3=closing */
    uint8_t  trig_kind;    /* D64_TRIG_* */
    uint8_t  trig_fired;   /* 1 once one-shot trigger fired */
    uint8_t  open_frac;    /* 0 (closed) .. 30 (fully open) */
    int16_t  hp;           /* blastable wall HP */
    uint16_t close_timer;  /* ticks until auto-close starts (D64_DOOR_FLAG_AUTO) */
    uint16_t trig_mask;
    uint16_t unlock_mask;
    int16_t  center[3];
    int16_t  half_extents[3];
    uint16_t material_id;
    uint16_t part_idx;     /* 0xFFFF = none, else DLVL parts[] index */
    int16_t  verts[4][3];
    int16_t  uv[4][2];
    uint16_t anim_mats[D64_DOOR_MAX_FRAMES];
    uint8_t  anim_count;
    uint8_t  see_through;
    uint8_t  d2_flags;     /* D64_DOOR_FLAG_FORCEFIELD | D64_DOOR_FLAG_CLOAKED | D64_DOOR_FLAG_HIDDEN */
    uint8_t  pad0;
} d64_door_t;

typedef struct d64_sfx_ev_s {
    uint8_t id;
    uint8_t vol;
    int8_t  pan;
    uint8_t pad;
} d64_sfx_ev_t;

#define D64_MAX_SFX_EVENTS 8u

typedef struct {
    uint32_t    tick;
    uint32_t    level_index;
    d64_match_t match;
    d64_options_t opts;
    uint8_t     difficulty;
    uint8_t     player_count; /* 1..D64_MAX_PLAYERS */
    uint8_t     demo_mode;
    uint8_t     sfx_qcount;
    uint32_t    sfx_events;   /* bitmask of D64_SFX_* triggered this tick */
    d64_sfx_ev_t sfx_queue[D64_MAX_SFX_EVENTS];
    uint8_t     match_over;
    uint8_t     winner_slot;
    uint8_t     reactor_destroyed;
    uint8_t     level_complete;
    uint8_t     secret_exit_taken;
    uint8_t     game_over;
    uint8_t     has_reactor;
    uint8_t     has_boss;
    uint8_t     robot_see_sfx_cd;
    uint32_t    countdown_ticks;
    uint16_t    team_score[2];
    uint16_t    hostages_total;
    uint16_t    hostages_rescued;
    uint16_t    robots_total;
    uint16_t    robots_destroyed;
    uint16_t    shake_ticks;
    uint16_t    hud_msg_ticks;
    char        hud_msg[44];
    d64_ship_t  players[D64_MAX_PLAYERS];
    d64_shot_t  shots[D64_MAX_SHOTS];
    d64_robot_t robots[D64_MAX_ROBOTS];
    d64_item_t  items[D64_MAX_ITEMS];
    d64_door_t  doors[D64_MAX_DOORS];
    d64_fx_t    fx[D64_MAX_FX];
    d64_debris_t debris[D64_MAX_DEBRIS];
    d64_matcen_t matcens[D64_MAX_MATCENS];
    uint16_t    nrobots;
    uint16_t    nitems;
    uint16_t    ndoors;
    uint8_t     nmatcens;
    uint8_t     visited_segs[(D64_MAX_SEGS + 7u) / 8u];
    uint32_t    wall_hits;
    uint32_t    items_collected;
    uint32_t    doors_opened;
    uint32_t    pvp_frags;
    uint8_t     panel_broken[(D64_MAX_PANELS + 7u) / 8u];
    uint8_t     trig_disabled[D64_MAX_TRIGGERS];
    uint8_t     exit_seq_active;     /* 0 = normal, 1 = exit sequence active */
    uint8_t     exit_stage;          /* D64_EXIT_* (1..4) */
    uint8_t     exit_chain_len;
    uint8_t     exit_chain_idx;      /* ship waypoint index along exit_chain[] */
    uint8_t     exit_cam_chain_idx;  /* front-facing camera waypoint index */
    uint8_t     exit_transition_idx; /* chain index switching FLYTHROUGH -> LOOKBACK */
    uint8_t     exit_mine_destroyed; /* 0 = intact POF[41], 1 = destroyed POF[42] */
    uint8_t     exit_expl_active;    /* 1 while giant exterior exit fireball active */
    uint16_t    exit_expl_ticks;     /* elapsed ticks of giant exit explosion */
    uint16_t    exit_stage_ticks;    /* ticks elapsed in current exit stage */
    uint16_t    exit_seq_ticks;      /* total ticks elapsed in exit sequence */
    uint16_t    exit_cam_seg;
    uint16_t    exit_chain[32];
    d64_vec3    exit_cam_pos;
    d64_mat3    exit_cam_orient;
    d64_vec3    exit_expl_pos;
    uint8_t     thief_stolen[8];
    uint8_t     thief_stolen_count;
    uint8_t     omega_bolt_ttl;
    uint16_t    omega_bolt_seg;
    d64_vec3    omega_bolt_p0;
    d64_vec3    omega_bolt_p1;
    uint8_t     seg_light_dim[(D64_MAX_SEGS + 7u) / 8u];
    d64_decal_t decals[D64_MAX_DECALS];
    uint8_t     decal_head;
    uint8_t     pip_toggle_cd;
    uint8_t     pad_dec[2];
} d64_game_state_t;

extern d64_options_t g_d64_opts;

void d64_game_init(void);
void d64_pad_to_input(const d64_pad_t *pad, uint32_t seq, d64_input_t *out);
void d64_game_start_match(const d64_level_view_t *lvl, const d64_match_t *match);
void d64_game_start(const d64_level_view_t *lvl, uint8_t difficulty, uint8_t players, uint8_t demo);
void d64_game_carry_players(const d64_ship_t *prev, uint8_t count);
void d64_game_tick_inputs(const d64_level_view_t *lvl, const d64_input_t *inputs, uint8_t input_count);
void d64_game_tick(const d64_level_view_t *lvl, const d64_pad_t *p1, const d64_pad_t *p2);
void d64_game_predict_player(const d64_level_view_t *lvl, d64_ship_t *ship, const d64_input_t *in);
void d64_game_notify(const char *msg);
int  d64_game_use_converter(unsigned player_idx, int max_shields);
int  d64_los_clear(const d64_level_view_t *lvl, const d64_game_state_t *st,
                   uint16_t seg_a, d64_vec3 pos_a, uint16_t seg_b, d64_vec3 pos_b);
const d64_game_state_t *d64_game_state(void);
d64_game_state_t *d64_game_state_mut(void);
uint32_t d64_game_hash(void);
int  d64_game_save_pack(const d64_level_view_t *lvl, const d64_game_state_t *st,
                        uint8_t *buf, uint32_t cap, uint32_t *out_len);
int  d64_game_save_unpack(const d64_level_view_t *lvl, const uint8_t *buf, uint32_t len);

/* Panel bitset helpers (192 destructible panels/switches/lights per level). */
static inline int d64_panel_is_broken(const d64_game_state_t *st, uint16_t pi)
{
    if (!st || pi >= D64_MAX_PANELS)
        return 0;
    return (st->panel_broken[pi >> 3] & (uint8_t)(1u << (pi & 7u))) != 0u;
}

static inline void d64_panel_set_broken(d64_game_state_t *st, uint16_t pi)
{
    if (!st || pi >= D64_MAX_PANELS)
        return;
    st->panel_broken[pi >> 3] |= (uint8_t)(1u << (pi & 7u));
}

/* Visibility door-blocking predicate: blocks portals ONLY while fully closed (state == 0 && open_frac == 0). */
int d64_door_blocks_vis(const d64_game_state_t *st, uint8_t door_idx);

/* Shared door-blocking predicate for movement, LOS, and collision. */
static inline int d64_door_blocks(const d64_game_state_t *st, uint8_t door_idx)
{
    const d64_door_t *d;
    if (!st || door_idx == 0xffu || door_idx >= st->ndoors)
        return 0;
    d = &st->doors[door_idx];
    if (d->wall_type == D64_WALL_OPEN || d->wall_type == D64_WALL_ILLUSION ||
        d->wall_type == D64_WALL_OVERLAY)
        return 0;
    if (d->state == 0u)
        return 1;
    if ((d->state == 1u || d->state == 3u) && d->open_frac < 15u)
        return 1;
    return 0;
}

#endif
