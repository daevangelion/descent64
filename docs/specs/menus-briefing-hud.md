# Behavioral Spec: Menus, Briefings, Pause, Tally & HUD

**Scope:** Clean-room behavioral specification for the `front` TLB code unit (`engine/ui/front.c`), in-game Pause overlay (`engine/core/app.c`), and 3D gameplay HUD (`engine/render/render.c`).

---

## 1. Frontend State Machine (`front` TLB Code Unit)

The entire frontend lives in a 12 KiB (3-page) `tlbcode` unit (`engine/ui/front.o` + `plat/n64/display.o`) that is **completely unloaded during gameplay** so zero frontend code or backdrop RAM remains resident in 4 MiB play. Backdrops (`320×200` CI8 + 512 B RGBA5551 TLUT) stream one at a time into the borrowed `tex` pool; pre-wrapped briefing pages stream into the borrowed `level` pool.

### Authentic Descent 1 Visual Menu Styling (`[spec]`)
- **`menu.pcx`** already displays the large crimson **`DESCENT`** logo across the top (`y = 0..54`) over dark volcanic rock (`y = 55..240`). Do **NOT** cover `menu.pcx` with a large opaque gray rectangle or duplicate `"DESCENT 64"` beneath the logo!
- Render crisp **centered, drop-shadowed typography** (`d64_font_draw_shadow` / `d64_font_draw_centered` with `+1,+1` black shadow `0x0001u` behind foreground text; `scale = 1` with clean spacing or `scale = 2` on primary titles) **directly over `menu.pcx`**!
- **Selection styling**:
  - Unselected items: warm Descent stone-silver (`0xce79u`) with black drop shadow.
  - Selected item: **pulsing bright Descent amber/gold** (smoothly oscillating every ~6 ticks between `0xffe1u` gold and `0xffffu` bright white-gold using a `menu_tick` counter incremented in `front_draw`/`front_update`) with crisp flanking markers or arrow highlight (`< ... >` for adjustable `MODE` / `LEVEL` / `OPTIONS` rows).
- **Title Screen (`D64_FRONT_TITLE`)**: NO opaque gray box! Draw centered drop-shadowed pulsing `"PRESS START"` (`y = 204`) and subtle `"8MB EXPANSION PAK"` / `"STOCK 4MB RDRAM"` (`y = 222`) directly over `descent.pcx`.
- **Main Menu (`D64_FRONT_MENU`)**: Centered directly on the dark stone canvas (`y = 64..192`, 16 px vertical row pitch) with zero opaque panel covering `menu.pcx`:
  - `PILOT: <NAME>` (opens Pilot Roster manager `D64_FRONT_PILOT`)
  - `NEW GAME` (starts selected unlocked level -> `D64_FRONT_DIFFICULTY`)
  - `LOAD GAME` (opens 5-slot mid-level save browser `D64_FRONT_LOAD`)
  - `< 1P CAMPAIGN >` / `< 2P CO-OP SPLIT >` / `< 2P ANARCHY SPLIT >`
  - `< L1: LUNAR OUTPOST >` .. `< L<N>: ... >` (in Campaign/Co-op, cycles ONLY levels unlocked by the active pilot so unlocked earlier levels can be replayed freely; in 2P Anarchy, all cooked levels are selectable)
  - `OPTIONS`
  - `VIEW BRIEFING`
  - `CREDITS`
  - Subtle centered footer (`y = 216`, `0x8c71u`): `D-PAD: SELECT   A: CONFIRM`
- **Pilot Roster (`D64_FRONT_PILOT`) & Callsign Editor (`D64_FRONT_PILOT_EDIT`)**:
  - Lists 4 Pilot slots over `menu.pcx` (occupied slots show callsign, unlocked level range e.g. `L1-L3`, and total score; empty slots show `< NEW PILOT >`).
  - `A` / `START` selects an occupied pilot (or opens Callsign Editor on an empty slot); `R` / `C-RIGHT` renames an occupied pilot; `Z` (with 2-step confirmation) deletes a pilot; `B` returns to Main Menu.
  - Callsign Editor lets the user edit up to 8 uppercase characters (`A-Z`, `0-9`, `-`, space) using `D-Pad Up/Down` to change character, `D-Pad Left/Right` or `A`/`B` to move/backspace, `START` to confirm & save to SRAM, `L` to cancel.
- **Load Game (`D64_FRONT_LOAD`)**:
  - Lists 5 mid-level save slots over `menu.pcx` (occupied slots show `SLOT N: <PILOT> L<lvl> SCR:<score>`; empty slots show `SLOT N: -- EMPTY --`).
  - `A` / `START` on an occupied slot launches directly into that saved level and restores the full mid-level state; `B` returns to Main Menu.
- **Difficulty & Options (`D64_FRONT_DIFFICULTY`, `D64_FRONT_OPTIONS`)**: Centered directly over `menu.pcx` with a bright amber section title (`SELECT DIFFICULTY` / `OPTIONS` at `y = 66` with a thin 1-px amber accent rule) and centered drop-shadowed rows — zero bulky gray panel! Changing any option immediately persists to SRAM via `d64_save_sync_options()`.
- **Briefing (`D64_FRONT_BRIEFING`) — Multi-Buffer Delta Sync (`[spec]`)**:
  - **NEVER redraw the full briefing backdrop or already-typed text every frame** (doing so re-emits thousands of per-pixel RDP fill rectangles per frame and slows down real N64 hardware!).
  - Track per-framebuffer sync state across all active hardware display buffers (`D64_FRONT_MAX_BUFS = 3`, queried via `d64_gpu_surface_index()`):
    - `brf_buf_ver[slot]`: page/screen generation counter (bumped on page change, screen entry, or display mode switch).
    - `brf_buf_chars[slot]`: count of typewriter characters already rendered into framebuffer `slot`.
  - Use `d64_gpu_frame_begin_keep(draw_3d_robot)` (attaches framebuffer/Z-buffer **without** clearing color or depth).
  - On the first visit of framebuffer `slot` to the current page (`brf_buf_ver[slot] != g_front.brf_ver`), blit the full backdrop once, draw the bottom footer hint once, and reset `brf_buf_chars[slot] = 0`.
  - Each frame, draw **ONLY** the delta slice of characters `[brf_buf_chars[slot] .. target_chars)` into the current framebuffer (typically 2–6 newly typed characters per frame, and **0** once typing finishes!), advancing `brf_buf_chars[slot] = target_chars`.
  - When `draw_3d_robot == 1`:
    - Place the 3D robot monitor viewport at `(196, 62, 108, 108)` (clear of briefing header text lines!).
    - Scissor ONLY to that `108×108` sub-rect, clear Z ONLY inside that sub-rect (`d64_gpu_clear_rect(..., clear_z=1)`), refresh ONLY that `108×108` sub-rect of the backdrop (`d64_gpu_2d_blit_ci8_sub`), and render the spinning textured 3D POF robot (`d64_render_draw_mesh_submodel`, `focal_x = focal_y = 213`, camera distance `z = max(12, rad * 2 + 3)`).
- **Tally / Controls / Game Over**: Clean slim dark-bordered window (`0x0843u` fill, thin 1-px Descent amber/steel border) with centered drop-shadowed headers and neatly aligned rows.

### States & Transitions

1. **`D64_FRONT_TITLE`** (`descent.pcx`, music: `DESCENT`):
   - Displays Descent logo backdrop, detected RDRAM banner (`STOCK 4MB RDRAM` or `8MB EXPANSION PAK`), and `PRESS START`.
   - `START` or `A` -> `D64_FRONT_MENU`.
2. **`D64_FRONT_MENU`** (`menu.pcx`, music: `DESCENT`):
   - `PILOT: <NAME>` -> `D64_FRONT_PILOT` (select, create, rename, or delete up to 4 pilots)
   - `NEW GAME` -> `D64_FRONT_DIFFICULTY`
   - `LOAD GAME` -> `D64_FRONT_LOAD` (select any of 5 mid-level SRAM save slots -> `D64_FRONT_LAUNCH` with `load_slot >= 0`)
   - `MODE` (`D-Pad L/R`): `1P CAMPAIGN`, `2P CO-OP SPLIT`, `2P ANARCHY SPLIT`
   - `LEVEL` (`D-Pad L/R`): selects starting level (`L1: LUNAR OUTPOST` .. `L7: MERCURY CORE`, plus levels 8–27 when full registered data is cooked); gated by active pilot's `unlocked_mask` in Campaign/Co-op so unlocked earlier levels can be replayed freely, and unrestricted in `2P ANARCHY SPLIT`
   - `OPTIONS` -> `D64_FRONT_OPTIONS`
   - `VIEW BRIEFING` -> `D64_FRONT_BRIEFING` (Intro + Level 1 pages, returns to Menu)
   - `CREDITS` -> `D64_FRONT_BRIEFING` (Credits pages on `stars.pcx`, music: `CREDITS`, returns to Menu)
   - `B` -> `D64_FRONT_TITLE`
2b. **`D64_FRONT_PILOT` / `D64_FRONT_PILOT_EDIT`** (`menu.pcx`):
   - 4-slot Pilot Roster; selecting an occupied pilot loads their unlocked levels and preferred difficulty; selecting an empty slot or pressing `R`/`C-RIGHT` opens the 8-char Callsign Editor; `Z` twice deletes a pilot.
2c. **`D64_FRONT_LOAD`** (`menu.pcx`):
   - 5-slot mid-level save browser; pressing `A`/`START` on a valid slot sets `g_front.load_slot = slot` and returns launch so `engine/core/app.c` loads that saved level and restores exact mid-level state.
3. **`D64_FRONT_DIFFICULTY`** (`menu.pcx`):
   - 5 authentic tiers: `TRAINEE` (0), `ROOKIE` (1, default), `HOTSHOT` (2), `ACE` (3), `INSANE` (4).
   - `A` / `START`:
     - In `2P ANARCHY SPLIT`: launches directly (`D64_FRONT_LAUNCH`).
     - In Campaign/Co-op starting at Level 1: opens Intro + Level 1 Briefing (`BRIEFING` music) -> `D64_FRONT_LAUNCH`.
     - Starting at Level 2–7: opens that level's Planet Briefing -> `D64_FRONT_LAUNCH`.
   - `B` -> `D64_FRONT_MENU`.
4. **`D64_FRONT_OPTIONS`** (`menu.pcx`):
   - `VIDEO`: cycles `320X240`, `640X240 PAK`, `640X400 PAK` when Expansion Pak is present (locked to `320X240 (4MB)` on stock 4 MiB).
   - `MUSIC`: toggles `ON (GM MIDI)` / `OFF` (immediately calls `d64_music_volume(200 / 0)`).
   - `SOUND FX`: toggles `ON` / `OFF`.
   - `INVERT PITCH`: toggles `NO` / `YES`.
   - `VIEW CONTROLS` -> `D64_FRONT_CONTROLS` (`stars.pcx` reference card).
5. **`D64_FRONT_BRIEFING`** (backdrop per page: `brief01..03`, `moon01`, `venus01`, `merc01`, `stars`, `end01`):
   - Displays pre-wrapped lines with Descent 3-color coding: green (`$C1`, `0x2fe9`), light gray/white (`$C2`, `0xdedb`), yellow (`$C3`, `0xffe1`).
   - `A`: next page (or launches/exits on last page).
   - `START`: skips remaining pages immediately to target screen / level launch.
   - `B`: previous page in same category, else returns to prior menu.
6. **`D64_FRONT_TALLY`** (`scores.pcx`, music: `ENDLEVEL`):
   - Shown after `gs->level_complete == 1` (immediately after `d64_save_record_level_clear()` persists pilot progress and unlocks `level_index + 1` in SRAM).
   - Displays Level Number & Name, Mission Time (`M:SS`), Robots Destroyed (`killed/total`), Hostages Rescued (`rescued/total`), Shield/Energy Bonus (`shields*10 + energy*5`), Total Score, and a green SRAM status line (`LEVEL <N> UNLOCKED - SAVED!` or `PROGRESS SAVED`).
   - `A` / `START`:
     - After Level 7 (Demo Finale) or final cooked level -> opens Ending Briefing (`ending.txb` on `end01.pcx`, music: `ENDGAME`) -> returns to Main Menu.
     - Otherwise advances to `level_index + 1` with `carry_players = 1` -> next level's Planet Briefing -> launches next level.
7. **`D64_FRONT_GAMEOVER`** (`stars.pcx`, music: `DESCENT`):
   - Shown after `gs->game_over == 1`.
   - `RETRY LEVEL` (restarts current level fresh) or `MAIN MENU`.

---

## 2. In-Game Pause Menu

- Pressing `START` during gameplay pauses simulation ticks cleanly (without unloading level/textures or loading `front`) and draws a centered beveled overlay over the frozen 3D frame:
  - `RESUME GAME` (or `B` / `START`)
  - `AUTOMAP`
  - `SAVE GAME` (opens 5-slot save picker sub-overlay inside Pause; `A` writes compact mid-level state to chosen SRAM slot and displays `"SAVED SLOT N!"`; disabled in Anarchy or during exit sequence)
  - `LOAD GAME` (opens 5-slot load picker sub-overlay inside Pause; `A` on an occupied slot reloads that level & restores its saved state immediately)
  - `RESTART LEVEL`
  - `MUSIC: ON / OFF` (auto-persists to SRAM)
  - `SOUND FX: ON / OFF` (auto-persists to SRAM)
  - `INVERT PITCH: YES / NO` (auto-persists to SRAM)
  - `ABORT TO MENU` (unloads level/split, reloads `front` at Title/Menu)

---

## 3. Gameplay HUD Layout (320×240 logical coordinates)

- **Center**: crisp green 4-bar crosshair reticle.
- **Screen border flash**: red 3 px top/bottom flash on shield damage (`flash_ticks > 0`); gold 2 px top bar while invulnerable.
- **Top-left**: `LVL<N> SCR:<score> H:<rescued>/<total> <4MB|8MB>`.
- **Top-center (conditional)**:
  - Flashing red `SELF-DESTRUCT: SS.T SEC` banner when reactor is destroyed.
  - Green HUD status notification (`hud_msg`, 2.5 s duration) for pickups, keys, hostages, and door locks.
- **Bottom-left**: Blue/Gold/Red key indicator badges (`B`/`G`/`R`), cyan/red Shield bar (`0..100+`).
- **Bottom-center**: `P1 SH:<shields> EN:<energy> L:<lives>`.
- **Bottom-right**: Active primary + secondary weapon readout (e.g. `LSR1Q CNC:3`, `VLC:100 HMG:4`), yellow Energy bar (`0..100+`).
- **2P Split-Screen (`split` TLB unit)**: renders two stacked viewports (`y = 0..H/2`, `y = H/2..H`), each with its own `d64_render_hud_player_strip` (`P1` / `P2`).


## Descent 2 Briefing Screens (`end01.pcx`, `intro.txb`, `robot.txb`, `end.txb`)

- **Authentic 320×200 Backdrops**:
  - Descent 2 does not ship D1's `brief01..03.pcx` or planet PCXs; `statback.pcx` is `64×64` and `map.pcx` is `320×400`.
  - Fall back `D64_UI_BRIEF1`, `D64_UI_BRIEF2`, `D64_UI_BRIEF3`, `D64_UI_MOON1`, `D64_UI_VENUS1`, and `D64_UI_MERC1` to Descent 2's authentic `320×200` PTMC CRT briefing monitor backdrop **`end01.pcx`** (referenced by `$D1 end01.pcx` / `$Zend01.pcx` throughout `robot.txb`) so zero synthetic checkerboards appear.
- **Exact `$S<num>` Screen Delimiter Matching**:
  - When locating `$S<num>` in a decoded `.txb` script, require the character immediately following the digits to be a line/word delimiter (`\r`, `\n`, `' '`, `\t`, or end-of-buffer) so `$S1` never falsely matches `$S10`, `$S11`, `$S13`, or `$S17`.
- **Tab Expansion & Layout**:
  - Expand `\t` tab characters to spaces during wrapping so `Size:\t\t1 meter` and `Est. Armament:\tNone` render cleanly in the bitmap font.
  - For D2 `robot.txb` pages (which display a 3D spinning robot on the right at `x = 196..304, y = 62..170`), wrap text inside the left CRT column (`box_x = 18`, `box_y = 26`, `cols = 29`, `maxl = 15`) so text never overlaps the 3D robot viewport.
  - For D2 `intro.txb` and `end.txb` dialogue pages (no 3D robot), wrap text cleanly inside the CRT interior (`box_x = 18`, `box_y = 26`, `cols = 45`, `maxl = 14`).
- **All 23 D2 `robot.txb` Pages & `$R<A..Y>` 3D Robot Mapping**:
  - Emit all pages per `$S<lvl>` screen (`max_pages = 6`, not `2`) so all 23 robot showcase pages across Levels `1, 2, 3, 4, 5, 7, 9, 10, 11, 13, 17, 21` are included (`6 intro + 23 robot + 4 credits + 4 ending = 37` pages `<= D64_BRF_MAX_PAGES`).
  - Map Descent 2 alphabetic `$R<letter>` codes (case-insensitive) directly to their `DESCENT2.HAM` `robot_id`:
    - `A -> 24` (BPER Bot), `B -> 25` (Smelter), `D -> 26` (ICE Spindle), `E -> 27` (Bulk Destroyer), `F -> 28` (TRN Racer), `G -> 29` (Fox Attack Bot), `H -> 30` (Sidearm), `I -> 51` (LOU Guard), `J -> 33` (Guide-Bot), `K -> 36` (ITSC), `L -> 49` (Omega Defense Spawn), `M -> 38` (ITD), `N -> 37` (PEST), `O -> 50` (Sidearm Modula), `P -> 39` (PIG), `Q -> 63` (Spawn), `R -> 40` (Diamond Claw 2nd Gen), `S -> 43` (Seeker), `T -> 42` (Bandit / Thief-Bot), `U -> 44` (E-Bandit), `W -> 47` (Boarshead), `X -> 48` (Spider), `Y -> 41` (Red Hornet).

## Texture Filtering Option

- **Runtime Setting (`g_d64_opts.tex_filter`)**:
  - `1` (default) = **`BILINEAR`** (N64 RDP hardware 3-point bilinear texture filtering via `FILTER_BILINEAR`).
  - `0` = **`POINT`** (nearest-neighbor point sampling via `FILTER_POINT`, preserving crisp retro texels).
- **GPU API (`include/d64/gpu.h`)**:
  - `void d64_gpu_set_filter(int bilinear);` updates the GPU filter mode and invalidates the cached 3D RDP mode state so the next draw pass immediately applies `FILTER_BILINEAR` (when non-zero) or `FILTER_POINT` (when zero).
  - Default after `d64_gpu_init()` is `1` (`FILTER_BILINEAR`).
  - Applies to all 3D textured geometry (`set_3d_mode`) and scaled 2D CI8 blits (`d64_gpu_2d_blit_ci8`, `d64_gpu_2d_blit_ci8_sub`).
  - For cutout 3D surfaces (`D64_GPU_CUTOUT`), alpha-compare uses threshold `128` (`50%`) rather than `1` so bilinearly filtered 1-bit alpha cutouts (fans, grates, powerups, weapon sprites) stay clean without dark border fringing, while remaining identical to `>= 1` under point sampling.
  - On the flat-shaded host backend (`plat/host/gpu.c`), `d64_gpu_set_filter()` records the flag without altering host checksum behavior.
- **UI & Persistence**:
  - Exposed in the **Front-End Options** screen (`TEX FILTER: BILINEAR` / `TEX FILTER: POINT`, toggled with Left/Right/A/Start) and in the **In-Game Pause Menu** (`TEX FILTER: BILINEAR` / `POINT`, toggled live mid-frame with Left/Right/A).
  - Persisted in the 1 KiB double-buffered SRAM Pilot Roster (`dst[7]` bit 7 = `1` when `POINT`, `0` when `BILINEAR`) so existing SRAM saves without bit 7 set automatically default to `BILINEAR` without breaking compatibility.
  - Applied immediately on boot after `d64_save_init()` and on every option change via `d64_gpu_set_filter(g_d64_opts.tex_filter)`.

## N64 Hardware Rendering Options (Wave 1)

All N64 hardware rendering & display features are runtime-configurable via `g_d64_opts` (`d64_options_t`), persisted backward-compatibly in SRAM Pilot Roster header bytes `dst[12..21]` (`dst[12] == 0xA5u` signals extended options present; legacy saves with `dst[12] == 0` load safe defaults), and accessible from a dedicated **`VIDEO / RENDER`** sub-screen in both the Front-End Options menu and the In-Game Pause menu:

1. **Display Modes (`display_mode`, `SYS_DISPLAY_MODES = 4u` on 8 MiB Expansion Pak)**:
   - `0`: `320X240` (`DEPTH_16_BPP`, default)
   - `1`: `640X240` (`DEPTH_16_BPP`, Pak only)
   - `2`: `640X400` (`DEPTH_16_BPP`, interlaced, Pak only)
   - `3`: `320X240 32B` (`DEPTH_32_BPP`, `307,200 B <= 512 KiB D64_PAK_FB_STRIDE`, zero reallocation, Pak only)
   - Stock 4 MiB remains `320X240 (4MB)` (`16-bit`, `2` buffers).
2. **VI Output Filter (`g_d64_opts.vi_filter`, `0..2`, default `0`)**:
   - `0`: `OFF` (`FILTERS_DISABLED`)
   - `1`: `DEDITHER` (`FILTERS_DEDITHER`)
   - `2`: `AA+DEDITHER` (`FILTERS_RESAMPLE_ANTIALIAS_DEDITHER`)
   - Applied via `sys_display_set_filter(unsigned vi_filter)` using `display_change()` on **both** stock 4 MiB (`2` buffers, `320×240`, `DEPTH_16_BPP`) and 8 MiB Pak (`3` buffers, current resolution & bit depth) with zero surface reallocation (`post_boot_allocations=0`).
3. **RDP Color Dithering (`g_d64_opts.rdp_dither`, `0..2`, default `0`)**:
   - `0`: `OFF` (`DITHER_NONE_NONE`)
   - `1`: `BAYER` (`DITHER_BAYER_INVBAYER`)
   - `2`: `MAGIC` (`DITHER_SQUARE_INVSQUARE`)
   - Applied via `d64_gpu_set_dither(unsigned mode)` in `set_3d_mode()` (invalidating `gpu.mode = -1` on change).
4. **RDP Edge Anti-Aliasing (`g_d64_opts.rdp_aa`, `0..1`, default `0`)**:
   - `0`: `OFF` (`AA_NONE`)
   - `1`: `REDUCED` (`AA_REDUCED`)
   - Applied via `d64_gpu_set_aa(int enabled)` in `set_3d_mode()`.
5. **Hardware RSP+RDP Depth Fog (`g_d64_opts.fog_on`, `0..1`, default `0`)**:
   - `d64_gpu_set_fog(int enabled)` toggles N64 hardware depth fog.
   - In `rsp_d3gpu.S`, reuse the two unused `SET_VIEW` state halfwords `SS2GPU_ST_CENTER.e2` (`fog_near` in clip-shifted world units) and `SS2GPU_ST_CENTER.e3` (`fog_scale`). When fog is enabled (`fog_scale > 0`), `push_material_rsp_state()` clears `SS2GPU_ST_AFORCE` (`0x0000`) so `ss2_vtx_loop` computes per-vertex fog alpha `clamp((w_i - fog_near) * fog_scale, 0, 255)` into lanes 3 & 7 of `vT0` (written to `SLOT_RGBA+3` and linearly interpolated by `SS2_ClipIntersect`). When fog is off (`fog_scale == 0`), `SS2GPU_ST_AFORCE` remains `0x7f80` (forcing alpha `255`, exact legacy behavior).
   - In `plat/n64/gpu/gpu.c` `set_3d_mode()`: for opaque 3D passes (`!(flags & D64_GPU_TRANSLUCENT)`), when `gpu.fog_on` is set, enable `rdpq_mode_fog(RDPQ_FOG_STANDARD)` and set `rdpq_set_fog_color(RGBA32(4, 6, 10, 255))` (deep dark mine atmosphere); disable fog (`rdpq_mode_fog(0)`) on translucent passes (`D64_GPU_TRANSLUCENT`) so `FOG_COLOR.a` remains free for `gpu.xlu_alpha`. Also disable fog during exterior planet exit rendering (`render_exterior_scene`) so stars/Earth/terrain remain crystal clear.
6. **16:9 Anamorphic Widescreen (`g_d64_opts.widescreen`, `0..1`, default `0`)**:
   - `0`: `4:3` (standard `213 / 160` horizontal projection)
   - `1`: `16:9` (scales `focal_x` by `3 / 4` inside `d64_compute_view_focal()` so horizontal FOV widens cleanly for 16:9 displays without vertical squashing).
7. **Hardware Z-Decal Flag (`D64_GPU_DECAL = 16` in `include/d64/gpu.h`)**:
   - `plat/n64/gpu/gpu.c` recognizes `D64_GPU_DECAL` in `MODE_FLAGS`: selects `rdpq_mode_zmode(ZMODE_DECAL)` with `rdpq_mode_zbuf(true, false)` (depth-tested, no Z-write, zero Z-fighting on coplanar walls).
8. **Wave 2 Option Fields Reserved & Persisted Now (`g_d64_opts`)**:
   - `uint8_t decals_on;` (default `1u`: `ON` / `OFF`)
   - `uint8_t emissive_on;` (default `1u`: `ON` / `OFF`)
   - `uint8_t pip_mode;` (default `1u`: `0 = OFF`, `1 = MISSILE`, `2 = REAR+MSL`)
     - When `pip_mode >= 1u`, live 3D PIP camera tracks player-fired missiles in priority order:
       1. Active player-owned `D64_SHOT_GUIDED` (green border `0x2fe9u`, label `"GUIDED"`).
       2. Most recently fired active player-owned homing missile (`D64_SHOT_HOMING`, `D64_SHOT_MEGA`, or `D64_SHOT_MERCURY`, selected by highest remaining `ttl`; gold border `0xffe1u` for `HOMING` / `MERCURY`, orange-red `0xfba1u` for `MEGA`, matching label `"HOMING"` / `"MEGA"` / `"MERCURY"`).
       3. When `pip_mode == 2u` and no tracked missile is in flight, falls back to Player 1 Rear-View mirror (cyan border `0x07ffu`, label `"REAR"`).
     - Missile PIP cameras interpolate their world position using the current sub-tick interpolation factor (`s_interp_q8`) and suppress rendering the tracked missile's own shot index (`d64_render_set_pip_shot(int shot_idx)`) so its mesh/exhaust never blocks the nose-cam, and overlay a subtle center aiming reticle inside the PIP viewport.
   - All 10 video/render toggles are exposed in the **`VIDEO / RENDER`** sub-screen (both Front-End and Pause Menu) and persisted in SRAM `dst[12..21]`.


