# Descent 64 (`descent64`)

Clean-room MIT-licensed C99 Nintendo 64 engine by **daevangelion** targeting **Descent 1** (Shareware & Registered v1.4a) and **Descent 2** game data.

> **No copyrighted game assets are distributed in this repository.** Bring your own Descent 1 files (either the original Shareware v1.4 `desc14sw` package or a legally owned Registered v1.4a copy from GOG/CD) and patch a playable `.z64` ROM locally or directly in your browser.

---

## Browser ROM Patcher (`web/`)

Live patcher: **[https://daevangelion.github.io/descent64/](https://daevangelion.github.io/descent64/)**

`web/` contains a zero-backend, 100% client-side **WebAssembly ROM patcher** (`descent64-patcher.wasm`, compiled from strict C99 with `clang --target=wasm32`) published via GitHub Pages:

- Drop **`DESCENT.HOG` + `DESCENT.PIG`** (Registered v1.4a or Shareware v1.4 `desc14sw`), or a **`.zip` / `.tar.gz`** archive.
- Cooks levels, 64×64 CI4 textures, POF 3D models, animated billboards, destructible displays, exterior exit terrain, 4-bit IMA-ADPCM SFX, briefings, and General MIDI music (using the MIT-licensed `FluidR3_GM` pre-baked bank `web/gm_bank.bin`) entirely in your browser in under 1 second.
- Splices the cooked pack into the MIT clean-room base ROM (`web/descent64-base.z64`) and downloads your playable `descent64.z64`.

---

## Features & Architecture

- **Strict clean-room MIT C99** — zero third-party GPL or non-commercial game code; every source file carries an MIT/Unlicense SPDX header enforced by `make provcheck`. See [docs/PROVENANCE.md](docs/PROVENANCE.md) and [docs/provenance-audit.md](docs/provenance-audit.md).
- **4 MiB Stock N64 Required, 8 MiB Expansion Pak Optional**:
  - Static RDRAM bank-carved pools (`include/d64/pools.def`) with strict Bank 2 (`fb`) vs Bank 3 (`zbuf`) separation.
  - Wrapped heap frozen after boot (`post_boot_allocations=0`).
  - Cold code paged through 4 KiB `tlbcode` units (`engine/code/units.def`).
  - Native RSP 3D microcode (`plat/n64/gpu/rsp_d3gpu.S`, zero Tiny3D).
  - Expansion Pak unlocks triple-buffered async framebuffers, `640x240` / `640x400i`, and 2P split-screen.
- **Authentic Descent 1 Gameplay & Visuals**:
  - Full 6-DOF fixed-point Q16.16 flight, wall/door collision, portal visibility culling, animated `WallAnims` cutout doors, `ECLIP` animated walls/fans/grills, destructible monitors/displays, 4-stage exit tunnel + cratered planet exterior escape sequence.
  - Authentic weapon shapes & FX: dual-core translucent Lasers (L1–L4) & dual piercing Fusion bolts, `sprdblob` Spreadfire, animated `plasblob` Plasma & Smart Missile children, shootable animated `pbomb` Proximity Mines, distinct Concussion/Homing/Smart/Mega POF missiles with thruster exhaust, per-weapon impact sparks & muzzle flashes, and 3D exploding robot debris.
  - 28-sound 4-bit IMA-ADPCM SFX bank with 8-voice 3D stereo attenuation + 16-voice General MIDI music via `libn64midi`.
- **32 KiB Battery-Backed SRAM Saves & Pilot Roster (`sram256k`)**:
  - Power-loss-safe double-buffered 4-pilot roster (callsign editor, unlocked-level replay, per-level best scores/times, persisted options) plus 5 compact delta-encoded mid-level save slots (`<= 5 KiB` each, CRC32-verified).
- **Multiplayer-First (`include/d64/net.h`, `game/game.c`)**:
  - Solo, Co-op, Anarchy Deathmatch, and Team Anarchy (`1..8` players), split-screen, and deterministic input-driven simulation (`d64_input_t`, `d64_game_predict_player`).

---

## Repository Layout

- `include/d64/` — shared C99 headers (`pools.def`, `pack.h`, `save.h`, `net.h`, `game.h`, `gpu.h`)
- `engine/` — core spine, static bank pools, `tlbcode` units, PI DMA, resource loader, portal renderer, 32 KiB SRAM save system, `libn64midi` driver, frontend UI
- `game/` — fixed-point Q16.16 6-DOF flight, collision, combat, AI, Co-op & Anarchy multiplayer
- `plat/n64/` — N64 HAL, `rba_ld` bank-separated surfaces, frozen heap, `rsp_d3gpu.S`, `crashqr`
- `plat/host/` — 32-bit `-m32` deterministic host backend
- `tools/cook/` — offline C99 cooker (`cook_pack`, `d64_formats`, `d64_midi_cook`, `bake_gmbk.py`, `pack_midi.py`)
- `tools/wasm/` — freestanding `wasm32` runtime, ROM patcher entrypoint, and Node.js test harness
- `tools/run/` — `provcheck.py`, `size_gate.py`, `fmt-link-gate.py`, `unit-refs.py`, `ares.sh`
- `web/` — static client-side WebAssembly ROM patcher (GitHub Pages ready)
- `docs/` — [PROVENANCE.md](docs/PROVENANCE.md), behavioral specs (`docs/specs/`), and binary format specs (`docs/formats/`)

---

## Building

Configure toolchain and data paths via environment variables or `make` overrides:

| Variable | Default | Purpose |
|---|---|---|
| `BUILD_DIR` | `build` | Output build directory |
| `N64_INST` | `/opt/libdragon` | Pinned libdragon `tlbcode` SDK install |
| `N64_GCCPREFIX` | `/opt/mips64-toolchain` | MIPS64 GCC cross-toolchain prefix |
| `N64MIDI_DIR` | `../n64midi` | Standalone MIT `libn64midi` checkout |
| `D64_DATA` | `data/d1` | Directory containing your `DESCENT.HOG` & `DESCENT.PIG` |
| `ARES_BIN` | `ares` | Path to patched `ares` emulator for automated N64 tests |

```bash
make provcheck          # verify MIT SPDX headers, clean-room provenance & no path leaks
make unit               # host -m32 deterministic 4MB + 8MB selftest
make cook               # cook game data (+ HMP MIDI) into descent64.pack
make rom                # build descent64.z64 + size/fmt/unit-refs gates
make web                # build web/descent64-patcher.wasm + web/descent64-base.z64
make test-ares-4mb      # ares SELFTEST on stock 4 MiB N64
make test-ares-8mb      # ares SELFTEST on 8 MiB Expansion Pak (640x400 + split-screen)
```

For a 100% data-free synthetic ROM build:

```bash
make DESCENT_BAKE_SYNTH=1 BUILD_DIR=build/synth unit rom
```

## License

Engine, tools, and web patcher: **MIT License** — Copyright (c) 2026 **daevangelion** ([LICENSE](LICENSE)).  
Pre-baked GM instrument bank (`web/gm_bank.bin`): derived from **FluidR3_GM.sf2** under the **MIT License** ([web/FluidR3_GM-LICENSE.txt](web/FluidR3_GM-LICENSE.txt)).
