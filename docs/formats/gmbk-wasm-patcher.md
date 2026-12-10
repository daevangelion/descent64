# Binary Format & Architecture Spec: C99 MIDI Cooker (`GMBK`) & WebAssembly ROM Patcher

**Scope:** Clean-room specification for:
1. Pre-baked MIT General MIDI instrument bank (`GMBK` v1, derived from MIT `FluidR3_GM.sf2`) + pure C99 HMP→SMF→`MIDD`/`MIDB` music cooker (`tools/cook/d64_midi_cook.{h,c}`),
2. In-memory ROM cooker & `rompak` `TOC0` splicer (`tools/cook/cook_pack.c`),
3. Freestanding `clang --target=wasm32` C99 WebAssembly ROM patcher (`tools/wasm/`),
4. Zero-backend client-side web patcher (`web/`).

---

## 1. Pre-Baked MIT General MIDI Instrument Bank (`GMBK` v1)

To keep the browser WASM patcher tiny (`< 100 KiB` WASM) and avoid shipping a 148 MiB `.sf2` file, a host helper script (`tools/cook/bake_gmbk.py`, MIT) pre-bakes a compact **`GMBK` v1** binary bank from MIT-licensed **`FluidR3_GM.sf2`** (with `FluidR3_GM-LICENSE.txt` distributed alongside it).

### `GMBK` v1 Binary Schema (Big-Endian, 16-Byte Aligned)
- **Header (`32 B`)**:
  - `0..3`: `uint32_t magic` = `0x474D424Bu` (`"GMBK"`)
  - `4..7`: `uint32_t version` = `1u`
  - `8..11`: `uint32_t nprog` (count of program entries, melodic `0..127` + drum bank `bank=128, prog=0`)
  - `12..15`: `uint32_t nreg` (count of 24-byte `n64midi` region descriptors)
  - `16..19`: `uint32_t nsamp` (count of 24-byte sample descriptors)
  - `20..23`: `uint32_t adpcm_bytes` (byte size of concatenated 16-byte-aligned B64A 4-bit ADPCM sample blobs)
  - `24..31`: `uint32_t pad[2]`
- **Programs (`nprog × 8 B`)**: exact `n64midi` program record `{ u8 bank (0 or 128), u8 prog (0..127), u16 first_region, u16 nregions, u16 pad }`.
- **Regions (`nreg × 24 B`)**: exact `n64midi` region record (key lo/hi, sample index, root key, fine tune, pan, attenuation, ADSR envelope, loop/exclusive flags — identical byte-for-byte to `MIDS` regions!).
- **Samples (`nsamp × 24 B`)**: exact `n64midi` sample descriptor `{ u32 adpcm_off (relative to adpcm_base), u32 reserved_row_off (0), u32 nsamples, u32 loop_start, u32 loop_end, u32 sample_rate }`.
- **ADPCM Blobs (`adpcm_bytes`, starting at 16-byte-aligned offset after Samples)**: 4-bit B64A ADPCM frames (`((((nsamples + 15) >> 4) * 9) + 15) & ~15` bytes per sample).

### C99 HMP→SMF→`MIDD`/`MIDB` Compiler (`tools/cook/d64_midi_cook.{h,c}`)
- Pure strict C99 (`-std=c99`), zero external libraries:
  1. Extracts up to 12 `.hmp` songs from `DESCENT.HOG` (`descent.hmp`, `briefing.hmp`, `credits.hmp`, `endlevel.hmp`, `endgame.hmp`, `game01..07.hmp`, plus Shareware `game0..4.hmp` aliased to `GAME01..05`).
  2. Converts each HMP to clean SMF tracks per `docs/formats/hmp-midi.md`:
     - Header `+0x38` = real-time ticks per second (default `120`), emitting `Set Tempo = 500000 us` (`120 BPM`) with `division = ticks_per_sec / 2` (`60` ppqn -> exact 120 ticks/sec!).
     - HMP reversed VLQ delta times (`bit 7 == 1` terminates!) converted to standard SMF VLQ delta times (`bit 7 == 0` terminates!).
     - Standard SMF VLQ meta-event lengths (`0xFF <type> <smf_vlq_len> <payload>`), skipping HMI loop/branch controllers (`CC 110..119`).
  3. Scans every song's tracks for used `(bank=0, program)` and channel-9 drum `(bank=128, key)` notes.
  4. Slices ONLY the referenced programs, regions, and B64A samples from `GMBK` (or from a compact built-in C99 procedural B64A triangle/pulse/noise GM fallback bank when `gmbk == NULL`!) into a per-song `MIDS` record (`<= 98,304 B` `N64MIDI_ROW_MAX` budget, dropping lowest-priority duplicate regions only if needed to stay under 96 KiB).
  5. Deduplicates shared B64A samples across all songs into a single `MIDB` lump (`D64_FID_MIDB = 0x06`) and writes the `MIDD` directory + song rows (`D64_FID_MIDD = 0x05`) directly into the `D64F` pack!

---

## 2. In-Memory Pack Cooker & N64 `rompak` `TOC0` Splicer

### In-Memory Cooking Entry Point
- `d64_cook_pack_mem(const uint8_t *hog, size_t hog_len, const uint8_t *pig, size_t pig_len, const uint8_t *gmbk, size_t gmbk_len, int synth_mode, uint8_t **out_pack, size_t *out_len, d64_cook_info_t *info)`:
  - Auto-detects Registered D1 v1.4a (`pig->data_off >= 0x10000`) vs Shareware D1 (`pig->data_off == 0` + `bitmaps.bin` in HOG) vs Synth mode.
  - Produces a complete big-endian, 16-byte-aligned `D64F` pack (including `MIDD` and `MIDB`!) in memory.

### N64 ROM Splicing (`d64_patch_rom_mem`)
Libdragon's `n64tool` places a `TOC0` table inside `0x1000..0x5000` of `descent64-base.z64` (the 100% MIT synth ROM):
- Magic `"TOC0"` (4 B), random cookie (4 B), `toc_size` (`u32_be`), `entry_size` (`u16_be`, `64`), `num_entries` (`u16_be`).
- Each 64-byte entry: `uint32_t offset`, `uint32_t size`, `char name[56]`.
- Entry `"descent64.pack"` sits at `offset = 0x00101000` (`1,052,672`).

`d64_patch_rom_mem(base_rom, base_len, pack, pack_len, &out_rom, &out_len)`:
1. Scan `base_rom[0x1000 .. 0x5000]` at 16-byte steps for `"TOC0"`, locate entry ending in `".pack"`, read its `pack_off` (`0x101000`).
2. Verify `pack_off <= base_len` and `pack_off + pack_len <= 64 * 1024 * 1024` (64 MiB N64 cart limit).
3. Allocate `out_len = (pack_off + pack_len + 255u) & ~255u`, copy `base_rom[0..pack_off]`, copy `pack[0..pack_len]`, zero-pad trailing alignment bytes.
4. Update the `TOC0` entry's big-endian `size` field to `(uint32_t)pack_len`.
5. Return `0` on success.

---

## 3. Freestanding WebAssembly Build (`tools/wasm/`)

- Built directly with `clang --target=wasm32 -O2 -nostdlib -Wl,--no-entry -Wl,--initial-memory=134217728 -Wl,--max-memory=268435456` (128 MiB initial / 256 MiB max linear memory — ample for Registered HOG + PIG + cooked 26 MiB pack + 27 MiB output ROM!).
- `tools/wasm/wasm_libc.c`: minimal clean-room MIT C99 freestanding runtime (`malloc`/`calloc`/`realloc`/`free` arena allocator with `wasm_reset()`, `memcpy`/`memmove`/`memset`/`memcmp`, string/number parsing `strlen`/`strcmp`/`strchr`/`strstr`/`strtol`/`strtod`, minimal `snprintf`/`printf` forwarding to imported JS `env.wasm_log(ptr, len)`, and pure C99 `sqrt`/`sin`/`cos`/`fabs`/`floor`/`pow`).
- `tools/wasm/patcher_wasm.c`: exports:
  - `void *wasm_alloc(size_t n)`
  - `void wasm_reset(void)`
  - `int wasm_patch_rom(const uint8_t *base_rom, size_t base_len, const uint8_t *hog, size_t hog_len, const uint8_t *pig, size_t pig_len, const uint8_t *gmbk, size_t gmbk_len, uint32_t *out_ptr, uint32_t *out_len, uint32_t *out_edition, uint32_t *out_levels)`
- Host test harness (`tools/wasm/test_wasm.mjs`) runs `descent64-patcher.wasm` under `node` on real Registered and/or Shareware files and writes the patched `.z64` for `ares` verification!

---

## 4. Client-Side Web Patcher (`web/`)

- Static files only (`web/index.html`, `web/style.css`, `web/patcher.js`, `web/descent64-patcher.wasm`, `web/descent64-base.z64`, `web/gm_bank.bin`, `web/FluidR3_GM-LICENSE.txt`). Zero external CDNs, zero backend server, GitHub Pages ready.
- Accepts user-provided files via drag-and-drop or file picker:
  - Direct `DESCENT.HOG` + `DESCENT.PIG` (Registered v1.4a GOG/CD or Shareware v1.4 `desc14sw`), OR
  - `.zip` / `.tar.gz` / `.tgz` archive (parsed client-side in pure JS using native browser `DecompressionStream('deflate-raw')` / `DecompressionStream('gzip')` to extract `DESCENT.HOG` and `DESCENT.PIG`!).
- Runs `wasm_patch_rom()` entirely inside the user's browser, computes SHA-256 via WebCrypto `crypto.subtle.digest`, displays detected edition + level count + ROM size, and triggers download of `descent64.z64`.
- Copyright & authorship notice: clean-room MIT engine by **`daevangelion`**; no copyrighted Descent assets hosted or distributed.

---

## 5. Descent 2 In-Memory & WebAssembly Patcher Extension

- **In-Memory Virtual File Set (`tools/cook/d64_cook.h`, `tools/cook/cook_pack.c`)**:
  - `typedef struct { const char *name; const uint8_t *data; size_t len; } d64_cook_vfile_t;`
  - `int d64_cook_pack_d2_mem(const d64_cook_vfile_t *files, size_t nfiles, const uint8_t *gmbk, size_t gmbk_len, uint8_t **out_pack, size_t *out_len, d64_cook_info_t *info);`
  - Accepts `DESCENT2.HOG` (required), `DESCENT2.HAM` (required), `DESCENT2.S11` (or `DESCENT2.S22`, optional), and planet `.PIG` files (`GROUPA.PIG` required; `WATER.PIG`, `FIRE.PIG`, `ICE.PIG`, `ALIEN1.PIG`, `ALIEN2.PIG` matched case-insensitively with `GROUPA.PIG` fallback).
  - Reuses the exact same `cook_pack.c` Descent 2 pipeline (`d2.mn2` 24 main + 6 secret levels, 6 planet palettes/PIGs, 66 robots, 7 reactors, `DSND` ADPCM SFX, pure-C99 `HMP->MIDD/MIDB` from `GMBK`, D2 UI/briefings) with zero filesystem calls.
- **WASM Exports (`tools/wasm/patcher_wasm.c`)**:
  - Keep existing `wasm_alloc`, `wasm_reset`, `wasm_patch_rom` unchanged for D1.
  - Add:
    - `void wasm_d2_clear(void)`
    - `int wasm_d2_add_file(const char *name, const uint8_t *data, uint32_t len)` (stores up to 16 virtual file descriptors in static table, cleared by `wasm_reset()` / `wasm_d2_clear()`)
    - `int wasm_patch_rom_d2(const uint8_t *base_rom, uint32_t base_len, const uint8_t *gmbk, uint32_t gmbk_len, uint32_t *out_ptr, uint32_t *out_len, uint32_t *out_edition, uint32_t *out_levels)`
  - Raise WASM `--max-memory` to `536870912` (`512 MiB`) to comfortably hold all 6 planet `.PIG`s (~30 MiB) + `DESCENT2.HOG`/`HAM`/`S11` (~11 MiB) + cooked 28 MiB pack + 29 MiB patched `.z64`.
- **Browser UI (`web/index.html`, `web/patcher.js`, `tools/wasm/test_wasm.mjs`)**:
  - Auto-detect Descent 2 when `DESCENT2.HOG` + `DESCENT2.HAM` are dropped (individually, via multi-file select, or inside a `.zip`/`.tar.gz`), show per-file status pills for `DESCENT2.HOG`, `DESCENT2.HAM`, `DESCENT2.S11`, and the 6 planet `.PIG`s, run `wasm_patch_rom_d2()`, and download `descent64-d2.z64` (`Descent 2 Registered`, `30 levels`).
  - Keep `test_wasm.mjs` supporting `--d2-dir <path>` in addition to D1 `--hog`/`--pig` and Synth!
