# Binary Format Spec: Descent 2 HAM, Planet PIGs, DSND & Mission Data

**Scope:** Clean-room binary format and cooking specification for Descent 2 v1.1 retail assets (`DESCENT2.HOG`, `DESCENT2.HAM`, `DESCENT2.S11`, and the 6 planet `.PIG` texture packs `GROUPA.PIG`, `WATER.PIG`, `FIRE.PIG`, `ICE.PIG`, `ALIEN1.PIG`, `ALIEN2.PIG`), plus `D64F` packing rules for `D64_GAME_FLAG_D2`. Provenance tags follow `docs/PROVENANCE.md` (`[data]`, `[spec]`).

---

## 1. Asset Directory Detection (`tools/cook/`)

`[spec]` When cooking from a data directory (`data_dir`):
1. If `DESCENT2.HOG` (case-insensitive) AND `DESCENT2.HAM` exist in `data_dir`, select **Descent 2 Registered** mode (`D64_EDITION_D2_REG = 3`, manifest `flags |= D64_GAME_FLAG_D2`).
2. Otherwise fall back to existing Descent 1 Registered / Shareware / Synth detection (`DESCENT.HOG` + `DESCENT.PIG`).
3. Auxiliary Descent 2 files searched case-insensitively in `data_dir`:
   - `DESCENT2.HAM` (required) — compiled game tables and POF meshes.
   - `DESCENT2.S11` (preferred, 11,025 Hz unsigned 8-bit mono PCM; optional fallback `DESCENT2.S22` downsampled 2:1) — sound effects.
   - Planet texture packs: `GROUPA.PIG`, `WATER.PIG`, `FIRE.PIG`, `ICE.PIG`, `ALIEN1.PIG`, `ALIEN2.PIG` (matched from each `.RL2` level's palette name `<NAME>.256` -> `<NAME>.PIG`; `GROUPA.PIG` is the default fallback and supplies shared object/sprite textures).

---

## 2. `DESCENT2.HOG` Container & `d2.mn2` Mission Order

`[data]` `DESCENT2.HOG` uses the exact same `"DHF"` HOG container format documented in `docs/formats/hog-pig-txb.md` (97 lumps in v1.1):
- `d2.mn2`: ASCII text mission file listing `num_levels = 24` main `.rl2` filenames in campaign order (`d2leva-1.rl2`..`d2leva-4.rl2`, `d2levb-1.rl2`..`d2levb-4.rl2`, ..., `d2levf-1.rl2`..`d2levf-4.rl2`) followed by `num_secrets = 6` (`d2leva-s.rl2,1` .. `d2levf-s.rl2,21`).
  - `[spec]` Phase 1 cooks the 24 main levels in `d2.mn2` order (indices `0..23`), matching filenames case-insensitively against `DESCENT2.HOG` lumps.
- Palettes (`.256`, 768-byte 6-bit RGB VGA palettes, scale `0..63 -> 0..255`):
  - `groupa.256`, `water.256`, `fire.256`, `ice.256`, `alien1.256`, `alien2.256`, `default.256`, `credits.256`.
- Music (`.hmp` HMIMIDIP, same format as `docs/formats/hmp-midi.md`):
  - `descent.hmp`, `briefing.hmp`, `credits.hmp`, `game01.hmp`..`game04.hmp` (7 songs).
- UI Backdrops (`.pcx`):
  - `descent.pcx`, `menu.pcx`, `end01.pcx`, `scores.pcx`, `map.pcx`, `stars.pcx`, `statback.pcx` (320×200; `*b.pcx` variants are 640×480 and skipped for stock 320×200 UI slots).
- Text/Briefings (`.txb`, same XOR-rotate cipher as `docs/formats/hog-pig-txb.md`):
  - `intro.txb`, `robot.txb`, `end.txb`, `credits.txb`, `descent.txb`, `help.txb`.

---

## 3. `DESCENT2.HAM` (`HAM!` v3) Binary Layout

`[data]` Little-endian sequential binary file (1,307,598 bytes in v1.1):

| Order | Field / Section | Exact Binary Layout |
|---|---|---|
| 1 | Header (8 B) | `char sig[4] = "HAM!"`, `uint32_t version = 3` (if `version < 3`, extra `uint32_t sound_offset` follows) |
| 2 | Wall Textures | `uint32_t n_textures` (`910`); `uint16_t textures[n_textures]` (1-based `PPIG` bitmap indices); `tmap_info[n_textures]` (**20 bytes each**, see §3.1) |
| 3 | Sound Map | `uint32_t n_sounds` (`254`); `uint8_t sounds[n_sounds]`; `uint8_t alt_sounds[n_sounds]` (maps logical sound ID -> `DSND` sample index, `0xFF` = none) |
| 4 | VClips | `uint32_t n_vclips` (`107`); `vclip[n_vclips]` (**82 bytes each**: `int32_t play_time`, `int32_t num_frames`, `int32_t frame_time`, `int32_t flags`, `int16_t sound_num`, `uint16_t frames[30]`, `int32_t light_value`) |
| 5 | EClips | `uint32_t n_eclips` (`105`); `eclip[n_eclips]` (**130 bytes each**: identical to D1 `eclip`: embedded 82 B `vclip` + `int32_t time_left`, `int32_t frame_count`, `int16_t changing_wall_texture`, `int16_t changing_object_texture`, `int32_t flags`, `int32_t crit_clip`, `int32_t dest_bm_num`, `int32_t dest_vclip`, `int32_t dest_eclip`, `int32_t dest_size`, `int32_t sound_num`, `int32_t segnum`, `int32_t sidenum`) |
| 6 | WClips (Doors) | `uint32_t n_wclips` (`51`); `wclip[n_wclips]` (**126 bytes each**: `int32_t play_time`, `int16_t num_frames`, `uint16_t frames[50]` (100 B, `MAX_CLIP_FRAMES=50` in D2 vs 20 in D1), `int16_t open_sound`, `int16_t close_sound`, `int16_t flags`, `char filename[13]`, `uint8_t pad`) |
| 7 | Robots | `uint32_t n_robots` (`66`); `d2_robot_info[n_robots]` (**480 bytes each**, see §3.2) |
| 8 | Robot Joints | `uint32_t n_joints` (`1145`); `jointpos[n_joints]` (**8 bytes each**: `int16_t jointnum`, `int16_t p, b, h`) |
| 9 | Weapons | `uint32_t n_weapons` (`62`); `d2_weapon_info[n_weapons]` (**125 bytes each** on v3, see §3.3) |
| 10 | Powerups | `uint32_t n_powerups` (`48`); `powerup_info[n_powerups]` (**16 bytes each**: `int32_t vclip_num`, `int32_t hit_sound`, `int32_t size`, `int32_t light`) |
| 11 | Polygon Models | `uint32_t n_models` (`166`); `polymodel_hdr[n_models]` (**734 bytes each**, exact same layout as D1 `polymodel` in `docs/formats/pof-sprites-tables.md`); followed sequentially by `model_data[0..n_models-1]` (`model_data_size` bytes each, same POF opcode stream as D1!); followed by `int32_t dying_models[n_models]` and `int32_t dead_models[n_models]` |
| 12 | Gauges | `uint32_t n_gauges` (`100`); `uint16_t gauges[n_gauges]`; `uint16_t gauges_hires[n_gauges]` |
| 13 | ObjBitmaps | `uint32_t n_obj_bitmaps` (`600`); `uint16_t obj_bitmaps[n_obj_bitmaps]` (1-based `PPIG` indices); `int16_t obj_bitmap_ptrs[n_obj_bitmaps]` (maps `first_texture + tex_id` -> index into `obj_bitmaps[]`) |
| 14 | Player Ship | `player_ship` (**132 bytes**: `int32_t model_num` (`108`), `int32_t expl_vclip`, `int32_t mass, drag, max_thrust, reverse_thrust, brakes, wiggle, max_rotthrust`, `int32_t gun_points[8][3]`) |
| 15 | Cockpits | `uint32_t n_cockpits` (`6`); `uint16_t cockpit_bitmaps[n_cockpits]` |
| 16 | Multi Bitmap | `int32_t first_multi_bitmap_num` (`445`) |
| 17 | Reactors | `uint32_t n_reactors` (`7`); `d2_reactor[n_reactors]` (**200 bytes each**: `int32_t model_num`, `uint32_t n_guns`, `int32_t gun_points[8][3]`, `int32_t gun_dirs[8][3]`; v1.1 models = `93, 95, 97, 99, 101, 103, 105`) |
| 18 | Marker Model | `int32_t marker_model_num` (`107`) |
| 19 | Bitmap Xlat | Remaining `uint16_t` array to EOF (`2600` entries = 5,200 bytes) |

### 3.1 Descent 2 `tmap_info` (20 bytes)
`[data]`
- `+0`: `uint8_t flags` (`0x01=LAVA`, `0x02=WATER`, `0x04=FORCE_FIELD`, `0x08=GOAL_BLUE`, `0x10=GOAL_RED`, `0x20=GOAL_HOARD`)
- `+1..3`: 3 pad bytes
- `+4`: `int32_t lighting` (Q16.16)
- `+8`: `int32_t damage` (Q16.16)
- `+12`: `int16_t eclip_num` (`-1` = none)
- `+14`: `int16_t destroyed` (replacement `tmap` index when shot, `-1` = none)
- `+16`: `int16_t slide_u`, `+18`: `int16_t slide_v` (Q8.8 texel scroll velocity)

### 3.2 Descent 2 `robot_info` (480 bytes)
`[data]` Verified with trailing `0x0000ABCD` sentinel on all 66 entries in `DESCENT2.HAM`:
- `+0`: `int32_t model_num`
- `+4`: `int32_t gun_points[8][3]` (96 B)
- `+100`: `uint8_t gun_submodels[8]`
- `+108`: `int16_t exp1_vclip`, `+110`: `int16_t exp1_sound`, `+112`: `int16_t exp2_vclip`, `+114`: `int16_t exp2_sound`
- `+116`: `uint8_t weapon_type`, `+117`: `uint8_t weapon_type2`, `+118`: `uint8_t n_guns`
- `+119`: `uint8_t contains_id`, `+120`: `uint8_t contains_count`, `+121`: `uint8_t contains_prob`, `+122`: `uint8_t contains_type`
- `+123`: `uint8_t kamikaze`, `+124`: `int16_t score_value`, `+126`: `uint8_t badass`, `+127`: `uint8_t energy_drain`
- `+128`: `int32_t lighting`, `+132`: `int32_t strength` (Q16.16 HP), `+136`: `int32_t mass`, `+140`: `int32_t drag`
- `+144`: `int32_t field_of_view[5]` (20 B)
- `+164`: `int32_t firing_wait[5]` (20 B)
- `+184`: `int32_t firing_wait2[5]` (20 B)
- `+204`: `int32_t turn_time[5]` (20 B)
- `+224`: `int32_t max_speed[5]` (20 B)
- `+244`: `int32_t circle_distance[5]` (20 B)
- `+264`: `uint8_t rapidfire_count[5]` (5 B)
- `+269`: `uint8_t evade_speed[5]` (5 B)
- `+274`: `uint8_t cloak_type`, `+275`: `uint8_t attack_type`
- `+276`: `uint8_t see_sound`, `+277`: `uint8_t attack_sound`, `+278`: `uint8_t claw_sound`, `+279`: `uint8_t taunt_sound`
- `+280`: `uint8_t boss_flag` (`0`=normal, `1,2`=D1 bosses, `21..26`=D2 planet bosses)
- `+281`: `uint8_t companion` (`1` = Guide-Bot, robot ID `33`), `+282`: `uint8_t smart_blobs`, `+283`: `uint8_t energy_blobs`
- `+284`: `uint8_t thief` (`1` = Thief-Bot, robot ID `42`), `+285`: `uint8_t pursuit`, `+286`: `uint8_t lightcast`, `+287`: `uint8_t death_roll`
- `+288`: `uint8_t flags`, `+289..291`: 3 pad bytes
- `+292`: `uint8_t deathroll_sound`, `+293`: `uint8_t glow`, `+294`: `uint8_t behavior`, `+295`: `uint8_t aim`
- `+296`: `jointlist anim_states[9][5]` (45 × 4 B = 180 B)
- `+476`: `uint32_t sentinel == 0x0000ABCD`

### 3.3 Descent 2 `weapon_info` v3 (125 bytes)
`[data]`
- `+0`: `uint8_t render_type`, `+1`: `uint8_t persistent`, `+2`: `int16_t model_num`, `+4`: `int16_t model_num_inner`
- `+6`: `uint8_t flash_vclip`, `+7`: `uint8_t robot_hit_vclip`, `+8`: `int16_t flash_sound`, `+10`: `uint8_t wall_hit_vclip`, `+11`: `uint8_t fire_count`
- `+12`: `int16_t robot_hit_sound`, `+14`: `uint8_t ammo_usage`, `+15`: `uint8_t weapon_vclip`, `+16`: `int16_t wall_hit_sound`
- `+18`: `uint8_t destroyable`, `+19`: `uint8_t matter`, `+20`: `uint8_t bounce`, `+21`: `uint8_t homing_flag`
- `+22`: `uint8_t speedvar`, `+23`: `uint8_t flags`, `+24`: `int8_t flash`, `+25`: `uint8_t afterburner_size`
- `+26`: `uint8_t children`, `+27`: `int32_t energy_usage`, `+31`: `int32_t fire_wait`
- `+35`: `int32_t multi_damage_scale`, `+39`: `uint16_t bitmap_index`
- `+41`: `int32_t blob_size`, `+45`: `int32_t flash_size`, `+49`: `int32_t impact_size`
- `+53`: `int32_t strength[5]` (20 B), `+73`: `int32_t speed[5]` (20 B)
- `+93`: `int32_t mass`, `+97`: `int32_t drag`, `+101`: `int32_t thrust`, `+105`: `int32_t po_len_to_width_ratio`
- `+109`: `int32_t light`, `+113`: `int32_t lifetime`, `+117`: `int32_t damage_radius`, `+121`: `uint16_t picture`, `+123`: `uint16_t hires_picture`

---

## 4. Planet `.PIG` (`PPIG` v2) & `DESCENT2.S11` (`DSND` v1)

### 4.1 `PPIG` v2 (`GROUPA.PIG`, `WATER.PIG`, `FIRE.PIG`, `ICE.PIG`, `ALIEN1.PIG`, `ALIEN2.PIG`)
`[data]` Little-endian binary file:
- `+0`: `char sig[4] = "PPIG"`, `+4`: `uint32_t version = 2`, `+8`: `uint32_t n_bitmaps` (`2589`).
- `+12`: `n_bitmaps` × **18-byte** `d2_pig_bm_hdr`:
  - `+0`: `char name[8]`
  - `+8`: `uint8_t dflags` (`bits 0..5` = frame index, `0x40` = animated)
  - `+9`: `uint8_t width_lo`, `+10`: `uint8_t height_lo`, `+11`: `uint8_t wh_extra`:
    - `width  = width_lo  + ((wh_extra & 0x0F) << 8)`
    - `height = height_lo + ((wh_extra & 0xF0) << 4)`
  - `+12`: `uint8_t flags` (`0x01=TRANSPARENT`, `0x02=SUPER_TRANSPARENT`, `0x04=NO_LIGHTING`, `0x08=RLE`, `0x20=RLE_BIG` — 16-bit per-row RLE counts instead of 8-bit!)
  - `+13`: `uint8_t avg_color`
  - `+14`: `uint32_t offset` (relative to `data_start = 12 + n_bitmaps * 18`)
- `[data]` Bitmap indices in `HAM!` (`textures[]`, `vclips[].frames[]`, `obj_bitmaps[]`) are **1-based** (`idx = 1..n_bitmaps` maps to header `idx - 1`), identical to D1.
- `[data]` RLE decompression is identical to D1 `piggy` RLE (`docs/formats/hog-pig-txb.md`), except when `flags & 0x20` (`BM_FLAG_RLE_BIG`), the per-row compressed length table stores `uint16_t` LE entries (`height × 2` bytes) instead of `uint8_t` entries (`height` bytes).

### 4.2 `DSND` v1 (`DESCENT2.S11` / `DESCENT2.S22`)
`[data]` Little-endian binary file:
- `+0`: `char sig[4] = "DSND"`, `+4`: `uint32_t version = 1`, `+8`: `uint32_t n_sounds` (`183`).
- `+12`: `n_sounds` × **20-byte** `d2_snd_hdr`:
  - `+0`: `char name[8]`
  - `+8`: `uint32_t length` (uncompressed unsigned 8-bit mono PCM byte length)
  - `+12`: `uint32_t data_length`
  - `+16`: `uint32_t offset` (relative to `data_start = 12 + n_sounds * 20`)
- `[spec]` Logical sound IDs (`10, 11, 12, 31, 32, 33, 61, 62, 71, 81, 91, 94, 115, 160, ...`) map through `HAM!.sounds[id]` into `DESCENT2.S11` sample indices, then encode into the exact same 4-bit IMA-ADPCM `DSFX` bank used by D1.

---

## 5. `D64F` Packing & Stock 4 MiB N64 Budget for Descent 2

`[spec]` To run both Descent 1 and Descent 2 through one unified engine inside stock 4 MiB N64 RDRAM with zero runtime heap allocations:
1. **Shared Mesh Slots (`DMSH` v2, variable `count <= D64_MESH_MAX = 128`)**:
   - Slots `0..37` retain their exact canonical assignments (`0..23` = first 24 robot slots, `24` = default reactor, `25` = Pyro-GX ship, `26..37` = lasers/missiles/exit/fallback).
   - For Descent 2 (`D64_GAME_FLAG_D2`), extra robot models (for D2 robot IDs `24..65` referenced by any cooked level or matcen) and extra reactor models (reactors `1..6`) are appended at slots `38 .. count-1`. Unused robot IDs point to slot `0` or a compact fallback so only active D2 meshes (~40–50 models) consume `DMSH` space.
   - Every `d64_rob_def_t.mesh_id` stores its exact `DMSH` slot index (`0..count-1`), and `d64_entity_spawn_t` for `D64_ENT_REACTOR` encodes the reactor type (`0..6`) in `sub_id` so the renderer selects the matching reactor mesh (`D64_MESH_REACTOR` for `0`, or the cooked reactor slot for `1..6`).
2. **Robot Archetype Table (`DROB` v2, variable `count <= D64_ROB_MAX = 72`)**:
   - D1 cooks `count = 24`; D2 cooks `count = 66` directly from `DESCENT2.HAM` (`~4.4 KiB`).
   - Game logic (`game/game.c`) and rendering (`engine/render/render.c`) index `rb->defs[r->ent_sub]` up to `rb->hdr->count` (never clamping to 24), and treat any `def->boss_flag != 0` (including D2 boss flags `21..26`) as a boss robot.
3. **4 MiB RDRAM Pool Sizing (`include/d64/pools.def`)**:
   - Raise `state` pool from `352 KiB` to `544 KiB` (total static pools = `3,834 KiB / 4,096 KiB`, retaining `262 KiB` free headroom on stock 4 MiB).
   - Raise cooker `DMSH` byte cap from `196 KiB` to `352 KiB` and `DOBJ` cap from `64 KiB` to `128 KiB`.
4. **Per-Level Planet Textures (`DTEX`)**:
   - Each `.RL2` level reads its palette name (e.g., `WATER.256`), loads `<PAL>.256` from `DESCENT2.HOG` and `<PAL>.PIG` from `data_dir`, and cooks that level's `DTEX` wall/door/eclip textures straight into RGBA5551 / CI4. No runtime palette switching is needed on N64.
5. **D2 Powerup & Weapon Mapping (Phase 1 baseline)**:
   - D1 powerup IDs `0..25` are identical in D2 (`4=BLUE`, `5=RED`, `6=GOLD`, etc.).
   - D2 powerup IDs `28..45` (Gauss, Helix, Phoenix, Omega, Super Laser, Full Map, Converter, Ammo Rack, Afterburner, Headlight, Flash/Guided/SmartMine/Mercury/Earthshaker) cook their real D2 vclip sprites into `DSPR` or map cleanly to existing pickup slots in Phase 1 until Phase 2 adds full D2 weapon/system mechanics.
6. **D2 Briefings & UI**:
   - Cook `descent.pcx`, `menu.pcx`, `end01.pcx`, `scores.pcx`, `stars.pcx`, `map.pcx`, `statback.pcx` into `D64_FID_UI_BASE + slot` using `default.256` / `credits.256` (or embedded PCX 256-color palette when present).
   - Cook `intro.txb`, `robot.txb`, `credits.txb`, `end.txb` into `DBRF` pages.
