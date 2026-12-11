# Behavioral Spec: Flashcart SD Card Streaming Music (Redbook / WAV)

**Scope:** Clean-room specification for optional zero-heap SD card music streaming (`plat/n64/sd_music.{h,c}`, `plat/host/sd_music.c`, `engine/snd/sd_wav.{h,c}`, `tools/cook/rip_cd_audio.py`) integrated with `engine/snd/music.c` and `plat/n64/snd.c`. Falls back seamlessly to `libn64midi` General MIDI whenever no flashcart SD card or matching audio track is present.

---

## 1. Zero-Heap, Zero-`FILE` Flashcart SD Backend (`plat/n64/sd_music.c`)

- **Strict ELF & Memory Gates**:
  - MUST NOT call `debug_init_sdfs()`, `fat_mount()`, `fopen()`, `printf()`, or `malloc()` (which violate `fmt-link-gate.py` or `post_boot_allocations=0`).
  - Instead, link directly against libdragon's `libcart` (`<libcart/cart.h>`: `cart_init()`, `cart_card_init()`, `cart_card_rd_dram()`) and ChaN FatFs (`<fatfs/ff.h>` + `<fatfs/diskio.h>`: `f_mount()`, `f_open()`, `f_read()`, `f_lseek()`, `f_close()`) by providing a minimal 5-function static `diskio` bridge (`disk_initialize`, `disk_status`, `disk_read`, `disk_write`, `disk_ioctl`) plus `get_fattime()` (returning a fixed constant timestamp).
  - Supports **SummerCart64**, **EverDrive-64 (X5/X7/v2/v3)**, and **64Drive** automatically via `libcart`, with FAT16, FAT32, and exFAT (`FF_FS_EXFAT = 1`, `FF_USE_LFN = 1` static).
  - On plain N64 carts or emulators without flashcart hardware (e.g., `ares`), `cart_init()` returns `< 0` (`CART_NULL`); `sys_sd_music_init()` logs `sd_music: no flashcart SD, using GM MIDI` and immediately marks SD unavailable with zero delay or crash.
- **Static Allocation Inside `D64_MEM_audio`**:
  - All FatFs state (`static FATFS g_sd_fs; static FIL g_sd_fil;`), a 16-byte-aligned 512 B bounce sector (`static uint8_t g_sd_sec[512] __attribute__((aligned(16)));`), and a **16 KiB** (`16384 B`) stream input buffer (`static uint8_t *g_sd_buf` carved from `D64_MEM_audio` during `sys_snd_init` before heap freeze) have **zero post-boot heap allocations**.
  - Note: `D64_MEM_audio` (`128 KiB`) currently uses only ~7.5 KiB, leaving >100 KiB spare after carving 16 KiB for the SD stream buffer.
- **Cache & PI-Bus Coherency**:
  - `disk_read()` calls `data_cache_hit_writeback_invalidate()` on any DMA destination buffer before/after `cart_card_rd_dram()`. If FatFs passes a buffer not 16-byte aligned, read sector-by-sector through the 16-byte-aligned `g_sd_sec[512]` bounce buffer and `memcpy`.
  - When an SD stream is actively playing, `libn64midi` is paused (so zero cart ROM PI DMAs compete with SD reads during normal gameplay).

---

## 2. Supported Audio Formats (`engine/snd/sd_wav.{h,c}`)

Pure C99 RIFF `.WAV` streaming decoder shared identically between N64 and host (`plat/host/`):
- Parses RIFF/`WAVE` chunks (`fmt ` and `data`, skipping unknown chunks like `LIST`/`fact`/`JUNK`).
- Supported `wFormatTag` encodings:
  1. **`0x0001` (Uncompressed PCM)**:
     - `channels`: `1` (mono) or `2` (stereo).
     - `bits_per_sample`: `8` (unsigned 8-bit) or `16` (signed 16-bit LE).
     - `sample_rate`: any rate from `8,000` to `48,000 Hz` (resampled on the fly via Q16.16 phase accumulator to output `SND_RATE = 11,025 Hz`).
  2. **`0x0011` (Standard Microsoft IMA-ADPCM WAV — recommended for N64!)**:
     - `channels`: `1` (mono) or `2` (stereo), `bits_per_sample == 4`, `block_align >= 4 * channels`.
     - Standard MS IMA-ADPCM block layout:
       - Per-channel 4-byte block header: `{ int16_t pred_le; uint8_t step_idx; uint8_t reserved; }`.
       - For stereo (`channels == 2`), nibbles are interleaved in **4-byte (8-sample) words per channel** (4 bytes Left = 8 samples, then 4 bytes Right = 8 samples, repeating to end of block).
       - For mono (`channels == 1`), sequential bytes, low nibble first.
     - Typical size at `22,050 Hz` stereo IMA-ADPCM: **~22 KB/s** (~5 MiB for a 4-minute track, ~35 MiB for the entire Descent 2 Redbook CD soundtrack), using <1% CPU on VR4300.
- **Seamless Looping**: when `data_pos >= data_size` and `loop != 0`, seek back to `data_offset` and reset ADPCM block state cleanly.
- **Volume**: scales decoded stereo `int16_t` samples by `g_music_vol` (`0..255`), matching `libn64midi` loudness, and mixes additively into the stereo AI buffer alongside all 8 3D SFX voices with saturation clamping to `[-32768, 32767]`.

---

## 3. SD Card Directory & Track Resolution Order

When `d64_music_play(song_name, loop, restart)` is called (with `song_name` case-folded to lowercase, e.g. `"descent"`, `"briefing"`, `"credits"`, `"game01"`..`"game22"`):
1. Determine game subfolder from manifest flags:
   - `D64_GAME_FLAG_D2`: search `"0:/descent64/music/d2/"`, then fallback `"0:/descent64/music/"`.
   - `D64_GAME_FLAG_D1`: search `"0:/descent64/music/d1/"`, then fallback `"0:/descent64/music/"`.
2. Try opening candidate files in order (first match wins):
   - `<dir><song_name>.wav` (e.g. `0:/descent64/music/d2/descent.wav`, `game01.wav`)
   - If `D64_GAME_FLAG_D2` (authentic Descent 2 Redbook CD track layout, Tracks `02`–`09`):
     - `"descent"` / `"briefing"` / `"credits"` -> `<dir>track02.wav`
     - `"game01"`..`"game22"` (or `d64_music_play_level(level_idx)`): maps `(level_idx % 7) + 3` -> `<dir>track03.wav` .. `<dir>track09.wav`!
   - If `D64_GAME_FLAG_D1`:
     - `"descent"` -> `<dir>track02.wav`
     - `"game01"`..`"game22"` -> `<dir>track<NN>.wav` (where `NN = 03..24`)
3. If a valid `.wav` opens: stop `libn64midi` and stream from SD card.
4. If no file matches (or SD is absent / read error mid-track): close the SD stream cleanly and fall back immediately to `libn64midi` (`d64_music_play`) with zero crash or silence.

---

## 4. Host Testability & Redbook CD Ripper Utility

- **Host backend (`plat/host/sd_music.c`)**:
  - Reads optional environment variable `D64_SD_MUSIC_DIR`; when set, maps `"0:/descent64/music/"` to `$D64_SD_MUSIC_DIR/` and exercises the **exact same** `engine/snd/sd_wav.c` parser/decoder/resampler/looper!
  - Unit test in `selftest` (or dedicated host test) verifies PCM 16-bit stereo AND MS IMA-ADPCM stereo WAV decoding, resampling, volume scaling, looping, and clean fallback to GM MIDI when absent.
- **CD-Audio Extraction Helper (`tools/cook/rip_cd_audio.py`)**:
  - Clean-room MIT Python 3 CLI utility that parses a standard `.cue`/`.inst` + raw Redbook CD `.bin`/`.gog` image (e.g., Descent 2 CD Tracks 02–09), downsamples 44,100 Hz stereo PCM to 22,050 Hz stereo **MS IMA-ADPCM `.wav`** (pure Python, zero external dependencies — or optional `--pcm` flag!), and writes `track02.wav`..`track09.wav` ready to copy to `sd:/descent64/music/d2/`.

---

## 5. User-Selectable Music Mode (SD Auto vs Forced MIDI vs Off)

- Extend `d64_options_t` (`include/d64/game.h`) with `uint8_t music_source` (reclaiming the existing `pad` byte, keeping `sizeof(d64_options_t) == 4` and SRAM roster compatibility intact!):
  - `D64_MUSIC_SRC_AUTO = 0u` — Default: stream from flashcart SD card if a matching `.wav` exists, else fall back to `libn64midi` GM MIDI.
  - `D64_MUSIC_SRC_MIDI = 1u` — Force `libn64midi` GM MIDI even when SD soundtrack files exist on the flashcart!
- In **Options** (`engine/ui/front.c`) and **Pause** (`engine/core/app.c`), cycle the `MUSIC` row cleanly through **3 states** (Left/Right/A):
  1. `SD + MIDI` (`music_on = 1, music_source = D64_MUSIC_SRC_AUTO`) — displays `SD WAV` when actively streaming from SD or `AUTO (SD)` when SD idle/absent.
  2. `MIDI ONLY` (`music_on = 1, music_source = D64_MUSIC_SRC_MIDI`) — forces `libn64midi` GM MIDI immediately!
  3. `OFF` (`music_on = 0`)
- **Live Switch (`d64_music_apply_options()`)**:
  - `engine/snd/music.c` remembers the last requested song (`last_song_name`, `last_level_idx`, `last_is_level`, `last_loop`).
  - Whenever `music_on` or `music_source` changes in Options or Pause, immediately close any active SD stream (when switching to `MIDI ONLY` or `OFF`) and re-trigger playback of the current song/level using the newly chosen source — no restart or level reload needed!
  - Persist `music_source` in SRAM pilot options (`engine/save/save.c`, using a free bit in `opts_flags` while staying backwards-compatible with existing saves!).


## Separate Redbook vs Pre-Rendered MIDI-WAV Selection (`D64_MUSIC_SRC_SD_MIDI`)

- Extend `d64_options_t.music_source` with a third non-muted source (`D64_MUSIC_SRC_SD_MIDI = 2u`):
  - `D64_MUSIC_SRC_AUTO (0)`: `"SD: REDBOOK"` (on D2: probes `/descent64/music/d2/trackNN.wav` first, then `/descent64/music/d2/<song>.wav`, then `/descent64/music/d2_midi/<song>.wav`, then live N64 MIDI; on D1: probes `/descent64/music/d1/<song>.wav` then `trackNN.wav`, then live N64 MIDI).
  - `D64_MUSIC_SRC_SD_MIDI (2)`: `"SD: MIDI WAV"` (on D2: probes `/descent64/music/d2_midi/<song>.wav` first; on D1: probes `/descent64/music/d1/<song>.wav` first; falls back to live N64 MIDI if missing).
  - `D64_MUSIC_SRC_MIDI (1)`: `"MIDI ONLY"` (forces live `libn64midi` synth even when SD WAVs exist).
  - `music_on = 0`: `"OFF"`.
- Persist `music_source` (`0..2`) cleanly in the existing 2-bit SRAM options field (`bits 4..5` of `pilot.options_flags` in `save.c` — zero SRAM layout change!).
