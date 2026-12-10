# Binary Format Spec: HOG, PIG, Palette, PCX & TXB

**Scope:** Clean-room format specification for Descent 1/2 input data archives read offline by `tools/cook/`. Every factual claim carries a provenance tag per `docs/PROVENANCE.md` (`[data]`, `[hw]`, `[spec]`).

---

## 1. HOG Archive (`DESCENT.HOG` / `DESCENT2.HOG`)

- `[data]` Byte `0..2`: ASCII signature `"DHF"` (`0x44 0x48 0x46`).
- `[data]` Sequential member records until EOF:
  - `char name[13]`: NUL-padded ASCII filename (match case-insensitively).
  - `uint32_t size` (little-endian): payload length in bytes.
  - `uint8_t payload[size]`: raw member bytes.

---

## 2. PIG Texture & Sound Archive (`DESCENT.PIG`)

### 2.1 Variant Detection
- `[data]` Read two LE `uint32_t` words at offset `0` (`w0`, `w1`):
  - **Shareware D1 PIG**: `1 <= w0 <= 4000` and `w1 <= 500`. Bitmap/sound tables start at `data_off = 0` (`nb = w0`, `ns = w1`).
  - **Registered D1 v1.4a PIG**: `w0 >= 0x10000` and `w0 + 8 <= file_len`.
    - `data_off = w0` (offset to bitmap/sound tables; `0x7fbb6` in registered D1 v1.4a).
    - `ntex = w1` (number of logical wall texture slots; `584` in registered D1 v1.4a).
    - Offset `0x08`: `uint16_t Textures[ntex]` (LE, **1-based** index into the bitmap header array; `0` = unused).
    - At `data_off`: `uint32_t nb` (LE, `1555` in D1 v1.4a), `uint32_t ns` (LE, `98` in D1 v1.4a).

### 2.2 Bitmap Header Table (`nb × 17` bytes at `data_off + 8`)
`[data]` Each 17-byte entry:

| Offset | Size | Field |
|---|---|---|
| `0` | 8 | `name[8]` (NUL-terminated ASCII; stop at first `'\0'` or 8 chars) |
| `8` | 1 | `dflags`: bit 6 (`0x40`) = animated frame (`frame = dflags & 0x3f`); bit 7 (`0x80`) = add `256` to `width` |
| `9` | 1 | `width_lo` (`width = width_lo + ((dflags & 0x80) ? 256 : 0)`) |
| `10` | 1 | `height` |
| `11` | 1 | `flags`: bit 0 (`0x01`) = transparent (`255`); bit 1 (`0x02`) = super-transparent (`254`); bit 3 (`0x08`) = RLE; bit 5 (`0x20`) = 16-bit RLE row lengths (`RLE_BIG`) |
| `12` | 1 | `avg_color` |
| `13` | 4 | `rel_off` (LE `int32_t`, relative to `payload_base = data_off + 8 + nb*17 + ns*20`) |

- `[data]` For logical texture index `t` (`0 <= t < ntex`) in registered D1 v1.4a: look up `bm_id = Textures[t]`. If `1 <= bm_id <= nb`, the bitmap header is index `bm_id - 1`. (Extracting directly by bitmap index `bm_id - 1` avoids name-collision ambiguity on animated frames!)

### 2.3 RLE Pixel Decoding (`flags & 0x08`)
- `[data]` Payload starts at `abs_off = payload_base + rel_off`:
  - `uint32_t total_bytes` (LE): total compressed size including this 4-byte header and the row-length table.
  - Row-length table: `height` entries — `uint16_t` LE each if `flags & 0x20`, else `uint8_t` each.
  - Row data immediately follows the row-length table. For each row `y = 0..height-1`, decode exactly `row_len[y]` bytes:
    - Read byte `b`.
    - If `(b & 0xe0) == 0xe0`: `count = b & 0x1f`. If `count == 0`, stop row; else read next byte `val` and emit `val` repeated `count` times.
    - Else: emit literal pixel `b`.
- `[data]` When `!(flags & 0x08)`, raw uncompressed `width * height` CI8 pixels start at `abs_off`.

### 2.4 Sound Header Table (`ns × 20` bytes at `data_off + 8 + nb*17`)
`[data]` Each 20-byte entry:
- `0..7`: `char name[8]` (NUL-terminated, match case-insensitively)
- `8..11`: `uint32_t length` (LE, uncompressed sample count at `11,025 Hz` mono unsigned 8-bit PCM)
- `12..15`: `uint32_t data_length` (LE, stored byte count)
- `16..19`: `uint32_t offset` (LE, relative to `payload_base`)
- `[hw]` When `data_length == length`, payload is raw unsigned 8-bit PCM (`128` = silence; subtract `128` for signed 8-bit PCM).
- `[hw]` When `data_length < length`, payload is standard **1992 IMA 4-bit ADPCM** (low nibble first, high nibble second; 89-entry step table `7..32767`, 16-entry index delta table `{-1,-1,-1,-1,2,4,6,8,...}`, initial `predictor=0, index=0, step=7`; output unsigned 8-bit sample = `((predictor >> 8) & 0xff) ^ 0x80`).

---

## 3. VGA Palette (`palette.256` inside HOG)

- `[data]` 768 bytes (`256 × 3` RGB triples) in 6-bit VGA range `0..63`.
- `[hw]` Scale to RGB888 via `(v * 255) / 63`, and to N64 RGBA5551 via `((r>>3)<<11) | ((g>>3)<<6) | ((b>>3)<<1) | alpha`.
- `[data]` Palette index `255` = transparent cutout; index `254` on overlays with `flags & 0x02` (`SUPER_TRANSPARENT`) punches a transparent hole (`255`) through the underlying base wall texture.

---

## 4. 8-Bit ZSoft PCX (`*.pcx` inside HOG)

- `[hw]` Standard 128-byte ZSoft PCX header:
  - Byte `0` = `0x0a` (magic), byte `2` = `1` (RLE), byte `3` = `8` (bits/pixel), byte `65` = `1` (planes).
  - LE `uint16_t` `xmin, ymin, xmax, ymax` at offsets `4, 6, 8, 10` (`width = xmax - xmin + 1`, `height = ymax - ymin + 1`).
  - LE `uint16_t` `bytes_per_line` at offset `66`.
- `[hw]` Scanline data starts at offset `128`: for each row, decode `bytes_per_line` bytes (if `(b & 0xc0) == 0xc0`, repeat next byte `b & 0x3f` times; else literal `b`), copying first `width` bytes into output.
- `[hw]` Trailing 769 bytes at `file_len - 769`: byte `0` = `0x0c`, followed by 768-byte RGB888 palette.

---

## 5. Encoded Text (`*.txb`: `briefing.txb`, `credits.txb`, `ending.txb`)

- `[data]` Every byte `c != 0x0a` is decoded via:
  ```c
  c = rotl8((uint8_t)(rotl8(c) ^ 0xd3u));
  ```
  where `rotl8(v) = (uint8_t)((v << 1) | (v >> 7))`.
- `[data]` Briefing control lines begin with `$`:
  - `$S<id>`: begins screen `<id>`
  - `$P`: page break
  - `$C1` / `$C2` / `$C3`: green / light-gray / yellow color switch
  - `$F`, `$T`, `$R`, `$B`: layout/metadata lines (skip during text wrapping)

---

## 5. Exterior Exit Level Scripts (`levelXX.txb`) & IFF PBM Bitmaps (`.bbm`)

Every Descent 1 level `01..27` has an XOR-encoded `levelXX.txb` entry in `DESCENT.HOG` (decoded with the exact same `txb` byte transform as `briefing.txb`). After stripping `;` comments and blank lines, it contains **8 ordered parameters**:

| Line | Field | Example (`level01.txb` / `level06.txb`) | Meaning |
|---|---|---|---|
| 0 | `terrain_bm` | `moon01.bbm` / `moon03.bbm` | `64×64` planet surface texture (IFF PBM) |
| 1 | `height_bm` | `lev01ter.bbm` | `16×16` terrain heightmap (IFF PBM, raw byte height per grid vertex) |
| 2 | `bmx,bmy` | `5,10` / `8,8` | Grid cell `(org_j = bmx, org_i = bmy)` directly underneath the mine exit |
| 3 | `exit_heading` | `1` / `180` | Heading angle in degrees (`0..359`) rotating terrain around `mine_exit_orient` (combined with fixed pitch `-14.0625°` = `-0x0a00 / 65536` turns) |
| 4 | `sat_bm` | `earth.bbm` / `sun.bbm` | `64×64` sky planet/sun billboard texture (IFF PBM with transparent color) |
| 5 | `sat_head,sat_pitch` | `205,0` / `350,5` | Azimuth & elevation (degrees) of the sky billboard in `surface_orient` frame |
| 6 | `sat_size` | `200` / `300` | World-space radius of sky billboard at distance `1024` u |
| 7 | `sta_head,sta_pitch` | `90,40` / `90,80` | Azimuth & elevation (degrees) of orbital escape destination vector in `surface_orient` frame |

### IFF PBM (`.bbm`) Binary Format
All exit `.bbm` assets (`lev01ter.bbm`, `moon01..04.bbm`, `earth.bbm`, `sun.bbm`) are standard big-endian IFF `FORM` containers of subtype `PBM `:
- `FORM` (4 B) + `uint32_t be_len` + `PBM ` (4 B), followed by 2-byte-padded subchunks (`tag[4]`, `uint32_t be_size`, `data[be_size]`):
  - `BMHD`: `uint16_t w, h`, `int16_t x, y`, `uint8_t nplanes, masking, compression, pad`, `uint16_t transparent_color` (big-endian; `masking == 2` means pixels equal to `transparent_color` are transparent — e.g. `0` in `earth.bbm`, `239` in `sun.bbm`).
  - `CMAP`: `768` bytes of 8-bit `R, G, B` palette triplets (`0..255`, already full 8-bit!).
  - `BODY`: if `compression == 0`, `w × h` raw 8-bit palette indices; if `compression == 1`, standard IFF ByteRun1 RLE (`int8_t n`: `0..127` copy `n+1` bytes, `-1..-127` repeat next byte `1-n` times, `-128` nop).

### Mine Exit Structure POFs in `DESCENT.PIG`
In the registered `DESCENT.PIG` game-data table immediately following `Player_ship` (`pship_off`):
- At `pship_off + 1352` (`4` bytes each, little-endian `int32_t`):
  - `exit_modelnum` (`41`): Intact mine exit hatch/dome structure (`POF[41]`, 1 submodel, 3 `ObjBitmaps`).
  - `destroyed_exit_modelnum` (`42`): Blown-up mine exit crater structure (`POF[42]`, 1 submodel, 3 `ObjBitmaps`).
- Layout between `pship_off` and `exit_modelnum` (`1352` B): `Player_ship` (`132` B) + `Num_cockpits` (`4` B) + `cockpit_bitmap[4]` (`8` B) + `Sounds[250]` (`250` B) + `AltSounds[250]` (`250` B) + `Num_total_object_types` (`4` B) + `ObjType[100]` (`100` B) + `ObjId[100]` (`100` B) + `ObjStrength[100]` (`400` B) + `First_multi_bitmap_num` (`4` B) + `Reactor.n_guns` (`4` B) + `Reactor.gun_points[4]` (`48` B) + `Reactor.gun_dirs[4]` (`48` B) = `1352` B.
