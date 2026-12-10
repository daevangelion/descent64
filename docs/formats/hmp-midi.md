# Binary Format Spec: HMI `.HMP` & Cooked `libn64midi` (`MIDD` / `MIDB`)

**Scope:** Clean-room format specification for HMI MIDI (`.HMP`) song files in Descent 1 & 2 and the cooked `MIDD`/`MIDB` lumps played by `libn64midi`.

---

## 1. HMI `.HMP` Container (`n64midi/tools/n64midi_cook/hmp.py`)

- Magic: `"HMIMIDIP"` (`8` bytes) followed by version suffix (`"013195"` on v2 or NUL padding on v1).
- Header fields (LE `uint32_t`):
  - `0x30`: Track count (`num_tracks`, up to 32)
  - `0x34`: Source MIDI division metadata (`120`/`192`/`480`; NOT used for HMP playback timing!)
  - `0x38`: Real-time ticks per second (`tps`, always `120` ticks/sec in Descent 1). When converting to SMF, set `MThd` division = `tps` (`120`) and Track 0 tempo = `1,000,000 µs/quarter` (`60 BPM`, `FF 51 03 0F 42 40`) so every delta tick advances by exactly `1 / tps` seconds.
  - `0x3C`: Total song duration in seconds (sanity check: `max_track_ticks / tps ≈ hdr_dur`).
- Track chunks:
  - `uint32_t chunk_num`, `uint32_t chunk_len`, `uint32_t track_num`, followed by event stream.
  - **Delta-time encoding**: inverted-MSB variable-length quantity (bit 7 = **1** terminates the VLQ, bit 7 = **0** continues; 7-bit payload accumulated LSB-first).
  - **MIDI events**: standard MIDI channel messages (`0x80..0xEF`, no running status) and meta events (`0xFF <type> <smf_vlq_len> <data>`, where `<smf_vlq_len>` uses standard MSB-continuation SMF VLQ, NOT HMI VLQ). Skip HMI internal loop/branch controllers (`CC 110..119`) while preserving their delta time onto the following event.
  - **Device-table filtering**: HMI track headers carry a `0x80`-bitmask device table; tracks lacking General MIDI (`0xA000`) routing are filtered out at cook time so OPL/MT-32 duplicate tracks do not bloat song rows.

---

## 2. Cooked `MIDD` & `MIDB` Lumps (`libn64midi`)

### 2.1 `MIDD` (Song Directory & Stripped SMF Records, `D64_FID_MIDD = 0x05`)
- Big-endian directory mapping song names (`DESCENT`, `BRIEFING`, `CREDITS`, `ENDLEVEL`, `ENDGAME`, `GAME01..07`) to 16-byte-aligned records.
- Each song record fits inside the fixed **96 KiB** (`98,304 B`) `midi` RDRAM pool and contains:
  - Per-song program/region table (MIDI note/velocity ranges, root pitch, DAHDSR envelope parameters, loop points, ADPCM history `h1, h2`, and `MIDB` byte offsets).
  - Stripped SMF event stream (with optional redundant CC thinning when approaching the 96 KiB ceiling).

### 2.2 `MIDB` (B64A 4-Bit ADPCM Sample Bank, `D64_FID_MIDB = 0x06`)
- Remains on cartridge ROM; streamed on-demand via `d64_io_read_sync`.
- Encoded in **B64A 4-bit ADPCM** (`9` bytes per 16 samples):
  - Byte `0`: `(filter << 4) | shift` (`filter` selects one of 5 fixed 2nd-order predictor pairs `(k0, k1) = (0,0), (60,0), (115,-52), (98,-55), (122,-60)`).
  - Bytes `1..8`: 16 signed 4-bit residuals packed MSB-first.
  - Decoded bit-exact in C99 (`n64midi/src/mix.c`) and N64 RSP (`n64midi/src/rsp_n64midi.S`).
