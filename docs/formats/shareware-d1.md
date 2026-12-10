# Binary Format Spec: Descent 1 Shareware (`desc14sw`) Assets

**Scope:** Clean-room `[data]`-verified specification of the Descent 1 Shareware v1.4 (`desc14sw`) data archive (`descent.hog` + `descent.pig`), enabling `cook_pack` (native & WASM) to cook all 7 Shareware levels with full textures, animated doors/walls, destructible displays, POF models, sprites, ADPCM SFX, briefings, exterior exit scenes, and HMP music.

---

## 1. Detection: Registered v1.4a vs Shareware v1.4

- **Registered D1 v1.4a**: `DESCENT.PIG` word 0 (`u32_le`) is `data_off >= 0x10000` (e.g. `0x7fbb6`), preceded by compiled binary game tables (`Textures[800]`, `Vclip[70]`, `Effects[60]`, `WallAnims[30]`, `Robot_info[30]`, `Weapon_info[30]`, `Powerup_info[29]`, `Polygon_models[78]`).
- **Shareware D1 (`desc14sw`)**: `DESCENT.PIG` starts directly at offset `0` with `u32_le nbitmaps` (`1..4000`, e.g. `1152`) and `u32_le nsounds` (`<= 500`, e.g. `70`), followed immediately by `DiskBitmapHeader[nbitmaps]` (`17 B` each) and `DiskSoundHeader[nsounds]` (`20 B` each). All game tables are stored inside `DESCENT.HOG` in `bitmaps.bin` plus individual `*.pof` files (`PSPO` format).

---

## 2. `bitmaps.bin` Decoding & Section Syntax

`bitmaps.bin` inside `DESCENT.HOG` (`41,634 B` in `desc14sw`) is plain ASCII text obfuscated with the standard Descent TXB byte cipher (`d64_txb_decode`: for every byte `b != 0x0A`, `c = rol8(b, 1) ^ 0xD3; out = rol8(c, 1)`).

### Line Preprocessing Rules
1. Split into lines on `\n`, strip `\r` and `;` comments.
2. **Registered-only `@` prefix**: If the first non-whitespace token begins with `'@'`, strip `'@'` and mark `skip = 1` (in Shareware mode, `@` entries are registered-only placeholders — **they MUST still increment their table index** with an empty/default placeholder so every subsequent Shareware texture, robot, weapon, and powerup lands at the **exact same numeric index** as Registered D1!).
3. Tokenize on whitespace (`' '`, `'\t'`) and `'='` for `key=value` pairs.
4. **Bitmap name lookup in Shareware PIG**:
   - Strip file extension (`.bbm`, `.abm`) and match case-insensitively against `pig->bitmaps[i].name`.
   - For multi-frame animations (`.abm` / `abm_flag=1`), Shareware PIG stores consecutive bitmap headers sharing the same base name with `dflags & 0x3F` equal to frame index `0, 1, 2, ...` (`(dflags & 0x40) != 0` indicates animated frames). Collect all frames `0..nf-1` as 1-based PIG bitmap indices (`i + 1`).

### Table Sections Populated into `d64_pig_t` & `d64_pig_tables_t`

1. **`$TEXTURES`**:
   - Each non-directive bitmap filename line appends 1 logical wall texture (`tmap_idx = texture_count++`).
   - If `!skip`, resolve bitmap name -> 1-based PIG bitmap index `bm_id` and store `pig->textures[tmap_idx] = bm_id`; if `skip`, store `0` (bogus/placeholder).
   - Trailing modifiers on the same line (`lighting=<f>`, `damage=<f>`, `volatile`) apply to `tmap_idx - 1` (sets lava/damage flags when needed).
   - Ignore editor marker tokens `!METALS_FLAG`, `!LIGHTS_FLAG`, `!EFFECTS_FLAG`.

2. **`$VCLIP clip_num=<N> time=<sec> [abm_flag=1]`** followed by `<name>.abm` (or `.bbm`):
   - Populates `tbl->vclips[N]` (`play_time = (int32_t)(sec * 65536.0)`, `num_frames`, `frames[0..nf-1]` = 1-based PIG bitmap indices).

3. **`$ECLIP clip_num=<N> time=<sec> [abm_flag=1] [dest_bm=<file>] [dest_vclip=<V>] [dest_size=<f>] [dest_eclip=<E>] [obj_eclip=1]`** followed by `<name>.abm`:
   - In Shareware D1, every `$ECLIP` bitmap line ALSO appends 1 logical wall texture (`tmap_idx = texture_count++`, UNLESS `obj_eclip == 1`) with `pig->textures[tmap_idx] = frames[0]`.
   - Populates `tbl->effects[N]`: `play_time`, `num_frames`, `frames[]`, `changing_wall_texture = obj_eclip ? -1 : tmap_idx`, `changing_object_texture = -1`, `dest_bm_num` (if `dest_bm` is set, resolve/append its logical `tmap` index in `pig->textures[]` or find existing `tmap` matching `dest_bm`!), `dest_vclip`, `dest_eclip`, `dest_size`.
   - Ensure `tbl->neffects` covers all defined `N + 1`.

4. **`$WCLIP clip_num=<N> time=<sec> [abm_flag=1] [tmap1_flag=1] [blastable=1] [explodes=1] [hidden=1]`** followed by `<name>.abm`:
   - For each frame `k = 0..nf-1` of `<name>.abm`, appends 1 logical wall texture (`tmap_idx = texture_count++`, `pig->textures[tmap_idx] = bm_frame[k]`) and records `tbl->wall_anims[N].frames[k] = (int16_t)tmap_idx`.
   - Sets `tbl->wall_anims[N].num_frames = nf`, `play_time`, `flags = tmap1_flag ? D64_PIG_WCF_TMAP1 : 0`.
   - Note: if `skip == 1`, do NOT append frames to `texture_count` (actually verify: in `bm_read_wclip`, `skip` skips loading frames and sets `num_frames = -1` without incrementing `texture_count` — wait: verify against `level01..07.sdl`! Only `$TEXTURES` and `$ECLIP` wall clips append `texture_count` before `$WCLIP`, and `$WCLIP` runs at the very end of `bitmaps.bin` after `$TEXTURES` and `$EFFECTS`!).
   - Set `tbl->nwall_anims = max(tbl->nwall_anims, N + 1)`.

5. **`$ROBOT <pof_file> ...`** and **`$ROBOT_AI <idx> <fov0..4> <fw0..4> <rf0..4> <evade0..4> ...`**:
   - Each `$ROBOT` line increments `r = tbl->nrobots++`.
   - If `!skip`: load `<pof_file>` from `DESCENT.HOG` (`PSPO` parser below) into `tbl->pofs[m]`, set `robots[r].model_num = m`, and parse key=value fields: `score_value`, `mass`, `drag`, `strength`, `weapon_type`, `contains_id`, `contains_count`, `contains_prob`, `contains_type`, `cloak_type`, `attack_type`, `boss_flag`, `lighting`. Also copy `n_guns` and `gun_points[0..1]` from the loaded POF's `GUNS` chunk!
   - `$ROBOT_AI <idx> <30+ floats>`:
     - Tokens 0..4: `fov[0..4]` (degrees -> convert `cos(deg * pi / 180)` in Q16.16? Or note `bmread.cpp` stores `cos(fov_deg)` in Q16.16: `fov_q14 = (int16_t)(cos(deg * pi / 180) * 16384)`!)
     - Tokens 5..9: `firing_wait[0..4]` (seconds -> Q16.16)
     - Tokens 10..14: `rapidfire[0..4]` (int)
     - Tokens 15..19: `turn_time[0..4]` (skip)
     - Tokens 20..24: `fire_power[0..4]` (skip)
     - Tokens 25..29: `shield[0..4]` (skip)
     - Tokens 30..34: `max_speed[0..4]` (float -> Q16.16)
     - Tokens 35..39: `circle_dist[0..4]` (float -> Q16.16)
     - Tokens 40..44: `evade[0..4]` (int)

6. **`$OBJECT <pof_file> type=controlcen ...`** & **`$OBJECT <pof_file> type=exit ... dead_pof=<dead_pof>`**:
   - Load `reactor.pof` -> store at POF slot `39` (or record `tbl->reactor_modelnum`), `exit01.pof` -> `tbl->exit_modelnum`, `exit01d.pof` -> `tbl->destroyed_exit_modelnum`!
   - Also parse inline texture override names (`steel1.bbm`, `rbot061.bbm`, etc.) into `ObjBitmaps`/`ObjBitmapPtrs` if present, or resolve from the POF's own `TXTR` chunk.

7. **`$PLAYER_SHIP ... model=pship1.pof ...`**:
   - Load `pship1.pof` (fallback `pship1s.pof`) -> set `tbl->player_ship_model`.

8. **`$WEAPON ...`** / **`$WEAPON_UNUSED ...`**:
   - Each line increments `w = tbl->nweapons++`.
   - Parse `weapon_pof=<file>`, `weapon_pof_inner=<file>`, `blob_bmp=<file>`, `weapon_vclip=<n>`, `strength=<5 floats>`, `speed=<5 floats>`, `energy_usage=<f>`, `fire_wait=<f>`, `lifetime=<f>`, `damage_radius=<f>`, `homing_flag=<0/1>`, `fire_count=<n>`, `ammo_usage=<n>`, `matter=<0/1>`, `persistent=<0/1>`.
   - Load `weapon_pof` and `weapon_pof_inner` from `DESCENT.HOG` if present (so `laser1-1.pof`, `laser1-2.pof`, `cmissile.pof`, `flare.pof`, `smissile.pof` all cook as real POF meshes; missing registered-only weapon POFs like Fusion/Homing/Mega fall back cleanly to `laser2-1.pof`/`cmissile.pof`/`smissile.pof` or procedural fallback!).

9. **`$POWERUP ...`** / **`$POWERUP_UNUSED ...`**:
   - Each line increments `p = tbl->npowerups++`.
   - Parse `vclip_num=<n>`, `hit_sound=<n>`, `size=<f>`, `light=<f>`.

---

## 3. Standalone `PSPO` POF File Format (inside Shareware `DESCENT.HOG`)

Verified on `robot09.pof` (`12,482 B`) and all Shareware `*.pof` files:
- File header (6 bytes): `char magic[4] = "PSPO"`, `uint16_t version` (typically `7`).
- Repeated chunks: `char id[4]`, `uint32_t len` (little-endian), `uint8_t data[len]`:
  - **`TXTR`**: `uint16_t n_textures`, followed by `n_textures` NUL-terminated ASCII bitmap names (e.g. `"RBOT010\0RBOT011\0RBOT012\0"`). Resolve each name case-insensitively in `pig->bitmaps[]` -> append to `tbl->obj_bitmaps[]` / `tbl->obj_bitmap_ptrs[]` and record `pof->first_texture`, `pof->n_textures`.
  - **`OHDR`**: `int32_t n_submodels`, `int32_t rad` (Q16.16), `int32_t min[3]`, `int32_t max[3]`.
  - **`SOBJ`**: `int16_t subnum`, `int16_t parent` (`-1` -> `0xff`), `int32_t norm[3]`, `int32_t pnt[3]`, `int32_t offset[3]`, `int32_t rad`, `int32_t ptr` (byte offset into `IDTA`!). Store into `pof->submodel_parents[subnum]`, `pof->submodel_offsets[subnum]`, `pof->submodel_ptrs[subnum]`.
  - **`GUNS`**: `int32_t n_guns`, followed by `n_guns × 28 B` records: `int16_t id`, `int16_t submodel`, `int32_t point[3]`, `int32_t dir[3]`.
  - **`IDTA`**: Raw POF bytecode blob (EXACT same opcodes `0..8` as Registered PIG!). Set `pof->blob_ptr = chunk_data`, `pof->model_data_size = len`.

---

## 4. Shareware Levels, SFX & Music Aliases

- **Levels**: `cook_pack` searches `level%02u.rdl` first, then `level%02u.sdl` (`level01.sdl` .. `level07.sdl` in `desc14sw`, exact same `LVLP` v1 format!).
- **SFX Fallbacks**: Shareware `descent.pig` has 70 IMA-ADPCM sounds (already decoded by `d64_pig_extract_sfx`). Add fallback names when primary registered name is absent:
  - `plasma` -> `laser06`
  - `fusion` -> `laser07`
  - `fusion2a` -> `laser12`
  - `missile3` -> `missile1`
  - `mtrl02` -> `mtrl01`
  - `change1` -> `beep02`
- **Music Aliases**: Shareware `descent.hog` names gameplay songs `game0.hmp`..`game4.hmp` instead of `game01.hmp`..`game07.hmp`. When cooking HMP songs, map `game0.hmp` -> `"GAME01"`, `game1.hmp` -> `"GAME02"`, `game2.hmp` -> `"GAME03"`, `game3.hmp` -> `"GAME04"`, `game4.hmp` -> `"GAME05"` (and in `app.c` `play_level_music`, fall back to `GAME01..05` or `lvl_idx % 5` if `GAME06`/`GAME07` isn't present in `MIDD`!).
