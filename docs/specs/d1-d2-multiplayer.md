# Descent 64 — D1 + D2 & Multiplayer-First Architecture Spec

Status: revision 1 (clean-room MIT C99).

## 1. Unified Descent 1 & Descent 2 Engine

One engine (`engine/`), one data-driven frontend (`engine/ui/`), and one
fixed-point C99 game simulation (`game/`) serve both **Descent 1** (v1.4a
shareware & registered, 30 mines + `CHAOS.HOG`) and **Descent 2** (v1.1,
30 mines across 6 planet palettes + `d2-2plyr.hog` / `d2chaos.hog`).

- The cooker (`tools/cook/`) tags every pack manifest with `D64_GAME_D1`,
  `D64_GAME_D2`, or `D64_GAME_SYNTH`.
- Game differences (weapons, robot behaviours, doors/triggers/switches,
  afterburner, headlight, Thief/Guide-Bot, planet palettes, briefing/UI
  lumps) are driven by cooked tables in `D64F` rather than separate engines.

## 2. Multiplayer-First Simulation Contract (`build64` model)

No singleton player globals exist anywhere in `game/` or `engine/`.

### 2.1 Modes (`d64_match_mode_t`)
- `D64_MODE_SOLO` — 1 player, full campaign progression.
- `D64_MODE_COOP` — 2..8 players sharing the mine against robots; keys and
  reactor countdown are shared; optional friendly fire; players respawn at
  safe start segments after `D64_RESPAWN_TICKS` (60 ticks = 2 s).
- `D64_MODE_ANARCHY` — 2..8 players free-for-all Deathmatch; robots disabled
  (unless `flags & D64_MATCH_ROBOTS`); player-vs-player weapon hits award
  frags (`kills`), track `deaths`, and drop shield/weapon pickups; frag limit
  and time limit supported.
- `D64_MODE_TEAM_ANARCHY` — 2-team Deathmatch (Blue vs Red) with team scores.

### 2.2 Input Command (`d64_input_t`)
Every player's per-tick control intent is represented by a compact 12-byte
deterministic struct (`d64_input_t`), identical for:
- Local N64 controllers 1..4 (solo & split-screen)
- Deterministic selftest autopilot
- SC64 USB QuakeWorld upstream `CMD` packets (`net` TLB code unit)

### 2.3 Split-Screen & Online Play
- **Local split-screen (`split` TLB unit)**:
  - Stock 4 MiB: 2-player stacked (`320x120` each).
  - 8 MiB Expansion Pak: 2-player (`640x200` each) or 4-player quad
    (`320x200` each at `640x400i`), sharing the loaded mine and texture bank.
  - **Aspect-Preserving Viewport Projection (Zero Squashing)**:
    - The full framebuffer `(full_w, full_h)` spans a physical `4:3` display (`full_w` maps to width `4`, `full_h` maps to height `3`).
    - Because the GPU projects `sx = mid_x + (cx/cz) * (focal_x / 160) * (vp.w / 2)` and `sy = mid_y - (cy/cz) * (focal_y / 120) * (vp.h / 2)`, physical horizontal and vertical scales match **iff**:
      `focal_x * (vp.w / full_w) == focal_y * (vp.h / full_h)`.
    - Helper `d64_compute_view_focal(vp, full_w, full_h, &focal_x, &focal_y)`:
      - For full-screen or 4:3-proportioned viewports (`vp.w * full_h == vp.h * full_w`, e.g. 1P full `320×240` / `640×400` or 4P quad `320×200`), returns canonical `focal_x = 213 * D64_FIX_ONE`, `focal_y = 213 * D64_FIX_ONE`.
      - For wide stacked 2P splitscreen (`vp.w * full_h > vp.h * full_w`, e.g. `320×119` or `640×199`): widen horizontal FOV slightly (`focal_x = 160 * D64_FIX_ONE`, ~90° HFOV) and compute `focal_y = (focal_x * vp.w * full_h) / (vp.h * full_w)` (~`320 * D64_FIX_ONE`, ~48° VFOV), yielding exact 1:1 physical aspect ratio (circular tunnels, un-squashed robots/doors, comfortable vertical view).
      - For narrower/square viewports (`vp.w * full_h < vp.h * full_w`, e.g. 3D briefing preview `108×108`): keep `focal_y = 213 * D64_FIX_ONE` and compute `focal_x = (focal_y * vp.h * full_w) / (vp.w * full_h)`.
    - **Portal Culling Parity (`engine/render/portal.c`)**: `project_portal_rect()` MUST use the exact same `(focal_x, focal_y)` (computed by `d64_compute_view_focal()` from `(vp, sys_display_width(), sys_display_height())`) so portal clipping matches the 3D rasterizer 1:1 in splitscreen!
- **Online QuakeWorld client/server (`net` TLB unit, `build64` D26 model)**:
  - Authoritative 30 Hz host server (`d64-server`) + thin N64 client over
    SummerCart64 USB datatype `0x40` (IEEE CRC-32 framed) via PC bridge.
  - Client-side movement prediction (`d64_game_predict_player`) + server
    snapshot reconciliation + audio/HUD event capture (`d64_qw_capture_t`).

## 3. Music & Audio (`libn64midi`)

- Music links the standalone MIT C99 static library `libn64midi`,
  using its 16-voice General MIDI + SoundFont 2.01
  sequencer and B64A 4-bit ADPCM mixer (`rsp_n64midi.S` on N64, bit-exact C
  executor on host).
- Descent 1 & 2 `.HMP` music lumps are converted at cook time to SMF and
  packed into `D64_FID_MIDD` + `D64_FID_MIDB` inside `descent64.pack`.
- Dedicated static `midi` pool (`96 KiB`) holds the active song row on stock
  4 MiB RDRAM with zero post-boot heap allocations.
