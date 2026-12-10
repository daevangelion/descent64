# Binary Format Spec: D1 PIG Game Tables, POF Polymodels & Billboard Sprites

**Scope:** Clean-room `[data]`-verified specification of the game tables, 3D POF polygon models, and VCLIP billboard sprites embedded in registered Descent 1 v1.4a `DESCENT.PIG` (offsets `0x04` to `data_off = 0x7fbb6`), plus cooked `DMSH`, `DSPR`, and `DROB` pack lumps.

---

## 1. Registered D1 v1.4a `DESCENT.PIG` Game-Table Directory

`[data]` Verified sequentially byte-for-byte from offset `0x04` to `data_off = 0x7fbb6` on registered `DESCENT.PIG` (packed little-endian structs, zero inter-struct alignment padding):

| Offset | Table | Count × Entry Size | Notes |
|---|---|---|---|
| `0x00004` | `Num_textures` | `1 × 4 B` (`584`) | Logical wall texture count |
| `0x00008` | `Textures[800]` | `800 × 2 B` | 1-based bitmap index into PIG bitmap headers |
| `0x00648` | `TmapInfo[800]` | `800 × 26 B` | `filename[13], flags(1), lighting(4), damage(4), eclip(4)` |
| `0x05788` | `Sounds[250]` + `AltSounds[250]` | `500 × 1 B` | Sound index remapping |
| `0x0597c` | `Num_vclips_pad` | `4 B` | Leading 4-byte slot (`0`) |
| `0x05980` | `Vclip[70]` | `70 × 82 B` | `play_time(4), num_frames(4), frame_time(4), flags(4), sound_num(2), frames[30](60), light(4)` (`frames[k]` = 1-based PIG bitmap index!) |
| `0x06fec` | `Num_effects` + `Effects[60]` | `4 + 60 × 130 B` | Animated wall/object clips (`num=55`) |
| `0x08e68` | `Num_wall_anims` + `WallAnims[30]` | `4 + 30 × 66 B` | Door open/close animation clips (`num=26`) |
| `0x09628` | `Num_robots` + `Robot_info[30]` | `4 + 30 × 486 B` | `num=24` D1 robot definitions (see §2) |
| `0x0cf1c` | `Num_joints` + `Robot_joints[600]` | `4 + 600 × 8 B` | Joint angles (`num=500`) |
| `0x0e1e4` | `Num_weapons` + `Weapon_info[30]` | `4 + 30 × 115 B` | Weapon definitions (`num=30`) |
| `0x0ef62` | `Num_powerups` + `Powerup_info[29]` | `4 + 29 × 16 B` | `num=28`: `{ i32 vclip_num, i32 hit_sound, i32 size, i32 light }` |
| `0x0f136` | `N_polygon_models` + `Polygon_models[N]` | `4 + N × 734 B` | `N=78` POF headers (see §3) |
| `0x1d0de` | Raw POF bytecode blobs | `sum(model_data_size)` | Exact `0x610e8` bytes (`0x1d0de..0x7e1c6`) |
| `0x7e1c6` | `Dying_modelnums[85]` + `Dead_modelnums[85]` | `170 × 4 B` | Alternate model IDs |
| `0x7e46e` | `Gauges[80]` | `80 × 2 B` | Cockpit gauge bitmaps |
| `0x7e50e` | `ObjBitmaps[210]` | `210 × 2 B` | 1-based PIG bitmap indices for polymodel textures |
| `0x7e6b2` | `ObjBitmapPtrs[210]` | `210 × 2 B` | Indirection index into `ObjBitmaps[]` |
| `0x7e856` | `Player_ship` | `model_num = 43` | First `i32` is Pyro-GX POF index (`43`) |

---

## 2. `Robot_info` Fields (`0x0962c`, stride `486` B)

`[data]` Key byte offsets inside each 486-byte `Robot_info[r]` record (`r = 0..23`):

| Offset | Type | Field |
|---|---|---|
| `+0` | `i32` | `model_num` (index into `Polygon_models[]`) |
| `+4` | `i32` | `n_guns` |
| `+120` | `i8` | `weapon_type` |
| `+121` | `i8` | `contains_id` (powerup or robot ID dropped on death) |
| `+122` | `i8` | `contains_count` |
| `+123` | `i8` | `contains_prob` (drop chance in `0..16`, i.e., `prob / 16`) |
| `+124` | `i8` | `contains_type` (`7` = powerup, `2` = robot) |
| `+126` | `i32` | `score_value` (points awarded on kill) |
| `+130` | `i32` | `lighting` (Q16.16) |
| `+134` | `i32` | `strength` (Q16.16 HP -> integer HP = `strength >> 16`) |
| `+296` | `u8` | `cloak_type` (`0`=none, `1`=always cloaked, `2`=cloaks except when firing) |
| `+297` | `u8` | `attack_type` (`0`=ranged fire, `1`=melee rush/claw) |
| `+298` | `u8` | `boss_flag` (`0`=normal, `1`=Level 7 Boss, `2`=Level 27 Boss) |

---

## 3. POF Polymodel Header (`734` B) & Bytecode (`0..8`)

`[data]` Each `Polygon_models[m]` header (`734` bytes):
- `+0`: `i32 n_submodels` (`1..10`)
- `+4`: `i32 model_data_size` (exact byte length of its POF bytecode blob)
- `+12`: `i32 submodel_ptrs[10]` (bytecode offset of each submodel)
- `+52`: `i32 submodel_offsets[10][3]` (Q16.16 local offset of each submodel relative to parent)
- `+452`: `u8 submodel_parents[10]` (`0xff` = root)
- `+726`: `i32 rad` (bounding radius in Q16.16)
- `+730`: `u8 n_textures`, `+731`: `u16 first_texture` (starting index in `ObjBitmapPtrs[]`), `+733`: `u8 simpler_model`

### POF Bytecode Opcodes (verified on all 78/78 models)
`[data]` Walk **every submodel `0..n_submodels-1`** (NEVER substituting `simpler_model` for robots — `simpler_model` strips arms, legs, and cannons from `R00, R02, R06, R09, R16, R18, R20, R21, R22`, e.g., replacing `R18` Cloaked Lifter's 166-tri 5-submodel mesh with a 10-tri box!).
- Walk each submodel `s = 0..n_submodels-1` starting at `submodel_ptrs[s]` with its **own local visited bitmap** (so shared submodel offsets or sibling `SUBCALL` branches are never dropped!), accumulating its world offset by walking `submodel_parents[]` (`ox, oy, oz = sum of submodel_offsets[cur]` up to root `0xff`). Do NOT follow `OP_SUBCALL` recursively during per-submodel walk when iterating `s = 0..n_submodels-1` directly (since `submodel_ptrs[0..n_submodels-1]` already enumerates every submodel once with exact parent offsets — verified `sum(per_sub) == walk0` on all 24/24 robots!).
- Store each submodel's vertices in **both** full-robot coordinates (offset by `sub_offset[s]`) OR store `sub_offset[s]` on `d64_mesh_entry_t` so intact robots draw all submodels in place and **exploding 3D debris chunks** render individual submodel `s` centered around its own pivot! (Even simpler: bake submodel `s` vertices at their exact assembled robot coordinates AND record `sub_center[s][3]` so debris offsets `-sub_center[s]` when tumbling, or bake assembled coordinates directly — either way, intact robot submodels line up seamlessly and debris chunks detach cleanly!)

| Opcode | Name | Layout (little-endian) & Advance |
|---|---|---|
| `0` | `EOF` | Return from current walk branch |
| `1` | `DEFPOINTS` | `op(2), nv(2), vec3[nv]` (`nv × 12` B, Q16.16) -> stores points `0..nv-1`; advance `4 + nv*12` |
| `7` | `DEFP_START` | `op(2), nv(2), start(2), pad(2), vec3[nv]` -> stores points `start..start+nv-1`; advance `8 + nv*12` |
| `2` | `FLATPOLY` | `op(2), nv(2), center(12), norm(12), color555(2), u16 idx[nv]`, padded to `(nv \| 1) * 2` bytes -> advance `30 + (nv \| 1)*2`. Color is 5-5-5 RGB (`r=(c>>10)&31, g=(c>>5)&31, b=c&31`). Emit with `tex_id = 0xffff` (flat/Gouraud). |
| `3` | `TMAPPOLY` | `op(2), nv(2), center(12), norm(12), tmap_id(2), u16 idx[nv]` (padded `(nv \| 1)*2`), `uvl[nv]` (`nv × 12` B: `i32 u, i32 v, i32 l` in Q16.16) -> advance `30 + (nv \| 1)*2 + nv*12`. Resolve 1-based PIG bitmap ID via `bm_id = ObjBitmaps[ObjBitmapPtrs[first_texture + tmap_id]]` and map into the cooked `DOBJ` object texture bank (`tex_id = 0..n_objtex-1`)! Convert each vertex's Q16.16 `(u, v)` to RSP `1/1024` repeat (`s = u >> 6`, `t = v >> 6`), clamping bogus sentinel values (`abs(u) > 20*65536` or `abs(v) > 20*65536`, such as 4 faces on `POF[27]`) to `0`! |
| `4` | `SORTNORM` | `op(2), pad(2), norm(12), pnt(12), i16 back_off, i16 front_off` -> recursively walk `off + back_off` and `off + front_off`; advance `32` |
| `5` | `RODBM` | Skip `36` bytes |
| `6` | `SUBCALL` | `op(2), u16 subnum, vec3 ofs(12), i16 call_off, pad(2)` -> skip when iterating `submodel_ptrs[0..n_submodels-1]` directly (or recurse only when `n_submodels == 1`); advance `20` |
| `8` | `GLOW` | Skip `4` bytes |

### Cooking Textured Multi-Part POFs -> `DMSH` v2 + `DOBJ` (`D64_FID_OBJTEX = 0x0a`)
- `[data]` Across all 24 D1 robots + Reactor (`POF[39]`) + Pyro-GX (`POF[43]` / `POF[44]`) + textured weapon POFs (`POF[62, 63, 68, 69, 70, 71]`), there are only **53 unique `ObjBitmaps`** (`rbot006..`, `eye01..`, `rmap01..`, `boss02`, etc.)!
- `[spec]` Cook all unique referenced `ObjBitmaps` into **`DOBJ` (`D64_FID_OBJTEX = 0x0a`)** using the same `d64_tex_hdr_t` + `d64_tex_entry_t` layout at **`32×32` CI4** (`512 B` texels + `32 B` RGBA5551 TLUT = `544 B` per texture -> **~29.0 KiB total** for all 53 real robot/reactor/ship/missile textures!). Quantize with `force_trans = 0` unless pixels contain `255` (preserve cutout transparency if present), wrapping (`CLAMP_S = 0, CLAMP_T = 0`) so negative/repeating POF UVs tile seamlessly on N64 RDP!
- `[spec]` **NEVER replace robot models with `simpler_model`!** Cook full-detail POFs for all 24 robots (`POF[0..38]`), Reactor (`POF[39]`), Pyro-GX (`POF[44]` or `POF[43]`), Mine Exit structures (`POF[41]`/`POF[42]`), and **all authentic Descent 1 weapon POFs** (`D64_MESH_COUNT = 38`):
  - Slots `0..23`: Full-detail D1 Robot POFs (`Robot_info[0..23].model_num`, all submodels!)
  - Slot `24` (`D64_MESH_REACTOR`): Mine Reactor (`POF[39]`)
  - Slot `25` (`D64_MESH_SHIP`): Pyro-GX Player Ship (`POF[44]` — full 21 KiB ship, or `POF[43]`)
  - Slot `26` (`D64_MESH_LASER`): Laser Outer Sheath (`POF[46]`, luminous white Gouraud tinted by laser tier color with `D64_GPU_TRANSLUCENT`)
  - Slot `27` (`D64_MESH_MISSILE`): Concussion Missile (`POF[62]`, textured `rbot044` + `glow04`)
  - Slot `28` (`D64_MESH_MISSILE_HVY`): Mega Missile (`POF[70]`, textured `rbot047` + `glow04`)
  - Slot `29` (`D64_MESH_DOOR`): Fallback Door / Cube (for `--synth` mode)
  - Slot `30` (`D64_MESH_FUSION`): Fusion Outer Sheath (`POF[66]`, luminous white tinted deep purple `0xb019` with `D64_GPU_TRANSLUCENT`)
  - Slot `31` (`D64_MESH_FLARE`): Flare (`POF[63]`, textured `flare`)
  - Slot `32` (`D64_MESH_EXIT`): Intact Mine Exit Structure (`POF[41]`, textured)
  - Slot `33` (`D64_MESH_EXIT_DESTROYED`): Destroyed Mine Exit Crater (`POF[42]`, textured)
  - Slot `34` (`D64_MESH_LASER_INNER`): Laser Inner Core (`POF[49]`, luminous white Gouraud tinted by laser tier bright core color, drawn opaque inside outer sheath!)
  - Slot `35` (`D64_MESH_FUSION_INNER`): Fusion Inner Core (`POF[67]`, luminous white Gouraud tinted neon magenta `0xf03f`, drawn opaque inside outer sheath!)
  - Slot `36` (`D64_MESH_HOMING`): Homing Missile (`POF[68]`, textured `rbot045` + `glow04`)
  - Slot `37` (`D64_MESH_SMART`): Smart Missile (`POF[69]`, textured `rbot046` + `glow04`)
- `[spec]` Group triangles by **`(submodel_idx, tex_id)`** into `<= 32`-vert / `<= 84`-tri RSP parts (`d64_gpu_part_t`). Store a parallel `d64_mesh_part_meta_t[nparts]` array (`4 B` each: `{ uint16_t tex_id; uint8_t submodel; uint8_t flags; }`, where `tex_id == 0xffff` means flat/Gouraud `D64_GPU_FLAT`, else index into `DOBJ`!).
- `[spec]` On `d64_mesh_entry_t`, also record `uint8_t n_submodels` so runtime debris spawner knows how many real 3D submodel chunks (`0..n_submodels-1`) each robot explodes into!
- `[spec]` For `TMAPPOLY` vertices (textured), compute neutral directional Gouraud brightness `shade = 0.72 + 0.28 * (0.5 * nd + 0.5)` into RGB (`cr = cg = cb = clamp(shade * 255)`) so the N64 RDP `TEX0 * SHADE` combiner renders rich, properly lit textured robots (never washed out or overly dark!). For `FLATPOLY` vertices (untextured / luminous projectiles), retain directional color shading.
- `[spec]` Coordinate scale: `v >> 13` (Q13.3, `shift = 3`, 0.125-unit precision -> exact 1:1 scale with mine segments). Allow `DMSH` budget up to `196 KiB` (allocated in `state` pool).

---

## 4. Cooked Multi-Frame Billboard Sprite Bank (`DSPR` v2, `D64_FID_SPRITES = 0x07`)

`[spec]` Offline cooker extracts **animated multi-frame** `DESCENT.PIG` VCLIP bitmaps (downsampled preserving transparency `255` to `32×32` CI4 + `32 B` RGBA5551 TLUT = `544 B` per frame!) so keys spin, shields/energy pulse, hostages wave, and explosions animate through real fireball frames!

- For each sprite slot `0..36` (`D64_SPR_COUNT = 37`):
  - Slots `0..21` (Powerups & Keys): extract **`4` evenly-sampled frames** from `Vclip[Powerup_info[pid].vclip_num].frames[0..num_frames-1]` (`frame_idx = (k * (nf - 1)) / 3`, or all `nf` if `nf <= 4`).
  - Slot `22` (`D64_SPR_HOSTAGE`): extract **`4` evenly-sampled frames** from `Vclip[33]` (`hostage`, `8` frames, `play_time = 1.50s`).
  - Slot `23` (`D64_SPR_EXPLOSION`): extract **`6` evenly-sampled frames** from `Vclip[2]` (`exp18`, `9` frames, `play_time = 0.50s`) or `Vclip[0]` (`exp13`) for robot/reactor deaths.
  - Slot `24` (`D64_SPR_SPREAD_BLOB`): extract **`1` frame** from `Weapon_info[20].bitmap` (1-based PIG bitmap `141` `sprdblob`, glowing blue-white Spreadfire orb).
  - Slot `25` (`D64_SPR_PLASMA_BLOB`): extract **`4` evenly-sampled frames** from `Vclip[54]` (`plasblob`, 6 frames — Plasma Cannon, Heavy Driller Plasma, Smart Homing children).
  - Slot `26` (`D64_SPR_PROX_BOMB`): extract **`4` evenly-sampled frames** from `Vclip[53]` (`pbomb`, 10 frames — spinning/blinking Proximity Bomb mine).
  - Slot `27` (`D64_SPR_BLOB_01`): extract **`3` evenly-sampled frames** from `Vclip[55]` (`blob01`, 5 frames — robot weapon `wp[4]`).
  - Slot `28` (`D64_SPR_BLOB_02`): extract **`3` evenly-sampled frames** from `Vclip[56]` (`blob02`, 5 frames — Class 1 Drone `wp[5]` & Spider `wp[27]` fire).
  - Slot `29` (`D64_SPR_BLOB_03`): extract **`3` evenly-sampled frames** from `Vclip[64]` (`blob03`, 5 frames — Mine Reactor `wp[6]` energy blob).
  - Slot `30` (`D64_SPR_SPARK_1`): extract **`4` evenly-sampled frames** from `Vclip[1]` (`spark01`, 5 frames — L1 Laser / Vulcan / Med Lifter red-gold sparks).
  - Slot `31` (`D64_SPR_SPARK_2`): extract **`4` evenly-sampled frames** from `Vclip[30]` (`spark02`, 5 frames — L2 Laser purple sparks).
  - Slot `32` (`D64_SPR_SPARK_3`): extract **`4` evenly-sampled frames** from `Vclip[31]` (`spark03`, 5 frames — L3 Laser / Spreadfire / Class 2 Drone blue sparks).
  - Slot `33` (`D64_SPR_SPARK_4`): extract **`4` evenly-sampled frames** from `Vclip[32]` (`spark04`, 5 frames — L4 Laser / Plasma green sparks).
  - Slot `34` (`D64_SPR_FUSION_HIT`): extract **`5` evenly-sampled frames** from `Vclip[65]` (`exp22`, 10 frames — purple Fusion impact blast).
  - Slot `35` (`D64_SPR_EXP_BIG`): extract **`6` evenly-sampled frames** from `Vclip[5]` (`exp06`, 12 frames — Concussion/Homing/Prox/Smart/Mega detonation fireball).
  - Slot `36` (`D64_SPR_MUZZLE`): extract **`3` evenly-sampled frames** from `Vclip[11]` (`muzl02`, 3 frames — gun barrel muzzle flash, missile thruster exhaust glow, and flare light halo).
- Total frames = `98 + 48 = 146` frames × `544 B` = **`~79.4 KiB`** (allocated cleanly inside `state` pool alongside `DMSH` & `DOBJ`). Synth mode generates crisp procedural 32×32 fallback icons for all 37 slots.
- Also parse `Weapon_info[i].bitmap` (at offset `+31`, `uint16_t` 1-based PIG bitmap index) in `d64_pig_parse_tables()` so `D64_SPR_SPREAD_BLOB` uses `tbl->weapons[20].bitmap` directly from `DESCENT.PIG`!
- `DSPR` v2 binary layout (16-byte aligned, big-endian):
  - `d64_spr_hdr_t` (16 B): `magic="DSPR" (0x44535052)`, `version=2`, `count` (`24` logical sprite slots), `nframes` (`total cooked frames`), `total_bytes`.
  - `d64_spr_slot_t[count]` (8 B each): `{ uint16_t frame_first; uint8_t frame_count; uint8_t frame_ticks; uint16_t avg_color; uint16_t pad; }` (`frame_ticks` = ticks per frame @ 30 Hz from `Vclip.play_time / frame_count`, clamped `2..12`).
  - `d64_spr_entry_t[nframes]` (16 B each): `{ uint32_t texel_off; uint32_t tlut_off; uint16_t width; uint16_t height; uint8_t format; uint8_t flags; uint16_t avg_color; }`.
  - Packed `512 B` CI4 texels + `32 B` TLUT per frame. When slot `0` is transparent (`has_trans == 1`), store `avg_color & ~1u` (alpha = `0`, RGB = average opaque color instead of black `0x0000`) in TLUT entry `0` so N64 RDP bilinear filtering eliminates dark black fringes around cutout explosions, sprites, and parting doors!

---

## 4b. Animated Wall `Effects` (`ECLIP`) & `WallAnims` Door Animations (`DTEX` & `DLVL`)

`[data]` Verified from `DESCENT.PIG`:
1. **`Effects[0..54]` at `0x06fec`** (`i32 num_effects = 55`, then `55 × 130 B` entries):
   - `+0`: embedded `Vclip` (`+0: i32 play_time`, `+4: i32 num_frames`, `+8: i32 frame_time`, `+18: u16 frames[30]` — 1-based PIG bitmap indices!)
   - `+90`: `i16 changing_wall_texture` (`cwt`, index into `Textures[]`, or `-1` if object-only)
   - `+92`: `i16 changing_object_texture` (`cot`, index into `ObjBitmaps[]`, or `-1`)
   - Examples: `E00` `arw01` (`cwt=327`, 6f), `E02` `misc17` Energy Center (`cwt=328`, 16f), `E03` `fan01` (`cwt=329`, 8f), `E05` `mntr04` (`cwt=330`, 3f), `E33` `lava02` (`cwt=356`, 12f).
   - `[spec]` When cooking a level's `DTEX`, if a material's `tmap1` or `tmap2` matches any `Effects[e].cwt` with `num_frames > 1`, cook **`4` evenly-sampled frames** (`k = 0..3`) consecutively into `DTEX` (swapping the animated bitmap into the composited 64×64 tile!) and set `d64_tex_entry_t.anim_count = 4`, `anim_ticks = clamp(play_time_ticks / 4, 2, 12)` on the base material entry! At runtime, `d64_res_material_anim(mid, tick, &mat)` selects `mid + ((tick / anim_ticks) % anim_count)`!
2. **`WallAnims[0..25]` at `0x08e68`** (`i32 num_wall_anims = 26`, then `26 × 66 B` entries):
   - `+0`: `i32 play_time` (Q16.16 seconds, typically `0.80..1.60 s`)
   - `+4`: `i16 num_frames` (`5..15`, or `-1` unused)
   - `+6`: `i16 frames[20]` (each is a logical `tmap` index into `Textures[]`!)
   - `+46`: `i16 open_sound`, `+48`: `i16 close_sound`, `+50`: `i16 flags` (`bit 2 = 0x04 = WCF_TMAP1`: frame replaces `tmap1`; if `0`, frame replaces `tmap2` composited over the door's base `tmap1` with super-transparency `254 -> 255` transparent cutout!)
   - `+52`: `char filename[13]` (e.g., `door01`, `door04`, `door05`, `door10`, `door11`, `door12`, `door13`, `door17`..`door31`)
   - `[spec]` For every door in `DLVL` whose RDL wall `clip_num < 26` and `WallAnims[clip_num].num_frames > 1`:
     - Cook **`5` evenly-sampled frames** (`k = 0..4`, mapping `0` = closed -> `nf - 1` = fully parted open leaves with cutout transparency down the center!) into the level's `DTEX` bank!
     - Store `uint16_t anim_mats[5]; uint8_t anim_count;` on `d64_door_spawn_t` (and `d64_door_t`), with `anim_mats[0]` = closed frame and `anim_mats[anim_count - 1]` = fully open parted frame.
     - Ensure any frame containing transparent `255` (or super-transparent `254` in `tmap2` -> `255`) gets `D64_GPU_CUTOUT` so players see straight through the parting shutter gap into the next room!

---

## 5. Cooked Robot Archetype Table (`DROB`, `D64_FID_ROBOTS = 0x08`)

`[spec]` Compact 24-entry table cooked from `DESCENT.PIG`'s `Robot_info[0..23]` so runtime simulation (`game/game.c`) uses authentic Descent 1 robot stats without embedding hardcoded data:
- `d64_rob_hdr_t` (16 B): `magic="DROB" (0x44524f42)`, `version=1`, `count (24)`, `pad`, `total_bytes`.
- `d64_rob_def_t[24]` (16 B each):
  - `uint16_t hp` (integer HP from `strength >> 16`, clamped to `15..5000`)
  - `uint16_t score`
  - `uint8_t mesh_id` (`0..23`)
  - `uint8_t cloak_type` (`0..2`)
  - `uint8_t attack_type` (`0`=ranged, `1`=melee)
  - `uint8_t boss_flag` (`0..2`)
  - `uint8_t contains_type` (`7`=powerup, `2`=robot, `0`=none)
  - `uint8_t contains_id`
  - `uint8_t contains_count`
  - `uint8_t contains_prob` (`0..16`)
  - `uint8_t weapon_type`
  - `uint8_t radius` (bounding radius in world units from POF `rad >> 16`, clamped `3..24`)
  - `uint16_t pad`
