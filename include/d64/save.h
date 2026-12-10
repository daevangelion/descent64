/* SPDX-License-Identifier: MIT */
#ifndef D64_SAVE_H
#define D64_SAVE_H

#include <stdint.h>
#include "d64/game.h"
#include "d64/res.h"

#define D64_SAVE_MAX_PILOTS   4u
#define D64_SAVE_MAX_SLOTS    5u
#define D64_SAVE_MAX_LEVELS   27u
#define D64_PILOT_NAME_LEN    8u

#define D64_SAVE_ROSTER_MAGIC 0x44363450u /* "D64P" */
#define D64_SAVE_SLOT_MAGIC   0x44363453u /* "D64S" */
#define D64_SAVE_VERSION      1u

#define D64_SAVE_ROSTER_SIZE  1024u
#define D64_SAVE_ROSTER_OFF_A 0x0000u
#define D64_SAVE_ROSTER_OFF_B 0x0400u
#define D64_SAVE_SLOT_BASE    0x0800u
#define D64_SAVE_SLOT_SIZE    5120u

typedef struct {
    char     name[D64_PILOT_NAME_LEN + 1u];
    uint8_t  used;
    uint8_t  difficulty;
    uint8_t  highest_level;
    uint32_t unlocked_mask;
    uint32_t cleared_mask;
    uint32_t total_score;
    uint32_t total_kills;
    uint16_t total_hostages;
    uint8_t  levels_cleared;
    /* Campaign carry checkpoint */
    uint8_t  carry_valid;
    uint8_t  carry_level;
    uint8_t  lives;
    uint16_t primary_mask;
    uint8_t  laser_level;
    uint8_t  quad_lasers;
    uint8_t  weapon;
    uint8_t  sec_weapon;
    uint8_t  sec_ammo[D64_SEC_COUNT];
    uint8_t  d2_flags;
    uint16_t vulcan_ammo;
    int16_t  shields;
    int16_t  energy;
    uint32_t carry_score;
    /* Per-level best records */
    uint16_t best_score_x100[D64_SAVE_MAX_LEVELS];
    uint16_t best_time_sec[D64_SAVE_MAX_LEVELS];
} d64_pilot_t;

typedef struct {
    uint8_t  valid;
    uint8_t  pilot_idx;
    uint8_t  level_index;
    uint8_t  difficulty;
    uint8_t  mp_mode;
    uint8_t  player_count;
    uint16_t payload_bytes;
    int16_t  summary_shields;
    uint32_t summary_score;
    uint32_t tick;
    char     pilot_name[D64_PILOT_NAME_LEN + 1u];
} d64_save_slot_info_t;

void d64_save_init(void);
int  d64_save_available(void);
int  d64_save_flush_roster(void);
uint32_t d64_save_last_roster_offset(void);

const d64_pilot_t *d64_save_pilot(uint8_t idx);
const d64_pilot_t *d64_save_active_pilot(void);
uint8_t d64_save_active_pilot_idx(void);

int  d64_save_select_pilot(uint8_t idx);
int  d64_save_create_or_rename_pilot(uint8_t idx, const char *name);
int  d64_save_delete_pilot(uint8_t idx);
int  d64_save_pilot_level_unlocked(const d64_pilot_t *p, uint8_t level_index);

void    d64_save_set_pilot_difficulty(uint8_t difficulty);
void    d64_save_sync_options(uint8_t display_mode);
uint8_t d64_save_saved_display_mode(void);

int d64_save_record_level_clear(uint8_t level_index, uint32_t score, uint16_t kills,
                                uint16_t hostages, uint32_t ticks,
                                const d64_ship_t *carry_ship, uint32_t max_levels);

const d64_save_slot_info_t *d64_save_slot_info(uint8_t slot);
int d64_save_write_slot(uint8_t slot, const d64_level_view_t *lvl, const d64_game_state_t *gs);
int d64_save_read_slot_meta(uint8_t slot, d64_save_slot_info_t *out);
int d64_save_load_slot(uint8_t slot, const d64_level_view_t *lvl);

#endif
