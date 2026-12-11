/* SPDX-License-Identifier: MIT */
/* TLB code unit `front`: authentic Descent 1 title, main menu, pilot roster, callsign editor,
 * load game browser, difficulty, options, controls, intro/per-level briefings, credits,
 * end-of-level tally, game over, and ending.
 * Streams only the active 320x200 CI8 backdrop into borrowed `tex` pool; zero permanent RAM. */
#include <string.h>
#include "d64/gpu.h"
#include "d64/res.h"
#include "d64/save.h"
#include "engine/core/fmt.h"
#include "engine/core/sys.h"
#include "engine/render/render.h"
#include "engine/snd/music.h"
#include "engine/ui/font.h"
#include "engine/ui/front.h"

static const char *k_demo_names[7] = {
    "LUNAR OUTPOST",
    "LUNAR SCILAB",
    "LUNAR MILITARY BASE",
    "VENUS ATMOSPHERIC LAB",
    "VENUS NICKEL-IRON MINE",
    "MERCURY SOLAR LAB",
    "MERCURY CORE"
};

static const char *k_d1_secret_names[3] = {
    "ASTEROID SECRET BASE",
    "ASTEROID MILITARY DEPOT",
    "ASTEROID FORTRESS"
};

static const char *k_d2_names[24] = {
    "AHAYWEH GATE",
    "TURNABOUT BORE",
    "WENL MINE",
    "ROBBY STATION",
    "SEASPRING GORGE",
    "THE WELL",
    "CORALBANK QUARRY",
    "RIVERBED MINE",
    "FIREWALKER MINE",
    "LAVAFALLS EXTRACTION",
    "COALBANK SHAFT",
    "MAGNACORE STATION",
    "SLEETSTONE TUNNELS",
    "ARCTICON CORRIDOR",
    "ICEHAMMER CAVERNS",
    "TERRAFROST CATACOMBS",
    "Y'TOR III",
    "DREC'NILBIE K'LUH",
    "NEP-HILIM S'CRUB",
    "GYTOWT STATION",
    "N'NERI RING",
    "KWOD A'RIOR",
    "IWIHML",
    "TYCHO BRAHE"
};

static const char *k_d2_secret_names[6] = {
    "SEGMENT CITY",
    "HURDLE CHASE",
    "MEPHISTO HARDCORE",
    "GALACIA CAVERNS",
    "ASCENT LEVEL 1",
    "CHAIN REACTION"
};

static uint32_t front_main_level_count(void)
{
    const d64_manifest_hdr_t *mf = d64_res_manifest();
    uint32_t total = mf->level_count ? mf->level_count : 1u;
    uint32_t main_cnt = mf->main_level_count ? (uint32_t)mf->main_level_count : total;
    if (main_cnt > total)
        main_cnt = total;
    return main_cnt;
}

static const char *front_level_name(uint32_t lvl_idx)
{
    const d64_manifest_hdr_t *mf = d64_res_manifest();
    uint32_t main_cnt = front_main_level_count();
    if (mf->flags & D64_GAME_FLAG_D2) {
        if (lvl_idx < main_cnt && lvl_idx < 24u)
            return k_d2_names[lvl_idx];
        if (lvl_idx >= main_cnt && (lvl_idx - main_cnt) < 6u)
            return k_d2_secret_names[lvl_idx - main_cnt];
    } else {
        if (lvl_idx < main_cnt && lvl_idx < 7u)
            return k_demo_names[lvl_idx];
        if (lvl_idx >= main_cnt && (lvl_idx - main_cnt) < 3u)
            return k_d1_secret_names[lvl_idx - main_cnt];
    }
    return NULL;
}

static const char k_callsign_chars[39] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789- ";

static void ensure_backdrop(uint8_t ui_idx)
{
    if (g_front.loaded_ui == ui_idx && g_front.ui_pixels)
        return;
    if (d64_res_load_ui_backdrop(ui_idx, &g_front.ui_pixels, &g_front.ui_tlut,
                                 &g_front.ui_w, &g_front.ui_h) == 0) {
        g_front.loaded_ui = ui_idx;
    }
}

static void ensure_music(uint8_t tag, const char *song)
{
    if (g_front.music_tag == tag)
        return;
    g_front.music_tag = tag;
    d64_music_volume(g_d64_opts.music_on ? 200u : 0u);
    if (d64_music_available()) {
        if (d64_music_play(song, 1, 1) != 0)
            (void)d64_music_play_index(0u, 1, 1);
    }
}

static void draw_slim_frame(int x, int y, int w, int h, uint16_t border_col)
{
    d64_gpu_2d_fill(x, y, w, h, 0x0843u);
    d64_gpu_2d_fill(x, y, w, 1, border_col);
    d64_gpu_2d_fill(x, y + h - 1, w, 1, border_col);
    d64_gpu_2d_fill(x, y, 1, h, border_col);
    d64_gpu_2d_fill(x + w - 1, y, 1, h, border_col);
}

static uint8_t clamp_unlocked_level(uint8_t cur, uint32_t max_lvl)
{
    const d64_pilot_t *ap;
    if (max_lvl == 0u)
        return 0u;
    if ((uint32_t)cur >= max_lvl)
        cur = 0u;
    if (g_front.mp_mode == 2u)
        return cur;
    ap = d64_save_active_pilot();
    if (d64_save_pilot_level_unlocked(ap, cur))
        return cur;
    return 0u;
}

static uint8_t step_level(uint8_t cur, int dir, uint32_t max_lvl)
{
    const d64_pilot_t *ap;
    if (max_lvl <= 1u)
        return 0u;
    if (g_front.mp_mode == 2u)
        return (uint8_t)(((int)cur + dir + (int)max_lvl) % (int)max_lvl);
    ap = d64_save_active_pilot();
    for (uint32_t step = 1u; step <= max_lvl; ++step) {
        int cand = ((int)cur + dir * (int)step + (int)max_lvl * 2) % (int)max_lvl;
        if (d64_save_pilot_level_unlocked(ap, (uint8_t)cand))
            return (uint8_t)cand;
    }
    return 0u;
}

static void sync_from_active_pilot(uint32_t max_lvl)
{
    const d64_pilot_t *ap = d64_save_active_pilot();
    if (ap && ap->difficulty <= 4u)
        g_front.difficulty = ap->difficulty;
    g_front.level_index = clamp_unlocked_level(g_front.level_index, max_lvl);
}

static void open_pilot_editor(uint8_t slot)
{
    const d64_pilot_t *p = d64_save_pilot(slot);
    unsigned len = 0u;

    g_front.pilot_edit_slot = slot;
    g_front.pilot_edit_pos  = 0u;
    g_front.pilot_del_confirm = 0u;
    memset(g_front.pilot_edit_buf, ' ', D64_PILOT_NAME_LEN);
    g_front.pilot_edit_buf[D64_PILOT_NAME_LEN] = '\0';

    if (p && p->used) {
        for (unsigned i = 0u; i < D64_PILOT_NAME_LEN && p->name[i]; ++i) {
            g_front.pilot_edit_buf[i] = p->name[i];
            len = i + 1u;
        }
    } else {
        static const char k_def[7] = "PILOT ";
        memcpy(g_front.pilot_edit_buf, k_def, 6u);
        g_front.pilot_edit_buf[6] = (char)('1' + (slot % 4u));
        len = 7u;
    }
    if (len < D64_PILOT_NAME_LEN)
        g_front.pilot_edit_pos = (uint8_t)len;
    else
        g_front.pilot_edit_pos = (uint8_t)(D64_PILOT_NAME_LEN - 1u);
    g_front.screen = D64_FRONT_PILOT_EDIT;
}

static int find_callsign_char(char c)
{
    for (int i = 0; i < 38; ++i) {
        if (k_callsign_chars[i] == c)
            return i;
    }
    return 37; /* space */
}

static uint16_t brf_page_total_chars(const d64_brf_page_t *pg)
{
    uint16_t total = 0u;
    if (!pg) return 0u;
    for (uint8_t i = 0u; i < pg->line_count; ++i)
        total = (uint16_t)(total + (uint16_t)strlen(pg->lines[i]));
    return total;
}

static void brf_reset_page(void)
{
    g_front.brf_chars = g_front.brf_instant ? 0xffffu : 0u;
    g_front.brf_spin = 0u;
    g_front.brf_ver++;
}

static int open_briefing_range(uint8_t cat_first, uint8_t cat_last, uint8_t after_screen)
{
    uint32_t first = g_front.brf_count, last = 0u, i;
    if (!g_front.brf_pages || g_front.brf_count == 0u)
        return 0;
    for (i = 0u; i < g_front.brf_count; ++i) {
        uint8_t c = g_front.brf_pages[i].category;
        if (c >= cat_first && c <= cat_last) {
            if (first == g_front.brf_count)
                first = i;
            last = i;
        }
    }
    if (first >= g_front.brf_count)
        return 0;
    g_front.brf_page = (uint8_t)first;
    g_front.brf_end_page = (uint8_t)last;
    g_front.brf_after = after_screen;
    brf_reset_page();
    g_front.screen = D64_FRONT_BRIEFING;
    return 1;
}

static void front_init(void)
{
    const d64_pilot_t *ap = d64_save_active_pilot();
    memset(&g_front, 0, sizeof(g_front));
    g_front.screen = D64_FRONT_TITLE;
    g_front.menu_cursor = 1u; /* NEW GAME */
    g_front.difficulty = (ap && ap->difficulty <= 4u) ? ap->difficulty : 1u;
    g_front.players = 1u;
    g_front.load_slot = -1;
    g_front.secret_return_level = 0xffu;
    g_front.display_mode = (uint8_t)sys_display_mode();
    g_front.loaded_ui = 0xffu;
    g_front.brf_ver = 1u;
    g_front.brf_pages = d64_res_load_briefing(&g_front.brf_count);
    ensure_backdrop(D64_UI_TITLE);
    ensure_music(1u, "DESCENT");
}

static void enter_tally(void)
{
    g_front.loaded_ui = 0xffu;
    g_front.load_slot = -1;
    g_front.brf_ver++;
    g_front.brf_pages = d64_res_load_briefing(&g_front.brf_count);
    g_front.screen = D64_FRONT_TALLY;
    g_front.music_tag = 0u;
    ensure_backdrop(D64_UI_SCORES);
    ensure_music(4u, "ENDLEVEL");
}

static void enter_gameover(void)
{
    g_front.loaded_ui = 0xffu;
    g_front.load_slot = -1;
    g_front.brf_ver++;
    g_front.brf_pages = d64_res_load_briefing(&g_front.brf_count);
    g_front.screen = D64_FRONT_GAMEOVER;
    g_front.sub_cursor = 0u;
    g_front.music_tag = 0u;
    ensure_backdrop(D64_UI_STARS);
    ensure_music(1u, "DESCENT");
}

static void enter_next_briefing(void)
{
    uint8_t lvl_cat = (uint8_t)(g_front.level_index + 1u);
    g_front.loaded_ui = 0xffu;
    g_front.load_slot = -1;
    g_front.brf_ver++;
    g_front.brf_pages = d64_res_load_briefing(&g_front.brf_count);
    g_front.music_tag = 0u;
    if (open_briefing_range(lvl_cat, lvl_cat, D64_FRONT_LAUNCH)) {
        ensure_music(2u, "BRIEFING");
    } else {
        g_front.screen = D64_FRONT_LAUNCH;
    }
}

static uint32_t front_update(void)
{
    uint16_t now = g_front.cur_pad.buttons;
    uint16_t pressed = (uint16_t)(now & (uint16_t)~g_front.prev_buttons);
    g_front.prev_buttons = now;
    g_front.anim_tick++;

    uint32_t max_lvl = d64_res_manifest()->level_count;
    if (max_lvl == 0u) max_lvl = 1u;

    if (g_front.screen == D64_FRONT_LAUNCH)
        return 1u;

    if (g_front.screen == D64_FRONT_TITLE) {
        ensure_music(1u, "DESCENT");
        if (pressed & (D64_BTN_START | D64_BTN_A)) {
            g_front.level_index = clamp_unlocked_level(g_front.level_index, max_lvl);
            g_front.screen = D64_FRONT_MENU;
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_MENU) {
        ensure_music(1u, "DESCENT");
        g_front.level_index = clamp_unlocked_level(g_front.level_index, max_lvl);
        if (pressed & D64_BTN_D_UP)
            g_front.menu_cursor = (uint8_t)((g_front.menu_cursor + 7u) % 8u);
        if (pressed & D64_BTN_D_DOWN)
            g_front.menu_cursor = (uint8_t)((g_front.menu_cursor + 1u) % 8u);
        if (pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT)) {
            int dir = (pressed & D64_BTN_D_RIGHT) ? 1 : -1;
            if (g_front.menu_cursor == 3u) {
                g_front.mp_mode = (uint8_t)(((int)g_front.mp_mode + dir + 3) % 3);
                g_front.players = (g_front.mp_mode == 0u) ? 1u : 2u;
                g_front.level_index = clamp_unlocked_level(g_front.level_index, max_lvl);
            } else if (g_front.menu_cursor == 4u) {
                g_front.level_index = step_level(g_front.level_index, dir, max_lvl);
            }
        }
        if (pressed & D64_BTN_B)
            g_front.screen = D64_FRONT_TITLE;
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            if (g_front.menu_cursor == 0u) {
                g_front.sub_cursor = d64_save_active_pilot_idx();
                g_front.pilot_del_confirm = 0u;
                g_front.screen = D64_FRONT_PILOT;
            } else if (g_front.menu_cursor == 1u || g_front.menu_cursor == 3u || g_front.menu_cursor == 4u) {
                g_front.load_slot = -1;
                g_front.carry_players = 0u;
                g_front.screen = D64_FRONT_DIFFICULTY;
            } else if (g_front.menu_cursor == 2u) {
                g_front.sub_cursor = 0u;
                g_front.screen = D64_FRONT_LOAD;
            } else if (g_front.menu_cursor == 5u) {
                g_front.sub_cursor = 0u;
                g_front.screen = D64_FRONT_OPTIONS;
            } else if (g_front.menu_cursor == 6u) {
                if (open_briefing_range(D64_BRF_CAT_INTRO, 1u, D64_FRONT_MENU))
                    ensure_music(2u, "BRIEFING");
            } else if (g_front.menu_cursor == 7u) {
                if (open_briefing_range(D64_BRF_CAT_CREDITS, D64_BRF_CAT_CREDITS, D64_FRONT_MENU))
                    ensure_music(3u, "CREDITS");
            }
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_PILOT) {
        if (pressed & D64_BTN_D_UP) {
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 3u) % D64_SAVE_MAX_PILOTS);
            g_front.pilot_del_confirm = 0u;
        }
        if (pressed & D64_BTN_D_DOWN) {
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 1u) % D64_SAVE_MAX_PILOTS);
            g_front.pilot_del_confirm = 0u;
        }
        if (pressed & D64_BTN_B) {
            if (g_front.pilot_del_confirm)
                g_front.pilot_del_confirm = 0u;
            else
                g_front.screen = D64_FRONT_MENU;
            return 0u;
        }
        if (pressed & (D64_BTN_R | D64_BTN_C_RIGHT)) {
            open_pilot_editor(g_front.sub_cursor);
            return 0u;
        }
        if (pressed & D64_BTN_Z) {
            const d64_pilot_t *p = d64_save_pilot(g_front.sub_cursor);
            if (p && p->used) {
                if (g_front.pilot_del_confirm == (uint8_t)(g_front.sub_cursor + 1u)) {
                    (void)d64_save_delete_pilot(g_front.sub_cursor);
                    g_front.pilot_del_confirm = 0u;
                    sync_from_active_pilot(max_lvl);
                } else {
                    g_front.pilot_del_confirm = (uint8_t)(g_front.sub_cursor + 1u);
                }
            }
            return 0u;
        }
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            const d64_pilot_t *p = d64_save_pilot(g_front.sub_cursor);
            g_front.pilot_del_confirm = 0u;
            if (p && p->used) {
                (void)d64_save_select_pilot(g_front.sub_cursor);
                sync_from_active_pilot(max_lvl);
                g_front.screen = D64_FRONT_MENU;
            } else {
                open_pilot_editor(g_front.sub_cursor);
            }
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_PILOT_EDIT) {
        if (pressed & D64_BTN_D_UP) {
            int ci = find_callsign_char(g_front.pilot_edit_buf[g_front.pilot_edit_pos]);
            g_front.pilot_edit_buf[g_front.pilot_edit_pos] = k_callsign_chars[(ci + 1) % 38];
        }
        if (pressed & D64_BTN_D_DOWN) {
            int ci = find_callsign_char(g_front.pilot_edit_buf[g_front.pilot_edit_pos]);
            g_front.pilot_edit_buf[g_front.pilot_edit_pos] = k_callsign_chars[(ci + 37) % 38];
        }
        if (pressed & (D64_BTN_D_RIGHT | D64_BTN_A)) {
            if (g_front.pilot_edit_pos + 1u < D64_PILOT_NAME_LEN)
                g_front.pilot_edit_pos++;
        }
        if (pressed & D64_BTN_D_LEFT) {
            if (g_front.pilot_edit_pos > 0u)
                g_front.pilot_edit_pos--;
        }
        if (pressed & D64_BTN_B) {
            if (g_front.pilot_edit_buf[g_front.pilot_edit_pos] != ' ') {
                g_front.pilot_edit_buf[g_front.pilot_edit_pos] = ' ';
            } else if (g_front.pilot_edit_pos > 0u) {
                g_front.pilot_edit_pos--;
                g_front.pilot_edit_buf[g_front.pilot_edit_pos] = ' ';
            }
        }
        if (pressed & D64_BTN_L) {
            g_front.screen = D64_FRONT_PILOT;
            return 0u;
        }
        if (pressed & D64_BTN_START) {
            g_front.pilot_edit_buf[D64_PILOT_NAME_LEN] = '\0';
            (void)d64_save_create_or_rename_pilot(g_front.pilot_edit_slot, g_front.pilot_edit_buf);
            sync_from_active_pilot(max_lvl);
            g_front.sub_cursor = d64_save_active_pilot_idx();
            g_front.screen = D64_FRONT_PILOT;
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_LOAD) {
        if (pressed & D64_BTN_D_UP)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + D64_SAVE_MAX_SLOTS - 1u) % D64_SAVE_MAX_SLOTS);
        if (pressed & D64_BTN_D_DOWN)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 1u) % D64_SAVE_MAX_SLOTS);
        if (pressed & D64_BTN_B) {
            g_front.screen = D64_FRONT_MENU;
            return 0u;
        }
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            const d64_save_slot_info_t *si = d64_save_slot_info(g_front.sub_cursor);
            if (si && si->valid && (uint32_t)si->level_index < max_lvl) {
                g_front.load_slot     = (int8_t)g_front.sub_cursor;
                g_front.level_index   = si->level_index;
                g_front.difficulty    = si->difficulty;
                g_front.mp_mode       = si->mp_mode;
                g_front.players       = (si->player_count >= 2u) ? 2u : 1u;
                g_front.carry_players = 0u;
                g_front.screen        = D64_FRONT_LAUNCH;
                return 1u;
            }
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_DIFFICULTY) {
        if (pressed & D64_BTN_D_UP)
            g_front.difficulty = (uint8_t)((g_front.difficulty + 4u) % 5u);
        if (pressed & D64_BTN_D_DOWN)
            g_front.difficulty = (uint8_t)((g_front.difficulty + 1u) % 5u);
        if (pressed & D64_BTN_B)
            g_front.screen = D64_FRONT_MENU;
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            uint8_t lcat = (uint8_t)(g_front.level_index + 1u);
            g_front.load_slot = -1;
            d64_save_set_pilot_difficulty(g_front.difficulty);
            d64_save_sync_options(g_front.display_mode);
            if (g_front.mp_mode == 2u) {
                g_front.screen = D64_FRONT_LAUNCH;
                return 1u;
            }
            if (g_front.level_index == 0u && open_briefing_range(D64_BRF_CAT_INTRO, 1u, D64_FRONT_LAUNCH)) {
                ensure_music(2u, "BRIEFING");
            } else if (open_briefing_range(lcat, lcat, D64_FRONT_LAUNCH)) {
                ensure_music(2u, "BRIEFING");
            } else {
                g_front.screen = D64_FRONT_LAUNCH;
                return 1u;
            }
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_OPTIONS) {
        if (pressed & D64_BTN_D_UP)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 4u) % 5u);
        if (pressed & D64_BTN_D_DOWN)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 1u) % 5u);
        if (pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT | D64_BTN_A | D64_BTN_START)) {
            int dir = (pressed & D64_BTN_D_LEFT) ? -1 : 1;
            int changed = 0;
            if (g_front.sub_cursor == 0u && (pressed & (D64_BTN_A | D64_BTN_START))) {
                g_front.sub_cursor = 0u;
                g_front.display_mode = (uint8_t)sys_display_mode();
                g_front.screen = D64_FRONT_VIDEO;
                return 0u;
            } else if (g_front.sub_cursor == 1u) {
                d64_music_cycle_mode(dir);
                changed = 1;
            } else if (g_front.sub_cursor == 2u) {
                g_d64_opts.sfx_on ^= 1u;
                changed = 1;
            } else if (g_front.sub_cursor == 3u) {
                g_d64_opts.invert_pitch ^= 1u;
                changed = 1;
            } else if (g_front.sub_cursor == 4u && (pressed & (D64_BTN_A | D64_BTN_START))) {
                g_front.screen = D64_FRONT_CONTROLS;
            }
            if (changed)
                d64_save_sync_options(g_front.display_mode);
        }
        if (pressed & D64_BTN_B)
            g_front.screen = D64_FRONT_MENU;
        return 0u;
    }

    if (g_front.screen == D64_FRONT_VIDEO) {
        if (pressed & D64_BTN_D_UP)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 9u) % 10u);
        if (pressed & D64_BTN_D_DOWN)
            g_front.sub_cursor = (uint8_t)((g_front.sub_cursor + 1u) % 10u);
        if (pressed & (D64_BTN_D_LEFT | D64_BTN_D_RIGHT | D64_BTN_A | D64_BTN_START)) {
            int dir = (pressed & D64_BTN_D_LEFT) ? -1 : 1;
            int changed = 0;
            switch (g_front.sub_cursor) {
            case 0u:
                if (sys_display_modes() > 1u) {
                    unsigned nm = sys_display_modes();
                    g_front.display_mode = (uint8_t)(((int)g_front.display_mode + dir + (int)nm) % (int)nm);
                    sys_display_set(g_front.display_mode);
                    g_front.display_mode = (uint8_t)sys_display_mode();
                    g_front.brf_ver++;
                    changed = 1;
                }
                break;
            case 1u:
                g_d64_opts.widescreen ^= 1u;
                changed = 1;
                break;
            case 2u:
                g_d64_opts.tex_filter ^= 1u;
                d64_gpu_set_filter(g_d64_opts.tex_filter);
                changed = 1;
                break;
            case 3u:
                g_d64_opts.vi_filter = (uint8_t)(((int)g_d64_opts.vi_filter + dir + 3) % 3);
                sys_display_set_filter(g_d64_opts.vi_filter);
                g_front.brf_ver++;
                changed = 1;
                break;
            case 4u:
                g_d64_opts.rdp_dither = (uint8_t)(((int)g_d64_opts.rdp_dither + dir + 3) % 3);
                d64_gpu_set_dither(g_d64_opts.rdp_dither);
                changed = 1;
                break;
            case 5u:
                g_d64_opts.rdp_aa ^= 1u;
                d64_gpu_set_aa(g_d64_opts.rdp_aa);
                changed = 1;
                break;
            case 6u:
                g_d64_opts.fog_on ^= 1u;
                d64_gpu_set_fog(g_d64_opts.fog_on);
                changed = 1;
                break;
            case 7u:
                g_d64_opts.decals_on ^= 1u;
                changed = 1;
                break;
            case 8u:
                g_d64_opts.emissive_on ^= 1u;
                changed = 1;
                break;
            case 9u:
                g_d64_opts.pip_mode = (uint8_t)(((int)g_d64_opts.pip_mode + dir + 3) % 3);
                changed = 1;
                break;
            default:
                break;
            }
            if (changed)
                d64_save_sync_options(g_front.display_mode);
        }
        if (pressed & D64_BTN_B) {
            g_front.sub_cursor = 0u;
            g_front.screen = D64_FRONT_OPTIONS;
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_CONTROLS) {
        if (pressed & (D64_BTN_A | D64_BTN_B | D64_BTN_START)) {
            g_front.sub_cursor = 4u;
            g_front.screen = D64_FRONT_OPTIONS;
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_BRIEFING) {
        uint16_t total = (g_front.brf_pages && g_front.brf_page < g_front.brf_count)
                             ? brf_page_total_chars(&g_front.brf_pages[g_front.brf_page]) : 0u;
        g_front.brf_spin++;
        if (pressed & D64_BTN_B) {
            if (g_front.brf_page > 0u &&
                g_front.brf_pages[g_front.brf_page - 1u].category == g_front.brf_pages[g_front.brf_page].category) {
                g_front.brf_page--;
                brf_reset_page();
            } else {
                g_front.screen = (g_front.brf_after == D64_FRONT_LAUNCH) ? D64_FRONT_DIFFICULTY : D64_FRONT_MENU;
            }
            return 0u;
        }
        if (pressed & D64_BTN_START) {
            g_front.screen = g_front.brf_after;
            return (g_front.screen == D64_FRONT_LAUNCH) ? 1u : 0u;
        }
        if (pressed & D64_BTN_A) {
            if (!g_front.brf_instant && g_front.brf_chars < total) {
                g_front.brf_chars = total;
                return 0u;
            }
            if (g_front.brf_page < g_front.brf_end_page) {
                g_front.brf_page++;
                brf_reset_page();
            } else {
                g_front.screen = g_front.brf_after;
                return (g_front.screen == D64_FRONT_LAUNCH) ? 1u : 0u;
            }
            return 0u;
        }
        if (g_front.brf_instant) {
            g_front.brf_chars = total;
        } else if (g_front.brf_chars < total) {
            g_front.brf_chars = (uint16_t)(g_front.brf_chars + 2u);
            if (g_front.brf_chars > total)
                g_front.brf_chars = total;
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_TALLY) {
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            const d64_manifest_hdr_t *mf = d64_res_manifest();
            uint32_t main_cnt = front_main_level_count();
            uint32_t cur_li = (uint32_t)g_front.tally.level_index;
            int is_d2 = (mf->flags & D64_GAME_FLAG_D2) != 0u;
            int routed_secret = 0;

            g_front.load_slot = -1;

            /* 1. Main level completed via secret exit -> load matching secret level. */
            if (g_front.tally_secret_exit && cur_li < main_cnt) {
                for (uint32_t s = 0u; s < (uint32_t)mf->secret_count && s < 6u; ++s) {
                    if ((uint32_t)mf->secret_entry_lvl[s] == cur_li &&
                        main_cnt + s < max_lvl) {
                        g_front.level_index = (uint8_t)(main_cnt + s);
                        g_front.carry_players = 1u;
                        g_front.tally_secret_exit = 0u;
                        routed_secret = 1;
                        enter_next_briefing();
                        if (g_front.screen == D64_FRONT_LAUNCH)
                            return 1u;
                        break;
                    }
                }
            }
            if (routed_secret)
                return 0u;

            /* 2. Secret level completed -> return/advance to main campaign per D1/D2 rules. */
            if (cur_li >= main_cnt) {
                uint32_t s = cur_li - main_cnt;
                uint32_t entry_lvl = (s < 6u && (uint32_t)mf->secret_entry_lvl[s] < main_cnt)
                                         ? (uint32_t)mf->secret_entry_lvl[s] : 0u;
                uint32_t ret_lvl = ((uint32_t)g_front.secret_return_level < main_cnt)
                                       ? (uint32_t)g_front.secret_return_level : entry_lvl;
                uint32_t next_lvl = is_d2
                                        ? (g_front.secret_return_reactor ? (ret_lvl + 1u) : ret_lvl)
                                        : (entry_lvl + 1u);
                g_front.secret_return_level = 0xffu;
                g_front.secret_return_reactor = 0u;
                g_front.tally_secret_exit = 0u;
                if (next_lvl >= main_cnt) {
                    if (open_briefing_range(D64_BRF_CAT_ENDING, D64_BRF_CAT_ENDING, D64_FRONT_MENU)) {
                        ensure_music(5u, "ENDGAME");
                    } else {
                        g_front.screen = D64_FRONT_MENU;
                    }
                } else {
                    g_front.level_index = (uint8_t)next_lvl;
                    g_front.carry_players = 1u;
                    enter_next_briefing();
                    if (g_front.screen == D64_FRONT_LAUNCH)
                        return 1u;
                }
                return 0u;
            }

            /* 3. Final main campaign level completed -> victory / ending. */
            g_front.tally_secret_exit = 0u;
            if (cur_li + 1u >= main_cnt) {
                if (open_briefing_range(D64_BRF_CAT_ENDING, D64_BRF_CAT_ENDING, D64_FRONT_MENU)) {
                    ensure_music(5u, "ENDGAME");
                } else {
                    g_front.screen = D64_FRONT_MENU;
                }
            } else {
                g_front.level_index = (uint8_t)(cur_li + 1u);
                g_front.carry_players = 1u;
                enter_next_briefing();
                if (g_front.screen == D64_FRONT_LAUNCH)
                    return 1u;
            }
        }
        return 0u;
    }

    if (g_front.screen == D64_FRONT_GAMEOVER) {
        if (pressed & (D64_BTN_D_UP | D64_BTN_D_DOWN))
            g_front.sub_cursor ^= 1u;
        if (pressed & (D64_BTN_A | D64_BTN_START)) {
            if (g_front.sub_cursor == 0u) {
                g_front.load_slot = -1;
                g_front.carry_players = 0u;
                g_front.screen = D64_FRONT_LAUNCH;
                return 1u;
            }
            g_front.screen = D64_FRONT_MENU;
        }
        if (pressed & D64_BTN_B)
            g_front.screen = D64_FRONT_MENU;
        return 0u;
    }

    return 0u;
}

static void front_draw(void)
{
    static const char *mode_names[SYS_DISPLAY_MODES] = {
        "320X240", "640X240", "640X400", "320X240 32B"
    };
    static const char *vi_names[3]     = { "OFF", "DEDITHER", "AA+DEDITHER" };
    static const char *dither_names[3] = { "OFF", "BAYER", "MAGIC" };
    static const char *pip_names[3]    = { "OFF", "GUIDED", "REAR+GUIDED" };
    static const char *mp_names[3]     = { "1P CAMPAIGN", "2P CO-OP SPLIT", "2P ANARCHY SPLIT" };
    static const char *diff_names[5] = { "TRAINEE", "ROOKIE", "HOTSHOT", "ACE", "INSANE" };
    static const uint16_t brf_cols[3] = { 0x2fe9u, 0xdedbu, 0xffe1u };
    static const uint16_t sel_pulse[4] = { 0xffe1u, 0xff41u, 0xffe1u, 0xffffu };
    uint16_t sel_col = sel_pulse[(g_front.anim_tick >> 3) & 3u];
    const uint16_t unsel_col = 0xce79u;
    char row_buf[56];

    g_front.anim_tick++;

    if (g_front.screen == D64_FRONT_TITLE)
        ensure_backdrop(D64_UI_TITLE);
    else if (g_front.screen == D64_FRONT_BRIEFING && g_front.brf_pages && g_front.brf_page < g_front.brf_count)
        ensure_backdrop(g_front.brf_pages[g_front.brf_page].ui_backdrop);
    else if (g_front.screen == D64_FRONT_TALLY)
        ensure_backdrop(D64_UI_SCORES);
    else if (g_front.screen == D64_FRONT_GAMEOVER || g_front.screen == D64_FRONT_CONTROLS)
        ensure_backdrop(D64_UI_STARS);
    else
        ensure_backdrop(D64_UI_MENU);

    const d64_brf_page_t *brf_pg = NULL;
    const d64_mesh_bank_t *mb = NULL;
    unsigned brf_mesh_id = 0u;
    int draw_3d_robot = 0;
    if (g_front.screen == D64_FRONT_BRIEFING && g_front.brf_pages && g_front.brf_page < g_front.brf_count) {
        const d64_robot_bank_t *rb = d64_res_robot_defs();
        brf_pg = &g_front.brf_pages[g_front.brf_page];
        mb = d64_res_meshes();
        if (brf_pg->robot_id >= 0 && mb && mb->loaded) {
            unsigned rid = (unsigned)brf_pg->robot_id;
            if (rb && rb->loaded && rb->hdr && rid < rb->hdr->count) {
                brf_mesh_id = (unsigned)rb->defs[rid].mesh_id;
                if (brf_mesh_id < mb->hdr->count)
                    draw_3d_robot = 1;
            } else if (rid < D64_ROB_COUNT && rid < mb->hdr->count) {
                brf_mesh_id = rid;
                draw_3d_robot = 1;
            }
        }
    }

    if (g_front.screen == D64_FRONT_BRIEFING && brf_pg != NULL) {
        d64_gpu_frame_begin_keep(draw_3d_robot);
        unsigned bslot = d64_gpu_surface_index() % 3u;
        uint32_t page_ver = (g_front.brf_ver << 8) | (uint32_t)g_front.brf_page;
        int need_2d = 0;

        if (g_front.brf_buf_ver[bslot] != page_ver) {
            d64_gpu_2d_begin();
            need_2d = 1;
            if (g_front.ui_pixels && g_front.ui_tlut) {
                d64_gpu_2d_blit_ci8(g_front.ui_pixels, g_front.ui_tlut,
                                    g_front.ui_w, g_front.ui_h, 0, 0, 320, 240);
            }
            d64_snprintf(row_buf, sizeof(row_buf), "A: %s  START: SKIP",
                         (g_front.brf_page >= g_front.brf_end_page)
                             ? ((g_front.brf_after == D64_FRONT_LAUNCH) ? "LAUNCH" : "DONE")
                             : "NEXT");
            d64_font_draw_centered(160, 224, 1, 0xffe1u, row_buf);
            g_front.brf_buf_ver[bslot] = page_ver;
            g_front.brf_buf_chars[bslot] = 0u;
        }

        uint16_t target = g_front.brf_instant ? brf_page_total_chars(brf_pg) : g_front.brf_chars;
        if (g_front.brf_buf_chars[bslot] < target) {
            if (!need_2d) {
                d64_gpu_2d_begin();
                need_2d = 1;
            }
            uint16_t from = g_front.brf_buf_chars[bslot];
            uint16_t pos = 0u;
            for (uint8_t i = 0u; i < brf_pg->line_count && pos < target; ++i) {
                uint16_t len = (uint16_t)strlen(brf_pg->lines[i]);
                uint16_t line_end = (uint16_t)(pos + len);
                if (line_end > from) {
                    uint16_t c0 = (from > pos) ? (uint16_t)(from - pos) : 0u;
                    uint16_t c1 = (target < line_end) ? (uint16_t)(target - pos) : len;
                    if (c1 > c0) {
                        uint8_t ci = brf_pg->colors[i] < 3u ? brf_pg->colors[i] : 0u;
                        char tmp[D64_BRF_LINE_CHARS];
                        uint16_t n = (uint16_t)(c1 - c0);
                        if (n >= sizeof(tmp))
                            n = (uint16_t)(sizeof(tmp) - 1u);
                        memcpy(tmp, brf_pg->lines[i] + c0, n);
                        tmp[n] = '\0';
                        d64_font_draw_shadow(brf_pg->box_x + (int)c0 * 6,
                                             brf_pg->box_y + (int)i * 10,
                                             1, brf_cols[ci], tmp);
                    }
                }
                pos = line_end;
            }
            g_front.brf_buf_chars[bslot] = target;
        }

        if (draw_3d_robot) {
            int sw = (int)sys_display_width();
            int sh = (int)sys_display_height();
            const d64_mesh_entry_t *me = &mb->entries[brf_mesh_id];
            const d64_robot_bank_t *rb = d64_res_robot_defs();
            int32_t rad = 8;
            int32_t zdist;
            d64_gpu_view_t view;
            d64_gpu_xform_t xf;

            d64_gpu_clear_rect(196, 62, 108, 108, 0x0001u, 0, 1);
            if (g_front.ui_pixels && g_front.ui_tlut) {
                d64_gpu_2d_blit_ci8_sub(g_front.ui_pixels, g_front.ui_tlut,
                                        g_front.ui_w, g_front.ui_h,
                                        0, 0, 320, 240,
                                        196, 62, 108, 108);
            }

            if (rb && rb->loaded && rb->hdr && (uint32_t)brf_pg->robot_id < rb->hdr->count &&
                rb->defs[brf_pg->robot_id].radius >= 3u) {
                rad = (int32_t)rb->defs[brf_pg->robot_id].radius;
            }
            zdist = rad * 2 + 3;
            if (zdist < 12)
                zdist = 12;

            int prev_fog = g_d64_opts.fog_on ? 1 : 0;
            if (prev_fog)
                d64_gpu_set_fog(0);
            view.vp.x    = (int16_t)((196 * sw) / (int)D64_WIDTH);
            view.vp.y    = (int16_t)((62  * sh) / (int)D64_HEIGHT);
            view.vp.w    = (int16_t)((108 * sw) / (int)D64_WIDTH);
            view.vp.h    = (int16_t)((108 * sh) / (int)D64_HEIGHT);
            d64_compute_view_focal(&view.vp, sw, sh, &view.focal_x, &view.focal_y);
            view.near    = 2 * D64_FIX_ONE;
            view.far     = 2000 * D64_FIX_ONE;
            view.clear   = 0x0001u;
            d64_gpu_set_view(&view);

            d64_mat3_identity(&xf.rot);
            d64_mat3_rotate_local(&xf.rot, 0, (int32_t)((uint32_t)g_front.brf_spin * 384u), 0);
            xf.pos   = (d64_vec3){ 0, 0, D64_I2F(zdist) };
            xf.shift = (int32_t)me->shift;
            d64_render_draw_mesh_submodel(mb, brf_mesh_id, -1, &xf, 0xffffu);
            if (prev_fog)
                d64_gpu_set_fog(1);
        }

        d64_gpu_frame_end(NULL);
        return;
    }

    g_front.brf_buf_ver[0] = 0u;
    g_front.brf_buf_ver[1] = 0u;
    g_front.brf_buf_ver[2] = 0u;

    d64_gpu_frame_begin(0x0001u, 0);
    d64_gpu_2d_begin();

    if (g_front.ui_pixels && g_front.ui_tlut) {
        d64_gpu_2d_blit_ci8(g_front.ui_pixels, g_front.ui_tlut,
                            g_front.ui_w, g_front.ui_h, 0, 0, 320, 240);
    }

    if (g_front.screen == D64_FRONT_TITLE) {
        d64_font_draw_centered(160, 204, 1, sel_col, "PRESS START");
        d64_font_draw_centered(160, 222, 1, 0x9cf3u,
                               sys_display_modes() > 1u ? "8MB EXPANSION PAK" : "STOCK 4MB RDRAM");
    } else if (g_front.screen == D64_FRONT_MENU) {
        const d64_pilot_t *ap = d64_save_active_pilot();
        d64_snprintf(row_buf, sizeof(row_buf),
                     g_front.menu_cursor == 0 ? "> PILOT: %s <" : "PILOT: %s",
                     ap ? ap->name : "PILOT 1");
        d64_font_draw_centered(160, 64, 1, g_front.menu_cursor == 0 ? sel_col : 0x07ffu, row_buf);

        d64_font_draw_centered(160, 80, 1, g_front.menu_cursor == 1 ? sel_col : unsel_col,
                               g_front.menu_cursor == 1 ? "> NEW GAME <" : "NEW GAME");
        d64_font_draw_centered(160, 96, 1, g_front.menu_cursor == 2 ? sel_col : unsel_col,
                               g_front.menu_cursor == 2 ? "> LOAD GAME <" : "LOAD GAME");

        d64_snprintf(row_buf, sizeof(row_buf), "< %s >", mp_names[g_front.mp_mode % 3u]);
        d64_font_draw_centered(160, 112, 1, g_front.menu_cursor == 3 ? sel_col : unsel_col, row_buf);

        {
            uint32_t main_cnt = front_main_level_count();
            const char *lname = front_level_name(g_front.level_index);
            if ((uint32_t)g_front.level_index >= main_cnt) {
                unsigned snum = (unsigned)((uint32_t)g_front.level_index - main_cnt + 1u);
                if (lname)
                    d64_snprintf(row_buf, sizeof(row_buf), "< S%u: %s >", snum, lname);
                else
                    d64_snprintf(row_buf, sizeof(row_buf), "< SECRET %u >", snum);
            } else if (lname) {
                d64_snprintf(row_buf, sizeof(row_buf), "< L%u: %s >",
                             (unsigned)(g_front.level_index + 1u), lname);
            } else {
                d64_snprintf(row_buf, sizeof(row_buf), "< LEVEL %u/%lu >",
                             (unsigned)(g_front.level_index + 1u), (unsigned long)main_cnt);
            }
        }
        d64_font_draw_centered(160, 128, 1, g_front.menu_cursor == 4 ? sel_col : unsel_col, row_buf);

        d64_font_draw_centered(160, 144, 1, g_front.menu_cursor == 5 ? sel_col : unsel_col,
                               g_front.menu_cursor == 5 ? "> OPTIONS <" : "OPTIONS");
        d64_font_draw_centered(160, 160, 1, g_front.menu_cursor == 6 ? sel_col : unsel_col,
                               g_front.menu_cursor == 6 ? "> VIEW BRIEFING <" : "VIEW BRIEFING");
        d64_font_draw_centered(160, 176, 1, g_front.menu_cursor == 7 ? sel_col : unsel_col,
                               g_front.menu_cursor == 7 ? "> CREDITS <" : "CREDITS");

        d64_font_draw_centered(160, 216, 1, 0x8c71u, "D-PAD: SELECT   A: CONFIRM");
    } else if (g_front.screen == D64_FRONT_PILOT) {
        uint8_t act_idx = d64_save_active_pilot_idx();
        d64_font_draw_centered(160, 66, 1, 0xff41u, "PILOT ROSTER");
        d64_gpu_2d_fill(100, 78, 120, 1, 0xff41u);
        d64_gpu_2d_fill(101, 79, 120, 1, 0x0001u);

        for (uint8_t i = 0u; i < D64_SAVE_MAX_PILOTS; ++i) {
            const d64_pilot_t *p = d64_save_pilot(i);
            uint16_t col = (i == g_front.sub_cursor) ? sel_col : unsel_col;
            int y = 92 + (int)i * 22;
            if (p && p->used) {
                char lvl_buf[12];
                if (p->highest_level == 0u)
                    d64_snprintf(lvl_buf, sizeof(lvl_buf), "L1");
                else
                    d64_snprintf(lvl_buf, sizeof(lvl_buf), "L1-L%u", (unsigned)(p->highest_level + 1u));
                d64_snprintf(row_buf, sizeof(row_buf), "%s%s%-8s %s SCR:%lu%s",
                             (i == g_front.sub_cursor) ? "> " : "  ",
                             (i == act_idx) ? "*" : " ",
                             p->name, lvl_buf, (unsigned long)p->total_score,
                             (i == g_front.sub_cursor) ? " <" : "  ");
            } else {
                d64_snprintf(row_buf, sizeof(row_buf),
                             (i == g_front.sub_cursor) ? "> < NEW PILOT > <" : "< NEW PILOT >");
            }
            d64_font_draw_centered(160, y, 1, col, row_buf);
        }

        if (g_front.pilot_del_confirm) {
            d64_font_draw_centered(160, 190, 1, 0xf801u, "PRESS Z AGAIN TO DELETE PILOT");
        } else if (!d64_save_available()) {
            d64_font_draw_centered(160, 190, 1, 0xf801u, "SRAM NOT DETECTED (RAM ONLY)");
        }
        d64_font_draw_centered(160, 214, 1, 0x8c71u, "A:SELECT  R:RENAME  Z:DEL  B:BACK");
    } else if (g_front.screen == D64_FRONT_PILOT_EDIT) {
        d64_font_draw_centered(160, 66, 1, 0xff41u, "EDIT CALLSIGN");
        d64_gpu_2d_fill(100, 78, 120, 1, 0xff41u);
        d64_gpu_2d_fill(101, 79, 120, 1, 0x0001u);

        for (unsigned i = 0u; i < D64_PILOT_NAME_LEN; ++i) {
            char ch_str[2];
            int cx = 88 + (int)i * 18;
            int sel = (i == g_front.pilot_edit_pos);
            ch_str[0] = g_front.pilot_edit_buf[i];
            ch_str[1] = '\0';
            if (sel) {
                d64_font_draw_shadow(cx + 3, 98, 1, sel_col, "^");
                d64_font_draw_shadow(cx + 3, 138, 1, sel_col, "v");
                d64_gpu_2d_fill(cx, 132, 12, 2, sel_col);
            } else {
                d64_gpu_2d_fill(cx, 132, 12, 1, 0x7bdfu);
            }
            d64_font_draw_shadow(cx, 112, 2, sel ? sel_col : unsel_col, ch_str);
        }
        d64_font_draw_centered(160, 196, 1, 0x9cf3u, "UP/DN:CHAR  L/R:MOVE  B:DEL");
        d64_font_draw_centered(160, 214, 1, 0x8c71u, "START: SAVE   L: CANCEL");
    } else if (g_front.screen == D64_FRONT_LOAD) {
        d64_font_draw_centered(160, 66, 1, 0xff41u, "LOAD GAME");
        d64_gpu_2d_fill(110, 78, 100, 1, 0xff41u);
        d64_gpu_2d_fill(111, 79, 100, 1, 0x0001u);

        for (uint8_t i = 0u; i < D64_SAVE_MAX_SLOTS; ++i) {
            const d64_save_slot_info_t *si = d64_save_slot_info(i);
            uint16_t col = (i == g_front.sub_cursor) ? sel_col : unsel_col;
            int y = 92 + (int)i * 20;
            if (si && si->valid) {
                d64_snprintf(row_buf, sizeof(row_buf), "%sSLOT %u: %s L%u SCR:%lu%s",
                             (i == g_front.sub_cursor) ? "> " : "",
                             (unsigned)(i + 1u), si->pilot_name,
                             (unsigned)(si->level_index + 1u),
                             (unsigned long)si->summary_score,
                             (i == g_front.sub_cursor) ? " <" : "");
            } else {
                d64_snprintf(row_buf, sizeof(row_buf), "%sSLOT %u: -- EMPTY --%s",
                             (i == g_front.sub_cursor) ? "> " : "",
                             (unsigned)(i + 1u),
                             (i == g_front.sub_cursor) ? " <" : "");
            }
            d64_font_draw_centered(160, y, 1, col, row_buf);
        }
        d64_font_draw_centered(160, 214, 1, 0x8c71u, "A: LOAD SLOT   B: BACK");
    } else if (g_front.screen == D64_FRONT_DIFFICULTY) {
        d64_font_draw_centered(160, 66, 1, 0xff41u, "SELECT DIFFICULTY");
        d64_gpu_2d_fill(110, 78, 100, 1, 0xff41u);
        d64_gpu_2d_fill(111, 79, 100, 1, 0x0001u);
        for (unsigned i = 0; i < 5u; ++i) {
            if (i == g_front.difficulty) {
                d64_snprintf(row_buf, sizeof(row_buf), "> %s <", diff_names[i]);
                d64_font_draw_centered(160, 92 + (int)i * 18, 1, sel_col, row_buf);
            } else {
                d64_font_draw_centered(160, 92 + (int)i * 18, 1, unsel_col, diff_names[i]);
            }
        }
        d64_font_draw_centered(160, 216, 1, 0x8c71u, "A: CONTINUE   B: BACK");
    } else if (g_front.screen == D64_FRONT_OPTIONS) {
        d64_font_draw_centered(160, 66, 1, 0xff41u, "OPTIONS");
        d64_gpu_2d_fill(110, 78, 100, 1, 0xff41u);
        d64_gpu_2d_fill(111, 79, 100, 1, 0x0001u);

        d64_font_draw_centered(160, 92, 1, g_front.sub_cursor == 0 ? sel_col : 0x07ffu,
                               g_front.sub_cursor == 0 ? "> VIDEO & RENDER <" : "VIDEO & RENDER");

        d64_snprintf(row_buf, sizeof(row_buf),
                     g_front.sub_cursor == 1 ? "< MUSIC: %s >" : "MUSIC: %s",
                     d64_music_mode_label());
        d64_font_draw_centered(160, 110, 1, g_front.sub_cursor == 1 ? sel_col : unsel_col, row_buf);

        d64_snprintf(row_buf, sizeof(row_buf),
                     g_front.sub_cursor == 2 ? "< SOUND FX: %s >" : "SOUND FX: %s",
                     g_d64_opts.sfx_on ? "ON" : "OFF");
        d64_font_draw_centered(160, 128, 1, g_front.sub_cursor == 2 ? sel_col : unsel_col, row_buf);

        d64_snprintf(row_buf, sizeof(row_buf),
                     g_front.sub_cursor == 3 ? "< INVERT PITCH: %s >" : "INVERT PITCH: %s",
                     g_d64_opts.invert_pitch ? "YES" : "NO");
        d64_font_draw_centered(160, 146, 1, g_front.sub_cursor == 3 ? sel_col : unsel_col, row_buf);

        d64_font_draw_centered(160, 164, 1, g_front.sub_cursor == 4 ? sel_col : unsel_col,
                               g_front.sub_cursor == 4 ? "> VIEW CONTROLS <" : "VIEW CONTROLS");
        d64_font_draw_centered(160, 216, 1, 0x8c71u, "A: SELECT   B: BACK");
    } else if (g_front.screen == D64_FRONT_VIDEO) {
        const char *vals[10];
        static const char *labels[10] = {
            "RESOLUTION", "ASPECT", "TEX FILTER", "VI FILTER", "RDP DITHER",
            "RDP AA", "DEPTH FOG", "BLAST DECALS", "EMISSIVE GLOW", "PIP CAMERA"
        };
        vals[0] = sys_display_modes() > 1u
                      ? mode_names[g_front.display_mode % SYS_DISPLAY_MODES]
                      : "320X240 (4MB)";
        vals[1] = g_d64_opts.widescreen ? "16:9" : "4:3";
        vals[2] = g_d64_opts.tex_filter ? "BILINEAR" : "POINT";
        vals[3] = vi_names[g_d64_opts.vi_filter % 3u];
        vals[4] = dither_names[g_d64_opts.rdp_dither % 3u];
        vals[5] = g_d64_opts.rdp_aa ? "REDUCED" : "OFF";
        vals[6] = g_d64_opts.fog_on ? "ON" : "OFF";
        vals[7] = g_d64_opts.decals_on ? "ON" : "OFF";
        vals[8] = g_d64_opts.emissive_on ? "ON" : "OFF";
        vals[9] = pip_names[g_d64_opts.pip_mode % 3u];

        d64_font_draw_centered(160, 58, 1, 0xff41u, "VIDEO & RENDER");
        d64_gpu_2d_fill(96, 68, 128, 1, 0xff41u);
        d64_gpu_2d_fill(97, 69, 128, 1, 0x0001u);

        for (unsigned i = 0u; i < 10u; ++i) {
            int y = 74 + (int)i * 13;
            d64_snprintf(row_buf, sizeof(row_buf),
                         g_front.sub_cursor == i ? "< %s: %s >" : "%s: %s",
                         labels[i], vals[i]);
            d64_font_draw_centered(160, y, 1, g_front.sub_cursor == i ? sel_col : unsel_col, row_buf);
        }
        d64_font_draw_centered(160, 216, 1, 0x8c71u, "L/R/A: CHANGE   B: BACK");
    } else if (g_front.screen == D64_FRONT_CONTROLS) {
        draw_slim_frame(24, 32, 272, 168, 0x7bdfu);
        d64_font_draw_centered(160, 42, 1, 0xff41u, "N64 6-DOF CONTROLS");
        d64_gpu_2d_fill(64, 54, 192, 1, 0xff41u);
        d64_font_draw_shadow(38, 64,  1, 0x2fe9u, "STICK        PITCH / YAW");
        d64_font_draw_shadow(38, 78,  1, 0xce79u, "A / B        THRUST FWD / REV");
        d64_font_draw_shadow(38, 92,  1, 0xce79u, "C-BUTTONS    STRAFE L/R/U/D");
        d64_font_draw_shadow(38, 106, 1, 0xffe1u, "Z TRIGGER    FIRE PRIMARY");
        d64_font_draw_shadow(38, 120, 1, 0xffe1u, "R BUMPER     FIRE MISSILE");
        d64_font_draw_shadow(38, 134, 1, 0x07ffu, "D-PAD L/R    PRIMARY WEAPON");
        d64_font_draw_shadow(38, 148, 1, 0x07ffu, "D-PAD U/D    SECONDARY WEAPON");
        d64_font_draw_shadow(38, 162, 1, 0xce79u, "L / START    BANK ROLL / PAUSE");
        d64_font_draw_centered(160, 214, 1, sel_col, "PRESS A OR B");
    } else if (g_front.screen == D64_FRONT_TALLY) {
        const d64_tally_t *t = &g_front.tally;
        uint32_t secs = t->ticks / D64_TICK_HZ;
        uint32_t main_cnt = front_main_level_count();
        const char *lname = front_level_name(t->level_index);
        draw_slim_frame(28, 30, 264, 178, 0xff41u);
        if ((uint32_t)t->level_index >= main_cnt) {
            d64_snprintf(row_buf, sizeof(row_buf), "SECRET LEVEL %u COMPLETED!",
                         (unsigned)((uint32_t)t->level_index - main_cnt + 1u));
        } else {
            d64_snprintf(row_buf, sizeof(row_buf), "LEVEL %u COMPLETED!", (unsigned)(t->level_index + 1u));
        }
        d64_font_draw_centered(160, 40, 1, 0xffe1u, row_buf);
        if (lname)
            d64_font_draw_centered(160, 54, 1, 0x07ffu, lname);
        d64_gpu_2d_fill(54, 66, 212, 1, 0x7bdfu);
        d64_snprintf(row_buf, sizeof(row_buf), "MISSION TIME:    %lu:%02lu",
                     (unsigned long)(secs / 60u), (unsigned long)(secs % 60u));
        d64_font_draw_shadow(46, 74, 1, 0xce79u, row_buf);
        d64_snprintf(row_buf, sizeof(row_buf), "ROBOTS DESTROYED: %u / %u",
                     (unsigned)t->robots_killed, (unsigned)t->robots_total);
        d64_font_draw_shadow(46, 88, 1, 0xce79u, row_buf);
        d64_snprintf(row_buf, sizeof(row_buf), "HOSTAGES RESCUED: %u / %u",
                     (unsigned)t->hostages_rescued, (unsigned)t->hostages_total);
        d64_font_draw_shadow(46, 102, 1, 0x2fe9u, row_buf);
        d64_snprintf(row_buf, sizeof(row_buf), "SHIELD/ENERGY BONUS: +%lu",
                     (unsigned long)t->bonus_score);
        d64_font_draw_shadow(46, 116, 1, 0xffe1u, row_buf);
        d64_snprintf(row_buf, sizeof(row_buf), "TOTAL SCORE:     %lu",
                     (unsigned long)t->score_after);
        d64_font_draw_shadow(46, 134, 1, 0xffffu, row_buf);
        if (g_front.tally_unlocked_new) {
            d64_snprintf(row_buf, sizeof(row_buf), "LEVEL %u UNLOCKED - SAVED!",
                         (unsigned)(t->level_index + 2u));
            d64_font_draw_centered(160, 156, 1, 0x2fe9u, row_buf);
        } else {
            d64_font_draw_centered(160, 156, 1, 0x2fe9u, "PROGRESS SAVED");
        }
        d64_font_draw_centered(160, 184, 1, sel_col,
                               g_front.tally_secret_exit ? "PRESS A FOR SECRET LEVEL" : "PRESS A FOR NEXT LEVEL");
    } else if (g_front.screen == D64_FRONT_GAMEOVER) {
        draw_slim_frame(72, 70, 176, 98, 0xf801u);
        d64_font_draw_centered(160, 82, 1, 0xf801u, "MISSION FAILED");
        d64_gpu_2d_fill(96, 94, 128, 1, 0xf801u);
        d64_font_draw_centered(160, 112, 1, g_front.sub_cursor == 0 ? sel_col : unsel_col,
                               g_front.sub_cursor == 0 ? "> RETRY LEVEL <" : "RETRY LEVEL");
        d64_font_draw_centered(160, 134, 1, g_front.sub_cursor == 1 ? sel_col : unsel_col,
                               g_front.sub_cursor == 1 ? "> MAIN MENU <" : "MAIN MENU");
    }

    d64_gpu_frame_end(NULL);
}

uint32_t d64_unit_front(uint32_t arg)
{
    uint32_t op = arg >> 16;
    uint32_t val = arg & 0xffffu;
    switch (op) {
    case D64_FRONT_OP_INIT:
        front_init();
        return 0u;
    case D64_FRONT_OP_UPDATE:
        return front_update();
    case D64_FRONT_OP_DRAW:
        front_draw();
        return 0u;
    case D64_FRONT_OP_SETMODE:
        sys_display_set(val);
        g_front.display_mode = (uint8_t)sys_display_mode();
        g_front.brf_ver++;
        return 0u;
    case D64_FRONT_OP_TALLY:
        enter_tally();
        return 0u;
    case D64_FRONT_OP_GAMEOVER:
        enter_gameover();
        return 0u;
    case D64_FRONT_OP_NEXT_BRF:
        enter_next_briefing();
        return 0u;
    default:
        return 1u;
    }
}
