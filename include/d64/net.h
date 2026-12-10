/* SPDX-License-Identifier: MIT */
/* Multiplayer-first & QuakeWorld-style online play contract (modeled on build64 D26).
 * Strict C99, zero floating point, shared across solo, 2P-4P split-screen, and SC64 online play. */
#ifndef D64_NET_H
#define D64_NET_H

#include <stdint.h>

#define D64_NET_USB_TYPE        0x40u
#define D64_NET_FRAME_VERSION   2u
#define D64_NET_FRAME_MAX       4080u
#define D64_NET_MSG_MAX         1200u
#define D64_NET_PLAYERS_MAX     8u
#define D64_RESPAWN_TICKS       60u /* 2.0 s at 30 Hz */

typedef enum {
    D64_MODE_SOLO         = 0,
    D64_MODE_COOP         = 1,
    D64_MODE_ANARCHY      = 2, /* Free-for-all Deathmatch */
    D64_MODE_TEAM_ANARCHY = 3
} d64_match_mode_t;

enum {
    D64_MATCH_FRIENDLY_FIRE = 1u << 0,
    D64_MATCH_ROBOTS        = 1u << 1, /* allow robots in Anarchy */
    D64_MATCH_DEMO          = 1u << 2  /* deterministic selftest autopilot */
};

/* Match configuration (authoritative for solo, split-screen, and online server). */
typedef struct {
    uint8_t  mode;          /* d64_match_mode_t */
    uint8_t  players;       /* active slots: 1..D64_NET_PLAYERS_MAX */
    uint8_t  local_players; /* local viewports: 1..4 */
    uint8_t  difficulty;    /* 0..4 */
    uint16_t flags;         /* D64_MATCH_* */
    uint16_t frag_limit;    /* 0 = unlimited */
    uint32_t time_limit_s;  /* 0 = unlimited */
    uint32_t seed;          /* deterministic PRNG seed */
} d64_match_t;

/* Canonical 12-byte per-player tick input (local controller OR network CMD). */
typedef struct {
    uint32_t seq;           /* monotonic tick / command sequence */
    uint16_t buttons;       /* D64_BTN_* bitmask */
    int8_t   pitch;         /* -127..127 */
    int8_t   yaw;           /* -127..127 */
    int8_t   roll;          /* -127..127 */
    int8_t   thrust;        /* -127..127 */
    int8_t   strafe_x;      /* -127..127 */
    int8_t   strafe_y;      /* -127..127 */
} d64_input_t;

/* Server-side audio/HUD event capture hooks (build64 b64_qw_capture_t pattern). */
typedef struct {
    void (*snd_play)(uint32_t sfx_id, uint32_t owner, int32_t x, int32_t y, int32_t z, uint32_t vol);
    void (*music_play)(const char *song_name, int loop);
    void (*hud_msg)(int32_t player, const char *text, uint32_t priority);
} d64_qw_capture_t;

extern const d64_qw_capture_t *g_d64_qw_capture;

#endif
