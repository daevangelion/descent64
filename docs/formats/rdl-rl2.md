# Binary Format Spec: RDL (Descent 1) & RL2 (Descent 2) Levels

**Scope:** Clean-room format specification for Descent 1 `.RDL`/`.SDL` (`PLVL`/`LVLP`) mine geometry and game-data sections read offline by `tools/cook/`, plus Descent 2 `.RL2` notes. Provenance tags follow `docs/PROVENANCE.md` (`[data]`, `[spec]`).

---

## 1. Container Header (`PLVL` / `LVLP`)

`[data]` 16-byte LE header (plus optional 4-byte `hostagetext_offset` on v1):

| Offset | Size | Field |
|---|---|---|
| `0` | 4 | Signature: `"PLVL"` (`0x4c564c50`) or `"LVLP"` (`0x504c564c`) |
| `4` | 4 | `version` (LE `int32_t`, `1` for D1; `2..8` for D2 `.RL2`) |
| `8` | 4 | `minedata_offset` (LE `uint32_t`) |
| `12` | 4 | `gamedata_offset` (LE `uint32_t`) |

---

## 2. Compiled Mine Geometry (`minedata_offset`)

`[data]` Sequential binary stream starting at `minedata_offset`:
1. `uint8_t compiled_version` (ignored).
2. Vertex & segment counts:
   - Compact bitmasked v1 (registered D1 `.rdl` & shareware v1.4 `.sdl`): `uint16_t nverts`, `uint16_t nsegs`.
   - Legacy unmasked shareware v1.0: `uint32_t nverts`, `uint32_t nsegs` (`children_mask` implicitly `0x7f`, `wall_mask` implicitly `0x3f`, `tmap2` always present).
   - `[spec]` Try compact bitmasked v1 first; fall back to legacy unmasked if truncated/out-of-range.
3. Vertices: `nverts × 12` bytes of `(int32_t x, y, z)` in Q16.16 fixed-point (`F2I(v) = v >> 16`).
4. Segments (`si = 0..nsegs-1`):
   - `uint8_t children_mask` (if bitmasked):
     - For `side = 0..5`: if `children_mask & (1 << side)`, read `uint16_t child[side]` (`0xffff` = solid, `0xfffe` = exit); else `0xffff`.
   - `uint16_t verts[8]`: 8 cube corner vertex indices (`< nverts`).
   - If `children_mask & 0x40`: read `uint8_t special`, `uint8_t matcen`, `int16_t value`:
     - `special == 1`: Energy / Fuel Center (`D64_SEG_FLAG_FUELCEN`)
     - `special == 2`: Repair Center (`D64_SEG_FLAG_REPAIR`)
     - `special == 3`: Control Center / Reactor Room (`D64_SEG_FLAG_CNTRLCEN`)
     - `special == 4`: Robot Matcen (`D64_SEG_FLAG_MATCEN`)
   - `int16_t static_light` (LE).
   - `uint8_t wall_mask` (if bitmasked):
     - For `side = 0..5`: if `wall_mask & (1 << side)`, read `uint8_t wall_num` (`0xff` = none); else `0xff`.
   - For `side = 0..5`: if `child[side] == 0xffff` OR `wall_num != 0xff`:
     - Read `uint16_t t1` (LE):
       - Bitmasked: `tmap1 = t1 & 0x7fff`; if `t1 & 0x8000`, read `uint16_t tmap2` (low 14 bits = overlay texture slot, top 2 bits `>> 14` = 90° CW rotation `0..3`).
       - Unmasked: `tmap1 = t1`; always read `uint16_t tmap2`.
     - Read 4 corner UVLs (`4 × 6 = 24` bytes): `{ int16_t u, int16_t v, uint16_t light }` (LE).
       - `[data]` `u, v` are Q5.11 (`2048 = 1` texture repeat -> divide by `2` for RSP `1024 = 1` repeat).
       - `[data]` `light` is `0..32768` (scale to `[36..255]` luminance byte).

### Canonical 6-Side Cube Corner Table
`[data]` Each segment's 6 faces use these local vertex indices `0..7`:

| Side | Name | Corner Indices `[0..3]` |
|---|---|---|
| `0` | Left | `{ 7, 6, 2, 3 }` |
| `1` | Top | `{ 0, 4, 7, 3 }` |
| `2` | Right | `{ 0, 1, 5, 4 }` |
| `3` | Bottom | `{ 2, 6, 5, 1 }` |
| `4` | Back | `{ 4, 5, 6, 7 }` |
| `5` | Front | `{ 3, 2, 1, 0 }` |

---

## 3. Game Data Section (`gamedata_offset`)

`[data]` Verified directly on `level01.rdl`..`level27.rdl` (`gver = 25`):
- `+0`: `uint16_t sig = 0x6705` (LE), `+2`: `uint16_t version` (`>= 22`).
- Directory triplets `(int32_t offset, uint32_t count, uint32_t entry_size)` at `gamedata_offset +`:
  - `+35`: **Objects** (`count <= 350`)
  - `+47`: **Walls** (`entry_size = 24`)
  - `+59`: Active Doors
  - `+71`: **Triggers** (`entry_size = 54`)
  - `+83`: Links
  - `+95`: **Reactor Control Triggers** (`entry_size = 42`)
  - `+107`: **Matcens** (`entry_size = 16`)

### 3.1 Object Record Stream (`object_off`, `nobjects` variable-length records)
`[data]` Each object has a **79-byte fixed prefix** followed by 3 conditional sub-records:
- Fixed prefix (`79` bytes):
  - `+0`: `uint8_t type` (`2=ROBOT`, `3=HOSTAGE`, `4=PLAYER`, `7=POWERUP`, `9=CNTRLCEN`)
  - `+1`: `uint8_t id` (powerup ID / robot ID; `17` = Level 7 Boss, `23` = Level 27 Boss)
  - `+2`: `uint8_t control_type`
  - `+3`: `uint8_t movement_type`
  - `+4`: `uint8_t render_type`
  - `+5`: `uint8_t flags`
  - `+6`: `uint16_t segnum` (LE)
  - `+8`: `int32_t pos[3]` (LE Q16.16)
  - `+20`: `int32_t orient[9]` (LE Q16.16: `rvec[3], uvec[3], fvec[3]`)
  - `+56..78`: remaining fixed fields (23 bytes)
- Conditional **movement** payload bytes by `movement_type`:
  - `0` (none): `0` B; `1` (physics): `64` B; `3` (spinning): `12` B.
- Conditional **control** payload bytes by `control_type`:
  - `0, 4, 5, 6, 10, 11, 12, 15, 16`: `0` B; `1` (AI): `24` B if `version <= 25` else `20` B; `2` (explosion): `10` B; `9` (weapon): `8` B; `13` (powerup): `4` B if `version >= 25` else `0` B; `14` (light): `4` B.
- Conditional **render** payload bytes by `render_type`:
  - `0, 3`: `0` B; `1, 6` (polyobj/morph): `72` B; `2, 4, 5, 7` (vclip/hostage/powerup): `9` B.

### 3.2 Wall Records (`24` bytes each)
`[data]` Offsets within each record:
- `+0`: `int32_t segnum`, `+4`: `int32_t sidenum`, `+8`: `int32_t hps`, `+12`: `int32_t linked_wall`
- `+16`: `uint8_t type` (`1=BLASTABLE`, `2=DOOR`, `3=ILLUSION`, `4=OPEN`, `5=CLOSED`)
- `+17`: `uint8_t flags` (`0x01=BLASTED`, `0x02=DOOR_OPENED`, `0x08=DOOR_LOCKED`, `0x10=DOOR_AUTO`)
- `+18`: `uint8_t state`, `+19`: `uint8_t trigger` (`0xff` = none), `+20`: `uint8_t clip_num`
- `+21`: `uint8_t keys` (`1=NONE`, `2=BLUE`, `4=RED`, `8=GOLD`)
- `[data]` Powerup object IDs for keys (`type == 7`): `4 = BLUE`, `5 = RED`, `6 = GOLD`.

### 3.3 Trigger Records (`54` bytes each)
`[data]` Offsets within each record:
- `+0`: `uint8_t type`, `+1`: `uint16_t flags` (LE: `0x0001=CONTROL_DOORS`, `0x0008=EXIT`, `0x0040=MATCEN`, `0x0100=SECRET_EXIT`)
- `+12`: `uint16_t num_links` (LE, `<= 10`)
- `+14`: `int16_t seg[10]` (LE), `+34`: `int16_t side[10]` (LE)

### 3.4 Reactor Control Record (`42` bytes)
`[data]` Offsets:
- `+0`: `uint16_t num_links` (LE, `<= 10`)
- `+2`: `int16_t seg[10]` (LE), `+22`: `int16_t side[10]` (LE) — doors opened when the mine reactor or boss is destroyed.

---

## 4. Descent 2 `.RL2` Extensions (`version >= 2`, verified on v6 & v7)

`[data]` Verified across all 30 `.RL2` levels in `DESCENT2.HOG` (`d2leva-1.rl2`..`d2levf-S.rl2`, `version = 6` or `7`, `gamedata version = 32`):

### 4.1 Extended Container Header (between `+16` and `minedata_offset`)
- If `version < 5`: 4-byte `hostagetext_offset` (skip).
- If `version >= 8`: 7 dummy bytes (skip).
- If `version >= 2`: newline-terminated ASCII palette filename (`palette_name`, e.g., `"GROUPA.256\n"`, `"WATER.256\n"`, `"FIRE.256\n"`, `"ICE.256\n"`, `"ALIEN1.256\n"`, `"ALIEN2.256\n"`). Case-insensitive! Strip `\r\n`; replace `.256` with `.PIG` to locate the planet's `PPIG` file.
- If `version >= 3`: `int32_t base_reactor_countdown` (seconds, LE).
- If `version >= 4`: `int32_t reactor_strength` (LE, `-1` = default).
- If `version >= 7`: `uint32_t n_flickering_lights` (LE) followed by `n_flickering_lights × 16` bytes (`int16_t segnum`, `int16_t sidenum`, `uint32_t mask`, `int32_t timer`, `int32_t delay`).
- If `version >= 6`: `int32_t secret_return_segment` (LE) + `int32_t secret_return_orient[9]` (36 bytes, LE).

### 4.2 Compiled Mine Geometry (`minedata_offset`) on `.RL2` (`version >= 6`)
`[data]` Identical bitmasked format to `.RDL`, with two exact differences:
1. Inside the per-segment loop (`si = 0..nsegs-1`):
   - Do **NOT** read `special / matcen / value` after `verts[8]` (when `version > 1` and `version != 5`).
   - Do **NOT** read `int16_t static_light` before `wall_mask` (when `version > 5`).
   - (If `version == 5`, D2 Shareware: `special` precedes `verts[8]`, which precedes `children`, and `int16_t static_light` is still present.)
2. Immediately **after** all `nsegs` segments (reaching `gamedata_offset` with 0 leftover bytes on v6/v7), read `nsegs` × **8-byte `segment2` records**:
   - `+0`: `uint8_t special` (`1=FUELCEN`, `2=REPAIR`, `3=CNTRLCEN`, `4=MATCEN`, `5=GOAL_BLUE`, `6=GOAL_RED`)
   - `+1`: `uint8_t matcen_num`
   - `+2`: `uint8_t station_idx`
   - `+3`: `uint8_t s2_flags`
   - `+4`: `int32_t static_light` (LE Q16.16; `static_light >> 4` matches D1's `int16_t` scale).

### 4.3 Game Data Section (`gamedata_offset`) on `.RL2` (`gver = 32`)
`[data]` Same `0x6705` header and directory triplets (`+35` objects, `+47` walls, `+59` doors, `+71` triggers, `+83` links, `+95` reactor control triggers, `+107` matcens; plus `+119` delta light indices & `+131` delta lights when `gver >= 29`):
- **Objects**: Exact same 79-byte prefix + conditional payloads as §3.1 (`AI` payload is **20 bytes** since `gver > 25`; `powerup` payload is **4 bytes** since `gver >= 25`).
- **Walls**: Exact same **24-byte** record as §3.2 (`type`: `1=BLASTABLE`, `2=DOOR`, `3=ILLUSION`, `4=OPEN`, `5=CLOSED`, `6=OVERLAY`, `7=CLOAKED`; `keys`: `1=NONE`, `2=BLUE`, `4=RED`, `8=GOLD`).
- **Triggers (`gver >= 31`, 52 bytes each)**:
  - `+0`: `uint8_t type` (`0=OPEN_DOOR`, `1=CLOSE_DOOR`, `2=MATCEN`, `3=NORMAL_EXIT`, `4=SECRET_EXIT`, `5=ILLUSION_OFF`, `6=ILLUSION_ON`, `7=UNLOCK_DOOR`, `8=LOCK_DOOR`, `9=OPEN_WALL`, `10=CLOSE_WALL`, `11=ILLUSORY_WALL`, `12=LIGHT_OFF`, `13=LIGHT_ON`)
  - `+1`: `uint8_t flags` (`0x01=NO_MESSAGE`, `0x02=ONE_SHOT`, `0x04=DISABLED`)
  - `+2`: `int8_t num_links` (`<= 10`), `+3`: pad
  - `+4`: `int32_t value`, `+8`: `int32_t time`
  - `+12`: `int16_t seg[10]` (LE, 20 B), `+32`: `int16_t side[10]` (LE, 20 B)
  - `[spec]` Normalize v31 triggers into `d64_rdl_trigger_t.flags` so existing cooker door/exit/matcen wiring works identically for D1 & D2 (`type == 0 || type == 7 || type == 9` -> `CONTROL_DOORS`, `type == 2` -> `MATCEN`, `type == 3` -> `EXIT`, `type == 4` -> `SECRET_EXIT`, `type == 5 || type == 11` -> `ILLUSION_OFF`).
- **Reactor Control Triggers**: Exact same **42-byte** record as §3.4.
- **Matcens (`gver >= 27`, 20 bytes each)**:
  - `+0`: `uint32_t robot_flags[2]` (64-bit mask covering robots `0..63`), `+8`: `int32_t hit_points`, `+12`: `int32_t interval`, `+16`: `int16_t segnum`, `+18`: `int16_t fuelcen_num`.

---

## 5. Synthetic Corridor Fallback (Data-Free `--synth` Mode)

- `[spec]` When `DESCENT_BAKE_SYNTH=1` (or no game data is present), the cooker generates a deterministic 24-segment straight corridor (`half_width = 40`, `spacing = 80` along `+Z`) with 4 robots and 4 powerups so all unit/ROM/emulator gates run with zero external game data.
