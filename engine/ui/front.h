/* SPDX-License-Identifier: MIT */
#ifndef D64_ENGINE_UI_FRONT_H
#define D64_ENGINE_UI_FRONT_H

#include <stdint.h>
#include "d64/game.h"
#include "d64/pack.h"

enum {
    D64_FRONT_TITLE      = 0,
    D64_FRONT_MENU       = 1,
    D64_FRONT_DIFFICULTY = 2,
    D64_FRONT_OPTIONS    = 3,
    D64_FRONT_CONTROLS   = 4,
    D64_FRONT_BRIEFING   = 5,
    D64_FRONT_TALLY      = 6,
    D64_FRONT_GAMEOVER   = 7,
    D64_FRONT_ENDING     = 8,
    D64_FRONT_LAUNCH     = 9,
    D64_FRONT_PILOT      = 10,
    D64_FRONT_PILOT_EDIT = 11,
    D64_FRONT_LOAD       = 12,
    D64_FRONT_VIDEO      = 13
};

enum {
    D64_FRONT_OP_INIT      = 0u,
    D64_FRONT_OP_UPDATE    = 1u,
    D64_FRONT_OP_DRAW      = 2u,
    D64_FRONT_OP_SETMODE   = 3u, /* arg low 8 bits = display mode (0..3) */
    D64_FRONT_OP_TALLY     = 4u, /* enter end-of-level tally */
    D64_FRONT_OP_GAMEOVER  = 5u, /* enter game-over screen */
    D64_FRONT_OP_NEXT_BRF  = 6u  /* enter next-level planet briefing */
};

typedef struct {
    uint16_t level_index;
    uint16_t robots_killed;
    uint16_t robots_total;
    uint16_t hostages_rescued;
    uint16_t hostages_total;
    int16_t  shields;
    int16_t  energy;
    uint32_t ticks;
    uint32_t score_before;
    uint32_t bonus_score;
    uint32_t score_after;
} d64_tally_t;

typedef struct {
    uint8_t  screen;
    uint8_t  menu_cursor;
    uint8_t  sub_cursor;
    uint8_t  difficulty;
    uint8_t  level_index;
    uint8_t  players;      /* 1 or 2 (split-screen) */
    uint8_t  mp_mode;      /* 0=Solo, 1=2P Co-op, 2=2P Anarchy */
    uint8_t  display_mode; /* 0=320x240, 1=640x240, 2=640x400i, 3=320x240 32B */
    uint8_t  brf_page;
    uint8_t  brf_end_page;
    uint8_t  brf_after;    /* screen to enter after briefing ends */
    uint8_t  brf_instant;  /* 1 = show full page immediately (selftest) */
    uint16_t brf_chars;    /* typewriter revealed char count */
    uint16_t brf_spin;     /* 3D POF robot preview rotation counter */
    uint32_t brf_ver;      /* page/screen/mode generation counter */
    uint32_t brf_buf_ver[3];
    uint16_t brf_buf_chars[3];
    uint8_t  loaded_ui;    /* 0xFF = none */
    uint8_t  carry_players;/* 1 if continuing campaign into next level */
    uint8_t  music_tag;    /* tracks active frontend music to avoid restarts */
    int8_t   load_slot;    /* -1 = new game, 0..4 = load mid-level SRAM slot */
    uint8_t  tally_unlocked_new; /* 1 if completing level unlocked next level */
    uint8_t  tally_secret_exit;  /* 1 if completing level used a secret exit */
    uint8_t  secret_return_level;   /* 0xFF = none, else main level index entered from */
    uint8_t  secret_return_reactor; /* 1 if reactor was already destroyed on secret entry */
    uint8_t  pilot_edit_slot;    /* 0..3 slot being created/renamed */
    uint8_t  pilot_edit_pos;     /* 0..7 cursor index in callsign editor */
    uint8_t  pilot_del_confirm;  /* 0 = none, 1..4 = confirm delete for slot-1 */
    char     pilot_edit_buf[9];  /* 8-char uppercase callsign + NUL */
    uint16_t prev_buttons;
    uint32_t anim_tick;
    d64_pad_t cur_pad;
    d64_tally_t tally;
    const uint8_t  *ui_pixels;
    const uint16_t *ui_tlut;
    uint16_t ui_w;
    uint16_t ui_h;
    const d64_brf_page_t *brf_pages;
    uint32_t brf_count;
} d64_front_state_t;

extern d64_front_state_t g_front;

#endif
