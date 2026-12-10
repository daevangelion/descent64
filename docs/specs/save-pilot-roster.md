# Behavioral Spec: Save System & Pilot Roster (32 KiB N64 SRAM)

**Scope:** Clean-room behavioral and binary format specification for persistent Pilot Roster management, level-unlock progression/replay, options persistence, and compact delta-encoded mid-level save/load slots backed by 32 KiB N64 cartridge SRAM (`sram256k`).

**Memory & Platform Constraints:**
- Zero post-boot heap allocations (`post_boot_allocations=0`). All save staging buffers (`5,120 B`, 16-byte aligned for PI DMA) and in-memory roster/summary structs live in static `.bss` or boot-allocated `state` pool.
- Strict C99 (`-std=c99`) across `engine/` and `game/`; `-std=gnu99` permitted only in `plat/n64/`.
- Canonical **big-endian** serialization for every multi-byte integer written to SRAM so host (`-m32` little-endian) and N64 (MIPS big-endian) produce and validate identical byte streams.
- All SRAM reads/writes use 16-byte-aligned RDRAM buffers and 4-byte-aligned offsets/lengths within `0x0000 .. 0x7FFF` (`32,768 B`).
- `Makefile` sets `LIBDRAGON_PREVIEW := 2` before `include $(N64_INST)/include/n64.mk` (to unlock `<sram.h>` cleanly with zero warnings under `-Werror`) and keeps `N64_ROM_SAVETYPE = sram256k`.

---

## 1. Platform Save Storage HAL (`engine/core/sys.h`)

Add four platform hooks to `engine/core/sys.h`:

```c
#define D64_SRAM_BYTES 32768u

int sys_save_init(void);                                    /* returns 1 if 32 KiB SRAM ready, 0 if absent */
int sys_save_present(void);                                 /* returns 1 if SRAM available, else 0 */
int sys_save_read(void *dst, uint32_t offset, uint32_t n);  /* 0 on success, -1 on error */
int sys_save_write(const void *src, uint32_t offset, uint32_t n); /* 0 on success, -1 on error */
```

- **N64 (`plat/n64/sys.c`)**:
  - Include `<sram.h>`.
  - `sys_save_init()`: calls `sram_init()` then `int sz = sram_detect();`. Marks SRAM present iff `sz >= (int)D64_SRAM_BYTES` (note: libdragon `sram_detect()` returns `0x8000` when 32 KiB SRAM responds and `0` or `< 0` when absent).
  - `sys_save_read()` / `sys_save_write()`: validate `present`, `n > 0`, `offset + n <= D64_SRAM_BYTES`, even `offset`/`n`, drain any pending cart DMA (`while (dma_active) (void)sys_read_poll();`), and invoke `sram_read(dst, offset, n)` / `sram_write(src, offset, n)`. Return `0` iff return value equals `(int)n`, else `-1`.
- **Host (`plat/host/sys.c`)**:
  - Backed by a `static uint8_t host_sram[D64_SRAM_BYTES] __attribute__((aligned(16)));` initialized to `0xFF` on boot (simulating uninitialized SRAM).
  - `sys_save_init()` returns `1`; `sys_save_present()` returns `1`; `sys_save_read()` / `sys_save_write()` range-check and `memcpy`.

---

## 2. SRAM Physical Layout (`32,768 B` Total)

| Region | SRAM Offset | Size | Purpose |
|---|---:|---:|---|
| Roster Copy A | `0x0000` | `1,024 B` | Double-buffered Pilot Roster + Options (Copy A) |
| Roster Copy B | `0x0400` | `1,024 B` | Double-buffered Pilot Roster + Options (Copy B) |
| Save Slot 0 | `0x0800` | `5,120 B` | Compact mid-level Save Slot 1 |
| Save Slot 1 | `0x1C00` | `5,120 B` | Compact mid-level Save Slot 2 |
| Save Slot 2 | `0x3000` | `5,120 B` | Compact mid-level Save Slot 3 |
| Save Slot 3 | `0x4400` | `5,120 B` | Compact mid-level Save Slot 4 |
| Save Slot 4 | `0x5800` | `5,120 B` | Compact mid-level Save Slot 5 |
| Reserved | `0x6C00` | `5,120 B` | Reserved headroom (unused, untouched) |

- **Integrity Check**: Standard IEEE 802.3 CRC32 (polynomial `0xEDB88320u`, initial `0xFFFFFFFFu`, final XOR `0xFFFFFFFFu`) computed across every byte of the record preceding the trailing `uint32_t crc32` field (bytes `0 .. size-5`).

---

## 3. Pilot Roster Format (`1,024 B` × 2 Ping-Pong Copies)

### Power-Loss-Safe Double-Buffering
- Copy A (`0x0000`) and Copy B (`0x0400`) store identical `1,024 B` schemas.
- On `d64_save_init()`:
  1. Read Copy A and Copy B; validate `magic == 0x44363450u` (`"D64P"`), `version == 1u`, and CRC32 for each independently.
  2. If both are valid, select the copy with the higher sequence number `seq` (using unsigned wrap-safe comparison `(int32_t)(seq_b - seq_a) > 0`).
  3. If only one copy is valid, select that copy.
  4. If neither copy is valid (fresh cartridge SRAM), initialize defaults in RAM:
     - `active_pilot = 0`, `seq = 1`, `music_on = 1`, `sfx_on = 1`, `invert_pitch = 0`, `display_mode = 0`.
     - Pilot 0: `used = 1`, `name = "PILOT 1"`, `difficulty = 1` (Rookie), `unlocked_mask = 0x00000001u` (Level 1 unlocked), `cleared_mask = 0`, `highest_level = 0`.
     - Pilots 1..3: `used = 0`.
     - Write the initialized roster to Copy A if SRAM is present.
- On every `d64_save_flush_roster()`:
  - Increment `seq` by 1.
  - Toggle target copy (`last_copy ^ 1`) so writes ALWAYS go to the older/inactive copy first, preserving the previous valid copy intact if power fails mid-write!

### Binary Schema (Big-Endian, `1,024 B`)
- **Header (`32 B`, offsets `0..31`)**:
  - `0..3`: `uint32_t magic` = `0x44363450u` (`"D64P"`)
  - `4..5`: `uint16_t version` = `1u`
  - `6`: `uint8_t active_pilot` (`0..3`)
  - `7`: `uint8_t opt_flags`:
    - `bit 0`: `music_on` (`1` = on)
    - `bit 1`: `sfx_on` (`1` = on)
    - `bit 2`: `invert_pitch` (`1` = inverted)
    - `bits 3..4`: `display_mode` (`0..2`)
  - `8..11`: `uint32_t seq`
  - `12..31`: `uint8_t reserved[20]` (`0`)
- **`4` Pilot Records (`4 × 240 B = 960 B`, offsets `32..991`)**:
  - `0..8`: `char name[9]` (up to 8 uppercase ASCII callsign chars + NUL)
  - `9`: `uint8_t used` (`0` = empty, `1` = occupied)
  - `10`: `uint8_t difficulty` (`0..4`)
  - `11`: `uint8_t highest_level` (`0..26`)
  - `12..15`: `uint32_t unlocked_mask` (bit `i` = level `i` unlocked for replay; bit `0` always forced to `1` when `used == 1`)
  - `16..19`: `uint32_t cleared_mask` (bit `i` = level `i` completed)
  - `20..23`: `uint32_t total_score`
  - `24..27`: `uint32_t total_kills`
  - `28..29`: `uint16_t total_hostages`
  - `30`: `uint8_t levels_cleared` (popcount of `cleared_mask`)
  - `31`: `uint8_t pad0`
  - **Campaign Carry Checkpoint (`24 B`, offsets `32..55`)**:
    - `32`: `uint8_t carry_valid` (`0` or `1`)
    - `33`: `uint8_t carry_level` (`0..26`)
    - `34`: `uint8_t lives`
    - `35`: `uint8_t primary_mask`
    - `36`: `uint8_t laser_level` (`1..4`)
    - `37`: `uint8_t quad_lasers` (`0..1`)
    - `38`: `uint8_t weapon` (`D64_WP_*`)
    - `39`: `uint8_t sec_weapon` (`D64_SEC_*`)
    - `40..44`: `uint8_t sec_ammo[5]`
    - `45`: `uint8_t pad1`
    - `46..47`: `uint16_t vulcan_ammo`
    - `48..49`: `int16_t shields`
    - `50..51`: `int16_t energy`
    - `52..55`: `uint32_t carry_score`
  - **Per-Level Best Records (`108 B`, offsets `56..163`, for `27` Descent 1 levels)**:
    - `56..109`: `uint16_t best_score_x100[27]` (best level score divided by `100`, saturated to `65535`)
    - `110..163`: `uint16_t best_time_sec[27]` (fastest clear time in whole seconds; `0` = not yet cleared, minimum `1` once cleared)
  - `164..239`: `uint8_t reserved[76]` (`0`)
- **Trailer (`32 B`, offsets `992..1023`)**:
  - `992..1019`: `uint8_t reserved[28]` (`0`)
  - `1020..1023`: `uint32_t crc32` over bytes `0..1019`.

### Progression & Replay Rules
- A newly created pilot starts with `unlocked_mask = 0x00000001u` (Level 1 unlocked), `cleared_mask = 0`, `highest_level = 0`, `difficulty = 1`.
- Upon completing level `lvl_idx` in Solo or 2P Co-op (`d64_save_record_level_clear()`):
  - `pilot->cleared_mask |= (1u << lvl_idx)` (for `lvl_idx < 32`).
  - `pilot->unlocked_mask |= (1u << lvl_idx)`.
  - If `lvl_idx + 1u < manifest->level_count` and `lvl_idx + 1u < 32u`:
    - `pilot->unlocked_mask |= (1u << (lvl_idx + 1u))`.
    - If `lvl_idx + 1u > pilot->highest_level`: `pilot->highest_level = (uint8_t)(lvl_idx + 1u)`.
  - Recompute `pilot->levels_cleared = popcount(pilot->cleared_mask)`.
  - Accumulate `pilot->total_kills += robots_killed`, `pilot->total_hostages += hostages_rescued`, and set `pilot->total_score = max(pilot->total_score, score_after)`.
  - If `lvl_idx < 27`:
    - Update `best_score_x100[lvl_idx]` if `score_after / 100` is higher.
    - Compute `sec = ticks / D64_TICK_HZ` (clamped `1..65535`); update `best_time_sec[lvl_idx]` if `0` or smaller.
  - Save campaign carry checkpoint (`carry_valid = 1`, `carry_level = lvl_idx + 1`, ship weapons/ammo/lives/shields/energy/score).
  - Persist immediately via `d64_save_flush_roster()`.
- In `1P CAMPAIGN` and `2P CO-OP SPLIT`, the Main Menu level selector cycles ONLY over levels where `(active_pilot->unlocked_mask & (1u << lvl)) != 0` (clamped to `0 .. manifest->level_count - 1`), allowing the player to replay any previously unlocked level at will!
- In `2P ANARCHY SPLIT`, all cooked levels `0 .. manifest->level_count - 1` remain freely selectable.

---

## 4. Compact Delta-Encoded Mid-Level Save Slots (`5 × 5,120 B`)

Rather than serializing the full `~270 KiB` runtime `d64_game_state_t`, each save slot stores **only live mutable delta state** against the static ROM `DLVL` level geometry (`<= 4,984 B` absolute worst-case even at `D64_MAX_ROBOTS=128`, `D64_MAX_ITEMS=192`, `D64_MAX_DOORS=160`, `D64_MAX_SEGS=900`, `2` players — guaranteed to fit inside `5,120 B` with zero truncation!).

### Slot Binary Schema (`5,120 B` Big-Endian)

1. **Fixed Slot Header (`64 B`, offsets `0..63`)**:
   - `0..3`: `uint32_t magic` = `0x44363453u` (`"D64S"`)
   - `4..5`: `uint16_t version` = `1u`
   - `6`: `uint8_t pilot_idx` (`0..3`)
   - `7`: `uint8_t level_index` (`0..31`)
   - `8`: `uint8_t difficulty` (`0..4`)
   - `9`: `uint8_t mp_mode` (`0=Solo`, `1=Co-op`)
   - `10`: `uint8_t player_count` (`1..2`)
   - `11`: `uint8_t state_flags` (`bit 0 = reactor_destroyed`, `bit 1 = has_reactor`, `bit 2 = has_boss`)
   - `12..15`: `uint32_t tick`
   - `16..19`: `uint32_t countdown_ticks`
   - `20..23`: `uint32_t panel_broken_mask`
   - `24..25`: `uint16_t robots_total`
   - `26..27`: `uint16_t robots_destroyed`
   - `28..29`: `uint16_t hostages_total`
   - `30..31`: `uint16_t hostages_rescued`
   - `32..33`: `uint16_t n_robots_saved` (count of `active == 1` robots serialized, `<= 128`)
   - `34..35`: `uint16_t n_items_saved` (count of `active == 1` items serialized, `<= 192`)
   - `36..37`: `uint16_t n_doors_saved` (`<= 160`)
   - `38`: `uint8_t n_matcens_saved` (`<= 8`)
   - `39`: `uint8_t pad0`
   - `40..43`: `uint32_t summary_score` (`players[0].score`, cached for fast menu display)
   - `44..45`: `int16_t summary_shields` (`players[0].shields`, cached for fast menu display)
   - `46..47`: `uint16_t payload_bytes` (total serialized byte length from `0` through end of variable sections)
   - `48..56`: `char pilot_name[9]` (cached callsign at time of save)
   - `57..63`: `uint8_t reserved[7]` (`0`)

2. **Players Section (`player_count × 80 B`, `80` or `160 B`)**:
   Per player (`80 B` big-endian):
   - `0..11`: `int32_t pos[3]` (exact Q16.16)
   - `12..23`: `int32_t vel[3]` (exact Q16.16)
   - `24..41`: `int16_t orient_q14[9]` (`r.x..f.z`, quantized `val >> 2`, restored as `(d64_fix)q14 << 2` followed by `d64_mat3_orthonormalize`)
   - `42..43`: `uint16_t seg`
   - `44..45`: `int16_t shields`
   - `46..47`: `int16_t energy`
   - `48..49`: `uint16_t invuln_ticks`
   - `50..51`: `uint16_t cloak_ticks`
   - `52..53`: `uint16_t kills`
   - `54..55`: `uint16_t deaths`
   - `56..57`: `uint16_t vulcan_ammo`
   - `58`: `uint8_t alive`
   - `59`: `uint8_t lives`
   - `60`: `uint8_t team`
   - `61`: `uint8_t keys`
   - `62`: `uint8_t weapon`
   - `63`: `uint8_t primary_mask`
   - `64`: `uint8_t laser_level`
   - `65`: `uint8_t quad_lasers`
   - `66`: `uint8_t sec_weapon`
   - `67..71`: `uint8_t sec_ammo[5]`
   - `72`: `uint8_t hostages_rescued`
   - `73..75`: `uint8_t pad[3]`
   - `76..79`: `uint32_t score`

3. **Automap Visited Segments (`116 B`)**:
   - `0..112`: `uint8_t visited_segs[(D64_MAX_SEGS + 7u) / 8u]` (`113 B` for `900` segments)
   - `113..115`: `uint8_t pad[3]` (`0`)

4. **Active Robots Section (`n_robots_saved × 16 B`, max `2,048 B`)**:
   Serialize ONLY robots with `active == 1`. Per robot (`16 B` big-endian):
   - `0`: `uint8_t type` (RDL robot ID)
   - `1`: `uint8_t flags`:
     - `bit 0`: `1` if `ent_type == D64_ENT_REACTOR`, else `0` (`D64_ENT_ROBOT`)
     - `bit 1`: `is_boss`
     - `bit 2`: `still_guard`
     - `bit 3`: `explicit_contains`
     - `bits 4..5`: `cloak_type` (`0..2`)
     - `bits 6..7`: `drop_kind` (`0` = none, `1` = `D64_ENT_POWERUP`, `2` = `D64_ENT_ROBOT`)
   - `2..3`: `uint16_t seg`
   - `4..5`: `int16_t hp`
   - `6..11`: `int16_t pos_q2[3]` (Q13.2 quantized: clamp `pos >> 14` to `[-32768, 32767]`, range `±8191.75` u at `0.25` u resolution; restored as `(d64_fix)pos_q2 << 14`)
   - `12..14`: `int8_t fwd_q7[3]` (Q0.7 unit vector: clamp `fwd >> 9` to `[-127, 127]`; restored as `(d64_fix)fwd_q7 << 9` then `d64_vec3_norm`)
   - `15`: `uint8_t drop_id_cnt`: `bits 0..5 = contains_id & 0x3Fu`, `bits 6..7 = (contains_count > 3 ? 3 : contains_count)`
   - **Restore behavior**: Call `init_robot_from_def()` with the unpacked `ent_type`, `type`, `still_guard` flag (`0x80` if set), explicit drop fields (when `explicit_contains == 1`), `seg`, `pos`, `fwd`, then overwrite `hp` (without clamping below current HP, preserving damaged robots) and `cloak_type`, and ensure `active = 1`.

5. **Active Items Section (`n_items_saved × 10 B`, max `1,920 B`)**:
   Serialize ONLY items with `active == 1`. Per item (`10 B` big-endian):
   - `0..1`: `uint16_t seg`
   - `2`: `uint8_t ent_type` (`D64_ENT_POWERUP` or `D64_ENT_HOSTAGE`)
   - `3`: `uint8_t id`
   - `4..9`: `int16_t pos_q2[3]` (Q13.2 quantized `pos >> 14`, restored as `(d64_fix)pos_q2 << 14`)
   - **Restore behavior**: Set `active = 1`, `seg`, `ent_type`, `id`, `kind = classify_item_kind(ent_type, id)`, `pos`, `vel = {0, 0, 0}`.

6. **Doors / Walls / Triggers Mutable State (`n_doors_saved × 4 B`, max `640 B`)**:
   Per door `0 .. n_doors_saved - 1` (`4 B` big-endian, overlaid onto static `DLVL` door geometry created by `d64_game_start_match`):
   - `0`: `uint8_t packed_state`:
     - `bits 0..1`: `state` (`0=closed, 1=opening, 2=open, 3=closing`)
     - `bit 2`: `trig_fired` (`0` or `1`)
     - `bits 3..7`: `open_frac` (`0..30`, clamped to `31`)
   - `1`: `uint8_t key_flags`
   - `2..3`: `int16_t hp`
   - **Restore behavior**: Overlay `state`, `trig_fired`, `open_frac`, `key_flags`, `hp`. If `state == 2` and `(key_flags & D64_DOOR_FLAG_AUTO)`, set `close_timer = 150u` so saved-open auto-doors still close cleanly.

7. **Matcens Section (`n_matcens_saved × 4 B`, max `32 B`)**:
   Per matcen `0 .. n_matcens_saved - 1` (`4 B` big-endian):
   - `0`: `uint8_t active`
   - `1`: `uint8_t remaining`
   - `2..3`: `uint16_t timer`

8. **Zero-Padding & Trailing CRC32**:
   - Zero-fill bytes `payload_bytes .. 5115`.
   - `5116..5119`: `uint32_t crc32` over bytes `0..5115`.

### Transient State Cleared on Load
- Active projectiles (`shots[]`), explosions (`fx[]`), tumbling debris (`debris[]`), screen shake, and exit sequence (`exit_seq_active`) are NOT saved and remain cleared on load.
- Mid-level saving is disallowed (UI shows `"CANNOT SAVE NOW"`) during `exit_seq_active`, `level_complete`, `game_over`, or `D64_MODE_ANARCHY`.

---

## 5. Public Save API (`include/d64/save.h` & `engine/save/save.c`)

```c
#define D64_SAVE_MAX_PILOTS 4u
#define D64_SAVE_MAX_SLOTS  5u
#define D64_SAVE_MAX_LEVELS 27u
#define D64_PILOT_NAME_LEN  8u
```

- `void d64_save_init(void)`: initializes platform SRAM, loads & validates ping-pong Pilot Roster (creating default `"PILOT 1"` if blank), applies saved `g_d64_opts`, and scans all 5 save slot headers into RAM cache.
- `int d64_save_available(void)`: returns `sys_save_present()`.
- `const d64_pilot_t *d64_save_pilot(uint8_t idx)` / `const d64_pilot_t *d64_save_active_pilot(void)` / `uint8_t d64_save_active_pilot_idx(void)`.
- `int d64_save_select_pilot(uint8_t idx)`: selects occupied pilot `idx` and flushes roster to SRAM.
- `int d64_save_create_or_rename_pilot(uint8_t idx, const char *name)`: creates (with Level 1 unlocked) or renames pilot `idx`, sets active, flushes roster.
- `int d64_save_delete_pilot(uint8_t idx)`: clears pilot `idx`; if active or no occupied pilots remain, picks another occupied pilot or recreates `"PILOT 1"` at slot 0; flushes roster.
- `int d64_save_pilot_level_unlocked(const d64_pilot_t *p, uint8_t level_index)`: returns `1` iff level `level_index` is unlocked (`level_index == 0` or `(p->unlocked_mask & (1u << level_index)) != 0`).
- `void d64_save_sync_options(uint8_t display_mode)`: writes current `g_d64_opts` + `display_mode` + active pilot's `difficulty` into roster and flushes to SRAM.
- `uint8_t d64_save_saved_display_mode(void)`: returns persisted `display_mode` (`0..2`).
- `int d64_save_record_level_clear(uint8_t level_index, uint32_t score, uint16_t kills, uint16_t hostages, uint32_t ticks, const d64_ship_t *carry_ship, uint32_t max_levels)`: updates unlocks/bests/stats/carry and flushes roster; returns `1` if a new level was unlocked, `0` otherwise.
- `const d64_save_slot_info_t *d64_save_slot_info(uint8_t slot)`: returns cached lightweight slot metadata (`valid`, `pilot_idx`, `level_index`, `difficulty`, `mp_mode`, `player_count`, `summary_score`, `summary_shields`, `pilot_name[9]`).
- `int d64_save_write_slot(uint8_t slot, const d64_level_view_t *lvl, const d64_game_state_t *gs)`: packs compact delta save (`<= 5,120 B`), writes SRAM slot, updates cached metadata. Returns `0` on success, `< 0` on error.
- `int d64_save_read_slot_meta(uint8_t slot, d64_save_slot_info_t *out)` and `int d64_save_load_slot(uint8_t slot, const d64_level_view_t *lvl)`: validates SRAM slot CRC32 and unpacks into active `d64_game_state_t` (caller loads `lvl = info->level_index` first!).
- Helper hooks in `game/game.c` (`include/d64/game.h`):
  - `int d64_game_save_pack(const d64_level_view_t *lvl, const d64_game_state_t *st, uint8_t *buf, uint32_t cap, uint32_t *out_len)`
  - `int d64_game_save_unpack(const d64_level_view_t *lvl, const uint8_t *buf, uint32_t len)`

---

## 6. Selftest Gate (`selftest-save` in `engine/core/app.c`)

`run_selftest()` MUST execute `verify_save_and_roster(lvl)` and include its pass result in `SELFTEST PASS`:
1. Confirm `d64_save_available() == 1` (verifies `sram_detect()` returns 32 KiB in `ares` and host).
2. Create pilot `"VIPER"` in slot 1, record Level 0 clear (`score=12500, kills=15, hostages=2, ticks=1800`) -> verify `unlocked_mask == 0x03u` (Levels 1 & 2 unlocked!), `cleared_mask == 0x01u`, `best_score_x100[0] == 125u`, `best_time_sec[0] == 60u`.
3. Toggle `g_d64_opts.invert_pitch = 1`, sync options to SRAM, corrupt the newest ping-pong copy's last byte (CRC32) in SRAM -> re-run `d64_save_init()` -> verify automatic power-loss recovery from the intact prior ping-pong copy!
4. Restore clean pilot `"VIPER"` + sync, reload via `d64_save_init()` -> verify `"VIPER"`, `unlocked_mask == 0x03u`, and `invert_pitch == 1` survive full SRAM reload bit-for-bit!
5. Mid-level save/load round-trip on Level 1 (`lvl`):
   - Modify player 0 position, shields (`73`), energy (`142`), keys (`D64_KEY_BLUE`), `primary_mask` (`Laser + Plasma`), `weapon = D64_WP_PLASMA`, `score = 9876`, break panel bit 0 (`panel_broken_mask |= 1u`), open door 0 (`state = 2, open_frac = 30`), damage robot 0 (`hp = 7`) and deactivate robot 1 (`active = 0`), deactivate item 0 (`active = 0`).
   - Save to Slot 0 via `d64_save_write_slot(0, lvl, gs)`.
   - Reset game state completely via `d64_game_start(lvl, 1u, 1u, 0u)`.
   - Load Slot 0 via `d64_save_load_slot(0, lvl)`.
   - Assert exact restoration of: `players[0].pos`, `shields == 73`, `energy == 142`, `keys == D64_KEY_BLUE`, `weapon == D64_WP_PLASMA`, `score == 9876`, `(panel_broken_mask & 1u) != 0u`, door 0 open (`state == 2 && open_frac == 30`), active robot count reduced, damaged robot HP (`7`), and active item count reduced!
6. Reset `g_d64_opts` back to defaults (`music_on=1, sfx_on=1, invert_pitch=0`) and log:
   `selftest-save: PASS (sram=1 roster=1 failover=1 slot_bytes=... roundtrip=1)`
