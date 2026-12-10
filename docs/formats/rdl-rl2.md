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

## 4. Synthetic Corridor Fallback (Data-Free `--synth` Mode)

- `[spec]` When `DESCENT_BAKE_SYNTH=1` (or no game data is present), the cooker generates a deterministic 24-segment straight corridor (`half_width = 40`, `spacing = 80` along `+Z`) with 4 robots and 4 powerups so all unit/ROM/emulator gates run with zero external game data.
