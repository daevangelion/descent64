# Behavioral Spec: World Progression, Doors, Triggers, Reactors & Demo Levels 1–7

**Scope:** Clean-room behavioral specification for mine doors, blastable/illusory walls, triggers, Energy Centers, Hostages, Reactors, Bosses, self-destruct countdown, mine exit, and campaign progression across Descent 1 Demo Levels 1–7 (`game/game.c`, `tools/cook/cook_pack.c`).

---

## 1. Wall & Door Types

Every wall-bearing segment side cooked from the mine data maps into a `d64_door_t` record with one of five types:

| Type | Constant | Initial State | Passable / Visible | Opening Rule |
|---|---|---|---|---|
| `1` | `D64_WALL_BLASTABLE` | Closed (`state=0`, `hp=60`) | Blocks movement & portals | Player shots damage `hp`; at `hp <= 0` explodes (`state=2`, `D64_SFX_EXPLODE`, `"WALL DESTROYED!"`) |
| `2` | `D64_WALL_DOOR` | Closed (`state=0`) unless `DOOR_OPENED` | Blocks while closed | Opens on player approach (`<26` u) or shot (`<15` u) if unlocked and player holds required key (`BLUE`/`GOLD`/`RED`) |
| `3` | `D64_WALL_ILLUSION` | Open (`state=2`) | Immediately passable & see-through | Never blocks movement or portal walk (e.g. Energy Center entrances) |
| `4` | `D64_WALL_OPEN` | Open (`state=2`) | Immediately passable | May carry pass-through triggers (`CONTROL_DOORS`, `MATCEN`, `EXIT`) |
| `5` | `D64_WALL_CLOSED` | Closed & Locked (`state=0`) | Blocks movement & portals | Opens only when unlocked by a linked trigger (`unlock_mask`) or reactor destruction (`D64_DOOR_FLAG_REACTOR`) |

### Key & Lock Enforcement
- Key bitmask: `D64_KEY_BLUE` (`1<<0`), `D64_KEY_GOLD` (`1<<1`), `D64_KEY_RED` (`1<<2`).
- Authentic Descent 1 `.rdl` key IDs & wall lock flags (`[data]`):
  - Blue Key: powerup `id = 4` (`D64_SPR_KEY_BLUE = 4`), wall key flag `D64_RDL_WKEY_BLUE = 0x02`, grants/requires `D64_KEY_BLUE`.
  - Red Key: powerup `id = 5` (`D64_SPR_KEY_RED = 5`), wall key flag `D64_RDL_WKEY_RED = 0x04`, grants/requires `D64_KEY_RED`.
  - Gold Key: powerup `id = 6` (`D64_SPR_KEY_GOLD = 6`), wall key flag `D64_RDL_WKEY_GOLD = 0x08`, grants/requires `D64_KEY_GOLD`.
  - HUD key badges display in authentic Descent 1 cockpit order: Blue (`B`), Gold (`G`), Red (`R`).
- Approaching or shooting a key-locked door without the matching key displays `"BLUE/GOLD/RED KEY REQUIRED!"` and keeps the door sealed.
- Approaching a reactor-sealed exit door before destroying the reactor displays `"DESTROY REACTOR TO OPEN EXIT!"`.
- Opening a door emits `D64_SFX_DOOR` and increments `gs->doors_opened`.

---

## 2. Triggers

| Trigger Kind | Trigger Event | Effect |
|---|---|---|
| `D64_TRIG_OPEN_DOORS` | Player flies within `22` u OR shoots within `15` u | One-shot: clears `D64_DOOR_FLAG_LOCKED` and opens (`state=2`) all doors matching `(door.unlock_mask & src.trig_mask) != 0`; emits `D64_SFX_DOOR` + `"DOOR UNLOCKED!"` |
| `D64_TRIG_EXIT` | Player enters exit segment (`sh->seg == dr->seg0`) or flies within `32` u | If `reactor_destroyed == 1` (or level has no reactor/boss), sets `gs->level_complete = 1` + `"MINE EXITED! LEVEL COMPLETE!"` |
| `D64_TRIG_MATCEN` | Player passes trigger zone | Activates the level's nearest matcen segment (`D64_SEG_FLAG_MATCEN`) to materialize up to `3` reinforcement robots (one every `60` ticks) with an explosion flash & `"MATCEN ACTIVATED!"` cue |

### Timed Door Open/Close, `WallAnims` Cutout Frame Animation & Auto-Close (`[data]` `WallAnims`, `[spec]`)
- Doors animate smoothly across `open_frac` (`0..30`, `1.0 s` matching `WallAnims.play_time = 1.00s`!) using **real cooked `WallAnims[clip_num]` multi-frame cutout door textures** (NO fake sideways sliding of a static quad!):
  - `state = 0` (closed, `open_frac == 0`): blocks movement, shots, LOS, AND portal visibility (`d64_door_blocks_vis == 1`); renders frame `0` (`anim_mats[0]`, closed door).
  - `state = 1` (opening, `open_frac` `1 -> 30`): **immediately opens portal visibility (`d64_door_blocks_vis == 0`)** so the next room is visible straight through the parting cutout door leaves! Blocks ship/robot/shot collision until `open_frac >= 15` (halfway open). Renders stationary doorway quad using `anim_mats[frame]` where `frame = (open_frac * (anim_count - 1)) / 30`, showing the authentic parting Descent door shutters with `D64_GPU_CUTOUT` transparency down the center!
  - `state = 2` (open, `open_frac == 30`): passable & visible; renders final retracted open doorway frame `anim_mats[anim_count - 1]` (or hidden for destroyed blastable walls / open triggers). If `D64_DOOR_FLAG_AUTO` (`RDL_WFLAG_DOOR_AUTO = 0x10`) is set, starts `close_timer = 150` ticks (`5.0 s`). When `close_timer == 0`, checks that no player or robot is inside `18` u of door center (otherwise extends by `30` ticks), then transitions to `state = 3` (closing, `open_frac` `30 -> 0` -> `state = 0` closed with `D64_SFX_DOOR`)!
- Non-auto doors (key-unlocked, reactor-unlocked, or switch-unlocked) stay permanently open once opened.

### Animated Wall `ECLIP` Textures, See-Through Fans/Grills/Illusions & Multi-Frame `DSPR` Sprites (`[data]` `Effects` / `Vclip`, `[spec]`)
- Mine surfaces AND non-`WallAnims` walls/doors (`D64_WALL_CLOSED`, `D64_WALL_ILLUSION`, `D64_WALL_BLASTABLE` with `clip_num == 255` — such as Level 1's spinning `fan01` at `seg=135<->142` and Energy Center shimmering `misc17` curtains at `seg=247..273`) MUST cook with `allow_anim = 1` and render via `d64_res_material_anim(mid, gs->tick, &mat)` so fans spin and Energy Center forcefields animate!
- When deduplicating undirected `(seg0, seg1)` wall records in `cook_pack.c`, if the second side carries a `tmap2` overlay (like `fan01` or `metl127` grate) while the first side had `tmap2 == 0`, prefer the overlay-bearing side's material and UVs.
- **See-through cutout walls (fans, grills/grates, windows, Energy Center curtains)**:
  - At level start (`d64_game_start_match`), set `dr->see_through = 1` on any `d64_door_t` whose `wall_type` is `OPEN`/`ILLUSION` **OR** whose cooked `DTEX` material has `D64_GPU_CUTOUT` (super-transparent `254 -> 255` holes punched through `tmap1`, e.g., `fan01`, `metl127` grills, windows, `misc17`).
  - `d64_door_blocks_vis(gs, door_idx)` MUST return `0` (see-through) whenever `dr->see_through == 1`, so `portal.c` walks straight through fans, grills, grates, and Energy Center curtains and renders the rooms/robots/powerups visible through the holes!
  - `d64_door_blocks(gs, door_idx)` continues to block movement & shots on solid `D64_WALL_CLOSED` fans/grills and intact `D64_WALL_BLASTABLE` grates, while `D64_WALL_ILLUSION` Energy Center curtains remain immediately passable (and are cooked + rendered with `d64_res_material_anim()`).
- Powerups, keys, and hostages cycle their multi-frame `DSPR` VCLIP animations (`frame = (gs->tick / slot.frame_ticks) % slot.frame_count`), while explosions play frames `0..frame_count-1` linearly across `elapsed / max_ttl`.

### Destructible Wall Displays & Monitors (`[data]` `Effects[].dest_bm_num`, `[spec]`)
- In Descent 1 `DESCENT.PIG`, `Effects[60]` (`0x06ff0`, stride `130 B`) carries `dest_bm_num` (`int32_t` at `+102`), `dest_vclip` (`+106`), `dest_eclip` (`+110`), and `dest_size` (`+114`). Nine wall display/monitor effects (`cwt = 330, 341, 343, 345, 347, 349, 351, 352, 354` -> `dest_bm = 331, 342, 344, 346, 348, 350, 353`) have `dest_bm_num >= 0` and `!(flags & EF_ONE_SHOT)`.
- **Cook time (`cook_pack.c`)**:
  - Whenever a solid wall side `(seg, side)` has `tmap2 & 0x3FFF` matching a destructible `Effects[e]` (`dest_bm_num >= 0 && !(flags & 2)`), do **NOT** merge that side with other sides of the same segment — emit it as its own single-quad `d64_seg_batch_t`!
  - Pre-cook its shattered material `(tmap1, dest_bm_num | (tmap2 & 0xC000))` into `DTEX` (`allow_anim = 0`, static broken glass/dark screen).
  - Record a `d64_panel_t` (`{ uint16_t seg, batch_idx, dest_mat; uint8_t side, pad; int16_t center[3]; int16_t pad2; }`, max `32` per level; Demo L1–L7 have `<= 10` per level) in `DLVL` (byte-swapped in `load_level.c`).
- **Runtime (`game.c` & `render.c`)**:
  - `gs->panel_broken_mask` (`uint32_t`, cleared at level start) tracks which individual displays have been shattered.
  - Whenever any weapon shot hits a solid wall at `hit_pos` (or explosion splash occurs within `20` u), check unbroken `lvl->panels[pi]` in `hit_seg` (or within `14` u of `panel->center`): set bit `pi`, spawn a `16` u fireball explosion `spawn_fx` at `hit_pos`, emit `D64_SFX_EXPLODE`, and award `+100` score if shot by a player.
  - In `render.c`, when rendering segment batches, if a batch index belongs to a broken `d64_panel_t`, render that batch using `panel->dest_mat` instead of `batch->material_id` so only the shot monitor shatters into a cracked dark screen!

### Authentic Difficulty Scaling (AI Behavior, Noise Alerting, Matcens, Powerups & Drops) (`[spec]`)
- Descent 1 `.rdl` levels spawn the same placed objects across all 5 difficulty tiers (`0=Trainee .. 4=Insane`), and differentiate difficulty cleanly through AI behavior, alert radius, matcen wave size, powerup generosity, and drop randomization:
  - **Stationary guard behavior (`AIB_STILL = 0x80`) & explicit `.rdl` `contains`**:
    - `d64_formats.c` preserves each `.rdl` object's `contains_type`, `contains_id`, `contains_count` (3 bytes after `last_pos`) and for AI robots (`control_type == 1`) reads the first AI byte `behavior`.
    - Robots placed with `behavior == 0x80` (`AIB_STILL`) receive `D64_ENT_FLAG_STILL` (`1u << 1`) in `d64_entity_spawn_t.flags`. Stationary guard robots hold their post (turning and firing when the player is in sight, and only switching to active pursuit if directly damaged by the player!).
  - **Difficulty-scaled noise alerting (`alert_robots_by_hops`)**:
    - Scale maximum alert hops and radius by difficulty so firing or killing one robot on lower tiers does not pull enemies from 3 rooms away:
      - `Trainee (0)`: `max_hops = 1`, `max_dist = 45` u
      - `Rookie (1)`: `max_hops = 1`, `max_dist = 60` u
      - `Hotshot (2)`: `max_hops = 2`, `max_dist = 75` u
      - `Ace/Insane (3..4)`: `max_hops = 3`, `max_dist = 90` u
  - **Difficulty-scaled matcen waves**:
    - Matcen wave size = `2` on Trainee (`timer = 90`), `3` on Rookie (`timer = 75`), `3 + (diff - 1)` capped at `5` on Hotshot/Ace/Insane (`timer = 60 - diff * 6`).
  - **Difficulty-scaled pickups & starting missiles**:
    - Energy and Shield pickups boost by `3 + 3 * (5 - diff)` (`+18` Trainee, `+15` Rookie, `+12` Hotshot, `+9` Ace, `+6` Insane).
    - Starting Concussion missiles = `2 + 5 - diff` (`7` Trainee, `6` Rookie, `5` Hotshot, `4` Ace, `3` Insane).
  - **Authentic robot drop counts**:
    - If a robot carries an explicit `.rdl` `contains_count > 0`, drop that exact item and count on death.
    - Otherwise, when `Robot_info.contains_prob` succeeds (`(rand & 15) < contains_prob`), drop a **random** count in `1 .. contains_count` (NOT always the maximum `contains_count`!).

### Real RDL Matcen `robot_flags` Spawning (`[data]` from `level03..07.rdl`)
- Each level's `matcens[]` array (`robot_flags` bitmask + `segnum`) is cooked directly into `DLVL` (`d64_matcen_spawn_t`, up to `8` per level).
- When a `D64_TRIG_MATCEN` trigger fires, it activates the linked matcen to materialize up to `3` robots whose robot IDs are chosen directly from the set bits of `matcen.robot_flags` (e.g., `0x8` -> `bot[3]` Class 1 Drone; `0x2` -> `bot[1]` Medium Lifter; `0x100000` -> `bot[20]` Platform Laser!) with an explosion flash and `"MATCEN ACTIVATED!"`.

### Typewriter Briefing & Spinning 3D `$R<id>` Robot Previews (`[spec]`)
- `d64_brf_page_t` carries `int8_t robot_id` (`-1` = none, `0..23` = `$R<id>` robot preview from `briefing.txb`, e.g., `$S3`, `$S10`, `$S13`!).
- On briefing screens, text reveals progressively in authentic Descent typewriter cadence (~2 characters per frame; pressing `A` while typing finishes the page immediately, pressing `A` again advances to the next page!).
- When `pg->robot_id >= 0`, `front.c` renders the spinning 3D POF robot model (`DMSH[pg->robot_id]`) cleanly in the briefing viewport over the backdrop!

### 2D Top-Down / Overhead Automap (`[spec]`)
- `gs->visited_segs[D64_MAX_SEGS / 8]` marks every segment entered or visible during `d64_portal_walk`.
- Toggling Automap (via Pause Menu -> `AUTOMAP` or pressing `L + START` / `L` hold? Even simpler: **`D-Pad` / Pause -> `AUTOMAP`** or tapping **`L`** toggles Automap overlay cleanly!) draws an authentic Descent-style green/blue/yellow overhead projection of all visited segments around the player, highlighting:
  - Visited segments in green wireframe (`0x2fe9`)
  - Energy Centers (`FUELCEN`) in gold (`0xffe1`)
  - Locked Key Doors in Blue/Gold/Red
  - Reactor / Exit markers (once discovered or reactor destroyed) in pulsing red (`0xf801`)
  - Player ship arrow at center oriented along `orient.f`!

---

## 3. Energy / Fuel Centers

- Any segment flagged `D64_SEG_FLAG_FUELCEN` (`mine seg.special == 1`) acts as a PTMC Energy Recharge Center.
- While an alive player ship is inside a `FUELCEN` segment and `energy < 100`:
  - Recharges `+2` energy every 2 ticks (`+30` energy/sec) up to `100`.
  - Displays `"RECHARGING ENERGY"` periodically on the HUD.

---

## 4. Robots, Reactors & Level 7 Boss

### 4.1 Regular Robots
- Track nearest alive, uncloaked player within `140` world units.
- Move toward target when farther than `22` units (`dir >> 4` per tick) and fire plasma bolts (`damage = 7 + difficulty`, `speed = 110 u/s`, cooldown `58 - 6 * difficulty` ticks).
- Base HP: `28 + (id & 3) * 14 + difficulty * 6`. Destruction awards `+500` score and increments `robots_destroyed`.

### 4.2 Mine Reactor (`D64_ENT_REACTOR`)
- Stationary in its control-center segment; rotates continuously and defends itself when an uncloaked player is within `120` units (`damage = 10`).
- HP: `180 + difficulty * 40`. Hit radius: `16` world units. Destruction awards `+5000` score and triggers mine self-destruct.

### 4.3 Level 7 Superhulk Boss (`D64_ENT_FLAG_BOSS`, robot ID `17`)
- Active boss encounter on Level 7 (Mercury Core). Tracks uncloaked players within `220` units, advances faster (`dir >> 3`), and fires heavy bolts (`damage = 14`, cooldown `34 - 6 * difficulty`).
- HP: `420 + difficulty * 90`. Hit radius: `16` world units. Destruction awards `+5000` score and triggers mine self-destruct.

---

## 5. Self-Destruct Countdown & Exit Sequence

When the Reactor (or Boss) is destroyed (`trigger_reactor_destruction`):
1. Sets `gs->reactor_destroyed = 1`.
2. Starts countdown timer:
   $$\text{countdown\_ticks} = (45 - 4 \times \text{difficulty}) \times 30$$
   (`45 s` Trainee, `41 s` Rookie, `37 s` Hotshot, `33 s` Ace, `29 s` Insane).
3. Automatically unlocks and opens every door flagged `D64_DOOR_FLAG_REACTOR` (including the exit tunnel door).
4. Emits `D64_SFX_EXPLODE` + `D64_SFX_ALARM` and displays `"REACTOR DESTROYED! GET TO THE EXIT!"`.
5. HUD flashes `"SELF-DESTRUCT: SS.T SEC"`; alarm chirps every second during the final 10 seconds.
6. **Authentic Descent 1 4-Stage Exit Tunnel & Planet Surface Escape Sequence (`gs->exit_seq_active`, `[data]` verified on all 7 Demo levels)**:
   - Every Demo Level 1–7 has a real 14-to-26-segment connected exit tunnel behind the `D64_TRIG_EXIT` (`0x0008`) exit door leading to the exterior (`child == -2`, `exit_segnum`), plus a real `levelXX.txb` exterior script (`moon01..03.bbm` terrain, `lev01ter.bbm` `16×16` cratered heightmap, `earth.bbm`/`sun.bbm` sky billboard, and `POF[41]`/`POF[42]` intact & destroyed mine exit structures).
   - Do **NOT** exit the level immediately from 32 units outside the exit door! The player must fly **through** the unlocked/open exit doorway (`!d64_door_blocks(gs, exit_door)`) into `dr->seg1` (or cross within `10` u of the open doorway center).
   - Crossing into the exit tunnel starts `gs->exit_seq_active = 1` (`exit_stage = D64_EXIT_FLYTHROUGH = 1`) and traces the real connected exit tunnel chain (`exit_chain[32]`, `exit_chain_len`, ending at `exit_segnum` where a side has `child == -2`):
     1. **Stage 1 — `D64_EXIT_FLYTHROUGH` (first `1/3` of the exit tunnel, 1st-person autopilot)**:
        - Autopilot flies the player smoothly down `exit_chain[0 .. transition_idx]` at `~50 u/s` in **1st-person cockpit view**, aligning orientation smoothly to the tunnel direction while small wall explosions erupt ahead and big explosions chase behind with rumble/shake.
     2. **Stage 2 — `D64_EXIT_LOOKBACK` (remaining `2/3` of the tunnel — FRONT-FACING letterboxed flyby!)**:
        - When the Pyro-GX reaches `transition_idx = exit_chain_len / 3`:
          - Spawn a dedicated **front-facing flyby camera** (`exit_cam`) `~7` units **AHEAD** of the Pyro-GX along the tunnel, offset slightly off-center sideways (`~25%` of tunnel half-width) and flying **1.25× faster** (`~62.5 u/s`) for ~2 seconds before matching the Pyro-GX's speed (`~50 u/s`).
          - **Camera orientation looks BACKWARD down the tunnel toward the approaching Pyro-GX** (`cam.orient.f = -tunnel_fwd`, `cam.orient.r = -tunnel_right`, `cam.orient.u = +tunnel_up`), framed in cinematic **letterbox** bars (top/bottom `24` px black bars, normal HUD hidden).
          - Render the approaching textured **3D Pyro-GX (`D64_MESH_SHIP`)** head-on from the front as it screams down the tunnel with mine-collapse fireballs erupting behind it!
     3. **Stage 3 — `D64_EXIT_OUTSIDE` (`2.0 s` / `60` ticks — bursting out onto the moon/planet surface!)**:
        - The instant the front-facing `exit_cam` reaches the final tunnel segment (`exit_segnum`, with `child == -2`):
          - Switch rendering from the interior mine to the **Exterior Planet Surface Scene**:
            - **Pitch-black deep space sky** with a deterministic **starfield** (64 crisp stars in the upper sky hemisphere of `surface_orient`, drawn before 3D so terrain/exit/ship naturally occlude them).
            - **Earth / Sun Sky Billboard** (`exit_sat_mat`, `64×64` CI4 cutout from `earth.bbm`/`sun.bbm`, placed at `mine_exit_point + sat_dir * 900` scaled by `sat_size`).
            - **Cratered Moon / Venus / Mercury 3D Terrain** (`16×16` pre-baked RSP mesh from `lev01ter.bbm` with `GRID_SCALE = 40` u, `HEIGHT_SCALE = 1` u above `min_h`, directional sunlight Gouraud vertex lighting, textured with `moon01..03.bbm` at `1/4` repeat per cell, anchored so grid vertex `(org_i=bmy, org_j=bmx)` sits at `mine_ground_exit_point = mine_exit_point - 20 * mine_exit_orient.u` in the `surface_orient` frame!).
            - **Mine Exit Structure** at `mine_exit_point + 15 * mine_exit_orient.f` with `mine_exit_orient`: renders intact **`D64_MESH_EXIT` (`POF[41]`)** until the massive exit explosion passes half-life, then swaps to **`D64_MESH_EXIT_DESTROYED` (`POF[42]`)**!
          - **Camera motion (`EL_OUTSIDE`)**: `exit_cam` continues looking back toward the mine exit mouth while backing out into space at `-2 * FLY_SPEED` along `cam.orient.f` (and drifting slightly down `-FLY_SPEED / 10` along `cam.orient.u`), smoothly rolling level with the planet surface (`surface_orient.u`) over the `2.0 s` pull-back!
          - **Pyro-GX burst-out & Giant Mine Explosion**: The Pyro-GX rockets straight out of the mine exit mouth at `50 u/s` toward and past the front-facing camera. As soon as the Pyro-GX clears `mine_side_exit_point` (`dot(ship.pos - mine_side_exit_point, mine_exit_orient.f) > 0`), trigger the **massive mine exit explosion** (`D64_SPR_EXPLODE`, huge `~50` u fireball positioned `30` u toward the camera from `mine_side_exit_point`, `D64_SFX_EXPLODE`, intense shake); at half-life of the explosion, set `exit_mine_destroyed = 1` so `POF[41]` blasts into `POF[42]`!
     4. **Stage 4 — `D64_EXIT_STOPPED` (`3.0 s` / `90` ticks — banking away into space!)**:
        - `exit_cam` holds steady watching the smoking destroyed mine exit crater, cratered lunar/Venus/Mercury terrain, and Earth/Sun sky while the Pyro-GX smoothly banks and pitches toward `station_dir` and rockets away across the planet surface!
        - After `90` ticks (or if the player presses `A`/`START` after `20` ticks to skip), complete the level (`gs->level_complete = 1`) cleanly.
   - Pressing `A`/`START` after `20` ticks of the exit sequence allows skipping straight to level completion (also used cleanly by automated selftests).
7. Letting the countdown reach `0` before entering the exit tunnel destroys the mine and sets `gs->game_over = 1`.

---

## 6. Campaign Progression & Demo Levels 1–7 Contract

Between levels (`d64_game_carry_players`):
- **Preserved**: `score` (including level tally bonus), `lives`, `primary_mask`, `weapon`, `laser_level`, `quad_lasers`, `vulcan_ammo`, `sec_weapon`, `sec_ammo[]` (Concussion topped up to at least `3`), and `shields`/`energy` (topped up to at least `100`).
- **Reset**: `keys = 0` (keys are level-local).

### Demo Episode (Levels 1–7) Completion Contract
Every level 1–7 is verified by `verify_demo_levels_completable()` in both host and N64 `ares` selftests:

| Level | Mine Name | Planet Briefing | Required Keys | Objective |
|---|---|---|---|---|
| 1 | Lunar Outpost | `$S5` (`moon01.pcx`) | Red | Destroy Reactor -> Exit Tunnel |
| 2 | Lunar Scilab | `$S6` (`moon01.pcx`) | Blue, Red | Destroy Reactor -> Exit Tunnel |
| 3 | Lunar Military Base | `$S7` (`moon01.pcx`) | Blue, Gold, Red | Destroy Reactor -> Exit Tunnel |
| 4 | Venus Atmospheric Lab | `$S8` (`venus01.pcx`) | Blue, Gold, Red | Destroy Reactor -> Exit Tunnel |
| 5 | Venus Nickel-Iron Mine | `$S9` (`venus01.pcx`) | Blue, Gold, Red | Destroy Reactor -> Exit Tunnel |
| 6 | Mercury Solar Lab | `$S11` (`merc01.pcx`) | Blue, Gold, Red | Destroy Reactor -> Exit Tunnel |
| 7 | Mercury Core | `$S12` (`merc01.pcx`) | Blue, Gold, Red | Destroy Boss / Reactor -> Exit -> Demo Ending (`ending.txb`) |

---

## 7. Portal Visibility & RSP Top-Edge Texture Stability Contract

### 7.1 Portal Visibility Walk (`engine/render/portal.c`, `engine/render/render.h`)
The portal visibility walk must **never** pop close doors or adjacent rooms black when the player craft is near, grazing, pitching/rolling beside, or flying through a doorway, nor when a room is reachable through multiple portals:

1. **Visible-segment & depth budget (`engine/render/render.h`, `engine/render/portal.c`)**:
   - `D64_VIS_MAX_SEGS = 128u` (doubled from `64u` so large multi-segment mine rooms/hubs in Levels 1–7 never drop visible segments).
   - Maximum portal BFS depth = `16u` (up from `12u`), with a bounded total node-expansion budget (`expansions < 256u`) so worst-case CPU cost remains strictly bounded.
2. **Close-proximity & near-plane portal cutoff (`project_portal_rect`)**:
   - Near-plane straddle threshold = `2 * D64_FIX_ONE` (`2.0` world units, safely wider than `view.near = 1.5 u`).
   - Count `in_front` (corners with `cz[i] > 2 * D64_FIX_ONE`) and record `max_cz`.
   - When `in_front == 0` (all 4 portal corners have `cz <= 2.0 u`):
     - At `depth == 0` (immediate portals of `cam->seg`): if `max_cz > -4 * D64_FIX_ONE` (camera is within `4.0 u` of the doorway — straddling, grazing, backing near a door, or offset by camera shake), **conservatively open the full viewport** (`return 1`); otherwise cull (`return 0`).
     - At `depth >= 1`: if `max_cz > 0` (at least one corner is strictly in front of the eye, `0 < cz <= 2.0 u`), **conservatively open the full viewport** (`return 1`); otherwise cull (`return 0`).
   - When `0 < in_front < 4` (portal straddles the `2.0 u` near threshold): conservatively open the full viewport (`return 1`).
   - When `in_front == 4`: project all 4 corners using the exact renderer focal ratios matching `view.focal_x = 213`, `view.focal_y = 213` on `320×240` (`half_w * 213 / 160` for X, `half_h * 213 / 120` for Y) and expand the projected screen rectangle by a **conservative `4` pixel guard pad** (`minx -= 4; miny -= 4; maxx += 4; maxy += 4`) before clamping to `vp`.
3. **Aperture-expansion re-queuing (multi-portal room hubs)**:
   - Maintain a ring queue of visible-list indices (`queue[256]`), per-entry `best_depth[D64_VIS_MAX_SEGS]`, and per-entry `queued[D64_VIS_MAX_SEGS]`.
   - When an already-seen segment `neighbor` (`idx != 0xffffu`) is reached again through another portal whose clipped aperture strictly expands `out->list[idx]` (`px0 < x0 || py0 < y0 || px1 > x1 || py1 > y1`) or improves `best_depth[idx]`, union the aperture into `out->list[idx]`, update `best_depth[idx]`, and **re-enqueue `idx`** (if `!queued[idx]`).
   - When popping `idx`, clear `queued[idx] = 0` and expand using the latest unioned `out->list[idx]` and `best_depth[idx]`. This guarantees that a room discovered first through a narrow side sliver and later through a wide central doorway propagates the wide aperture to all doors and rooms behind it.
4. **Selftest verification (`engine/core/app.c`)**:
   - Add a deterministic `verify_portal_close_vis(lvl)` check in the selftest suite: place the camera on Level 1 inside a segment with an open portal, test directly in front of the portal at `0.5 u` (inside the old `1.0 u` cull zone), at `2.0 u` pitching/yawing obliquely, and right on the doorway plane (`0.0 u`), asserting that BOTH sides of the doorway (`cam->seg` and `neighbor_seg`) remain present in `d64_portal_walk()` with zero black pop-out.

### 7.2 RSP Guard-Band Tightening & Top-of-Screen Texture Stability (`plat/n64/gpu/rsp_d3gpu.S`, `plat/n64/gpu/gpu.c`)
Because the N64 RDP edge walker always rasterizes triangles top-to-bottom starting from `YH` (the top vertex `y1`):
- A wide `±4w` clip guard band lets ceiling and upper-wall triangles keep `YH` at `-360 px` (`320×240`) or `-600 px` (`640×400`), forcing the RDP to step `DsDe/DtDe/DwDe` across 360–600 invisible off-screen scanlines while normalizing `1/W` to `min_W` at the off-screen top vertex and magnifying `1/NZ` reciprocal quantization into `~0.4–0.5` texel frame-to-frame judder toward the top of the screen during camera motion.
- **Required fix**:
  1. Tighten the RSP side guard planes in `SS2_ClipDist` (`plat/n64/gpu/rsp_d3gpu.S`) from `±4w` (`w/4 ± x/16`) to **`±9/8 * w` (`±1.125w`)**:
     - Compute `t2 = (w >> 2) + ((w >> 2) >> 3)` (`9w / 32`, overflow-free for all 32-bit `w`), `t0 = (x_or_y >> 2)` (`8 * coord / 32`), and `t2 ± t0`.
  2. Match `vGUARD` in `d64_gpu_set_view()` (`plat/n64/gpu/gpu.c`) to **`±1.125w`** exactly:
     - `guard_x = (int16_t)((vw * 9) / 4);` (`720` on `320×240`, `1440` on `640×240` / `640×400` — exact integers on all N64 viewports, giving a `15–25 px` margin outside the viewport so clipped edges never crack inside the screen border while capping off-screen `YH` to `-15..-25 px`).
     - `guard_y = (int16_t)((vh * 9) / 4);` (`540` on `320×240`, `900` on `640×400`, `270`/`450` on split-screen).
     - Update `SS2GPU_GUARD_X` / `SS2GPU_GUARD_Y` documentation constants in `plat/n64/gpu/rsp_d3gpu.h` (`720` / `540`).
  3. Round interpolated texture coordinates (`SLOT_ST`) to **nearest `1/32` texel** in `SS2_ClipIntersect` (`plat/n64/gpu/rsp_d3gpu.S`) by seeding the fractional low halves of lanes 4–5 (`$v02.e4/.e5` and `$v04.e4/.e5`) with `0x8000` before `vmudl/vmadm/vmadl/vmadm`, eliminating downward truncation bias on clipped ceiling/wall vertices.
  4. Verify `CLIP_TEMPS` (`12`, sufficient for 6 convex planes × 2 cuts; may increase to `14` if DMEM budget allows) and confirm zero clipping drops, zero edge seams, and clean 4 MiB / 8 MiB `ares` selftest PASS + crisp screenshots.
  5. **Strict RSP triangle double-buffer DMA invariant (`plat/n64/gpu/rsp_d3gpu.S`, `plat/n64/gpu/rsp_d3gpu_tri.inc`)**:
     - `SS2_TRI_BUF` holds two `TRI_BYTES` (`176 B`) slots ping-ponged by `k0` (`0` or `TRI_BYTES`) so `RDPQ_Triangle_Send_Async` can assemble triangle `N+1` while triangle `N`'s async RSP DMA write to the RDP command buffer is still in flight on real N64 / FPGA hardware.
     - **Invariant**: `k0` MUST always index the **free** (non-DMA'ing) slot and MUST **ONLY** be flipped (`xori k0, TRI_BYTES`) on the emit exit path of `RDPQ_Triangle_Send_Async` (after `COP0_DMA_BUSY` has drained for the previous DMA and right as the new `COP0_DMA_WRITE` is launched).
     - Callers (`ss2_tri_loop` and `ss2_clip_fan`) MUST NOT pre-flip `k0` before calling `RDPQ_Triangle_Send_Async`; otherwise a culled or clipped triangle flips `k0` twice without starting a DMA, causing the next triangle (or the first clipped fan triangle) to overwrite bytes `0..23` of the in-flight DMA buffer mid-transfer and inject corrupted RDP commands (e.g. stray `0xFF......` `SET_COLOR_IMAGE`) into the live RDP FIFO!

---

## 11. Secret Levels (Descent 1 & Descent 2) & Authentic Descent 2 Mine Names

### 11.1 Manifest Metadata (`d64_manifest_hdr_t`)
`[spec]` Pack both main campaign levels and secret levels inside `D64_MAX_LEVELS = 32`:
- Store `uint8_t main_level_count`, `uint8_t secret_count`, and `uint8_t secret_entry_lvl[6]` inside the remaining `pad` space of `d64_manifest_hdr_t` (preserving `sizeof(d64_manifest_hdr_t) == 64`!).
  - Indices `0 .. main_level_count - 1`: main campaign levels.
  - Indices `main_level_count .. level_count - 1`: secret levels (`secret_count` entries).
  - `secret_entry_lvl[s]` = 0-based main level index that contains the secret exit leading to secret level `main_level_count + s` (`0xFF` if unused).
- **Descent 1 Registered (`DESCENT.HOG`)**:
  - `main_level_count = 27` (`level01.rdl`..`level27.rdl`), `secret_count = 3` (`levelS1.rdl`, `levelS2.rdl`, `levelS3.rdl`), `level_count = 30`.
  - `secret_entry_lvl = { 9, 20, 23, 255, 255, 255 }` (0-based: L10 -> S1, L21 -> S2, L24 -> S3).
- **Descent 2 Registered (`DESCENT2.HOG` + `d2.mn2`)**:
  - `main_level_count = 24` (`d2leva-1.rl2`..`d2levf-4.rl2`), `secret_count = 6` (`d2leva-s.rl2`..`d2levf-s.rl2`), `level_count = 30`.
  - `secret_entry_lvl = { 0, 4, 8, 12, 16, 20 }` (parsed from `d2.mn2` `num_secrets`: `,1 ,5 ,9 ,13 ,17 ,21` converted to 0-based).
- **Descent 1 Shareware & Synth**: `main_level_count = level_count`, `secret_count = 0`.

### 11.2 Secret Exit Trigger & Routing (`D64_TRIG_SECRET_EXIT = 4u`)
`[spec]`
- Distinguish `D64_TRIG_SECRET_EXIT` (`4u`) from `D64_TRIG_EXIT` (`1u`) in `include/d64/pack.h`, `tools/cook/cook_pack.c`, and `game/game.c`.
- In `game/game.c`:
  - Entering a `D64_TRIG_SECRET_EXIT` trigger sets `gs->secret_exit_taken = 1u` and triggers level completion (on D1, requires reactor destroyed just like a normal exit; on D2, secret teleporters may be entered immediately even before the reactor is destroyed!).
- In `engine/core/app.c` & `engine/ui/front.c`:
  - When a main level `L` ends with `secret_exit_taken == 1u`, look up `s` where `manifest->secret_entry_lvl[s] == L`; if found, load secret level `main_level_count + s` (remembering `secret_return_level = L`).
  - When completing a secret level `main_level_count + s`:
    - On **Descent 1**: advance to `secret_entry_lvl[s] + 1` (e.g., S1 -> Level 11, S2 -> Level 22, S3 -> Level 25).
    - On **Descent 2**: return to `secret_return_level` (if reactor was not destroyed) or `secret_return_level + 1` (if reactor was already destroyed).
  - Main-menu level selector displays `L1..L<main_level_count>` (plus unlocked secret levels `S1..S<secret_count>` once cleared or when navigating past `main_level_count`).
  - Victory / ending triggers when completing main level `main_level_count - 1` (Level 27 in D1 Reg, Level 7 in D1 Shareware, Level 24 in D2 Reg).

### 11.3 Authentic Descent 2 Level Names (`engine/ui/front.c`)
`[data]` When `manifest->flags & D64_GAME_FLAG_D2`, display the authentic Descent 2 mine names (levels 1–24 + secrets S1–S6):
- L1–L4 (Zeta Aquilae): `AHAYWEH GATE`, `TURNABOUT BORE`, `WENL MINE`, `ROBBY STATION`
- L5–L8 (Quartzon): `SEASPRING GORGE`, `THE WELL`, `CORALBANK QUARRY`, `RIVERBED MINE`
- L9–L12 (Brimspark): `FIREWALKER MINE`, `LAVAFALLS EXTRACTION`, `COALBANK SHAFT`, `MAGNACORE STATION`
- L13–L16 (Limefrost): `SLEETSTONE TUNNELS`, `ARCTICON CORRIDOR`, `ICEHAMMER CAVERNS`, `TERRAFROST CATACOMBS`
- L17–L20 (Baloris Prime): `Y'TOR III`, `DREC'NILBIE K'LUH`, `NEP-HILIM S'CRUB`, `GYTOWT STATION`
- L21–L24 (Puuma Sphere): `N'NERI RING`, `KWOD A'RIOR`, `IWIHML`, `TYCHO BRAHE`
- S1–S6: `SEGMENT CITY`, `HURDLE CHASE`, `MEPHISTO HARDCORE`, `GALACIA CAVERNS`, `ASCENT LEVEL 1`, `CHAIN REACTION`
- D1 S1–S3: `ASTEROID SECRET BASE`, `ASTEROID MILITARY DEPOT`, `ASTEROID FORTRESS`

---

## 12. Authentic D1 & D2 Trigger Table, Shootable Switches & Segment-Crossing Activation

`[data]` `[spec]` Descent 2 levels contain up to `44` distinct triggers per level (23 of 30 D2 levels exceed 16 triggers; D1 Level 21 has 17), `31` paired portal faces carry **different** triggers on side A vs side B, `233` `WALL_OVERLAY` (`type=6`) shootable switches reside on **solid** walls (`child == -1`), `2` `WALL_CLOSED` (`type=5`) portal faces carry shootable switch overlays (`d2leva-4` `0:2`, `d2levf-4` `348:5`), `53` `CLOSE_WALL` triggers close an initially `WALL_OPEN` (`type=4`) passage or reactivate a forcefield, and up to `156` destructible panels/switches/lights appear in a single level.

### 12.1 Cooked Per-Level Trigger Table (`d64_trig_spawn_t`, zero 16-group cap)
- Replace the 16-bit `trig_mask` / `unlock_mask` bitmask with a dedicated cooked trigger array `lvl->triggers[0 .. hdr->ntriggers - 1]` (`D64_MAX_TRIGGERS = 64u`, `D64_MAX_TRIG_LINKS = 10u`) stored in `DLVL` via the reserved header fields (`uint16_t ntriggers, uint16_t pad_trig, uint32_t off_triggers`) — keeping `sizeof(d64_lvl_hdr_t)` unchanged.
- Each `d64_trig_spawn_t` (`40` bytes, big-endian on cart, byte-swapped in `load_level.c`) encodes ONE `(src_seg, src_side)` trigger attachment:
  - `uint16_t src_seg`, `uint8_t src_side` (`0..5`): exact source face! When opposite sides of a portal carry two different triggers (e.g., `OPEN_WALL` entering vs `CLOSE_WALL` leaving), BOTH sides emit their own `d64_trig_spawn_t` entry.
  - `uint8_t action` (`D64_TACT_*`):
    - `0 = D64_TACT_OPEN_DOOR` (D1 `CONTROL_DOORS` / D2 `0`): opens linked `WALL_DOOR` or destroys linked `WALL_BLASTABLE`!
    - `1 = D64_TACT_CLOSE_DOOR` (D2 `1`): animates closing linked open `WALL_DOOR` if unobstructed (`state = 3u`).
    - `2 = D64_TACT_MATCEN` (D1 `MATCEN` / D2 `2`): activates the EXACT linked `matcens[targets[k]]`!
    - `3 = D64_TACT_EXIT` (D1 `EXIT` / D2 `3`): starts mine exit sequence once reactor/boss is destroyed (or level has none).
    - `4 = D64_TACT_SECRET_EXIT` (D1 `SECRET_EXIT` / D2 `4`): enters secret level (D2: immediately; D1: requires reactor destroyed).
    - `5 = D64_TACT_ILLUSION_OFF` (D1 `ILLUSION_OFF` / D2 `5`): turns linked `WALL_ILLUSION` off (`wall_type = D64_WALL_OPEN`, `see_through = 0`, invisible & passable).
    - `6 = D64_TACT_ILLUSION_ON` (D1 `ILLUSION_ON` / D2 `6`): turns linked illusion wall on (`wall_type = D64_WALL_ILLUSION`, `see_through = 1`, visible & passable).
    - `7 = D64_TACT_UNLOCK_DOOR` (D2 `7`): unlocks linked doors (`key_flags &= ~(D64_DOOR_FLAG_LOCKED | D64_KEY_BLUE | D64_KEY_GOLD | D64_KEY_RED)`), without force-opening them.
    - `8 = D64_TACT_LOCK_DOOR` (D2 `8`): locks linked doors (`key_flags |= D64_DOOR_FLAG_LOCKED`).
    - `9 = D64_TACT_OPEN_WALL` (D2 `9`): opens linked `WALL_CLOSED` / `WALL_CLOAKED` (or closed forcefield) by setting `wall_type = D64_WALL_OPEN`, `state = 2u`, `open_frac = 30u`, `close_timer = 0u`, `key_flags &= ~(D64_DOOR_FLAG_LOCKED | D64_DOOR_FLAG_AUTO)` while **preserving** `d2_flags & D64_DOOR_FLAG_FORCEFIELD` so a later `CLOSE_WALL` can re-enable the forcefield!
    - `10 = D64_TACT_CLOSE_WALL` (D2 `10`): closes linked `WALL_OPEN` / `WALL_ILLUSION` by setting `wall_type = D64_WALL_CLOSED`, `state = 0u`, `open_frac = 0u`, `close_timer = 0u`, `key_flags |= D64_DOOR_FLAG_LOCKED` (re-activating `D64_DOOR_FLAG_FORCEFIELD` if flagged!).
    - `11 = D64_TACT_ILLUSORY_WALL` (D2 `11`): sets linked wall to `wall_type = D64_WALL_ILLUSION`, `see_through = 1u`, `state = 2u`, `open_frac = 30u`.
    - `12 = D64_TACT_LIGHT_OFF` (D2 `12`): sets dim bit in `gs->seg_light_dim[]` for EVERY linked segment `targets[k]`.
    - `13 = D64_TACT_LIGHT_ON` (D2 `13`): clears dim bit in `gs->seg_light_dim[]` for EVERY linked segment `targets[k]`.
  - `uint8_t flags` (`D64_TFLAG_*`):
    - `D64_TFLAG_NO_MESSAGE = 1u << 0` (D2 `p[1] & 1`: suppress HUD toast)
    - `D64_TFLAG_ONE_SHOT   = 1u << 1` (D2 `p[1] & 2` or D1 `flags & 0x0002`: disable permanently after 1 firing)
    - `D64_TFLAG_SHOOTABLE  = 1u << 2` (set for EVERY `WALL_OVERLAY` trigger AND for any `WALL_CLOSED` trigger whose `tmap2` has a destructible switch bitmap!)
  - `uint8_t nlinks` (`0..10`): number of valid entries in `targets[10]`.
  - `uint16_t src_door_idx`: `0xFFFF` if on a solid wall, else index in `doors[]`.
  - `uint16_t src_panel_idx`: `0xFFFF` if none, else index in `panels[]` (for solid-wall `WALL_OVERLAY` switches so shooting swaps their texture to the destroyed/toggled bitmap!).
  - `uint16_t dest_mat`: `0xFFFF` if none, else destroyed switch `DTEX` material for a shootable `WALL_CLOSED` portal switch (e.g. `d2leva-4` `0:2`).
  - `int16_t src_center[3]`: integer center of the source face.
  - `uint16_t targets[10]`: cooked target index per link — `door_idx` for door/wall/illusion actions, `matcen_idx` (`0..nmatcens-1`) for `D64_TACT_MATCEN`, or `seg` (`0..nsegs-1`) for `D64_TACT_LIGHT_OFF`/`LIGHT_ON` (`0xFFFF` if unresolved).
- **Cooker (`tools/cook/d64_formats.c` & `cook_pack.c`)**:
  - Preserve D2 trigger byte `p[1]` (`NO_MESSAGE` bit 0, `ONE_SHOT` bit 1) alongside `t->type` (`0..13`) in `d64_rdl_trigger_t` (for D1 gver <= 30, map D1 flag bits cleanly to `D64_TACT_*` and preserve `ONE_SHOT` bit `0x0002`).
  - **Bake quads for `WALL_OPEN` doors targeted by `CLOSE_WALL`/`ILLUSORY_WALL`**: when a `WALL_OPEN` door is targeted by any `CLOSE_WALL` or `ILLUSORY_WALL` trigger (and has textures), DO bake its 4-corner portal quad `dr->part_idx` so it renders cleanly when closed!
  - **Do NOT lock initially `WALL_OPEN` forcefields**: record `dr->d2_flags |= D64_DOOR_FLAG_FORCEFIELD` if its texture has `tmap_flags & 0x04`, but only set `D64_DOOR_FLAG_LOCKED` if `gw->type != D64_WALL_OPEN`. At runtime, forcefields only shock/bounce/render-shimmer while `dr->wall_type == D64_WALL_CLOSED && dr->state == 0u`!
  - **Expanded `D64_MAX_PANELS = 192u`**: recognize both `Effects[].dest_bm_num >= 0` AND D2 `tmap_destroyed[t2] >= 0` (`collide` rule for lights/switches without `eclip`), prioritizing `WALL_OVERLAY` switch sides first so zero switches are ever dropped. Store `uint8_t panel_broken[24]` (192 bits) + `uint8_t trig_disabled[D64_MAX_TRIGGERS]` (64 bytes) in `d64_game_state_t`.

### 12.2 Authentic Activation Rules (`game/game.c`)
1. **Fly-Through Triggers (`!(tr->flags & D64_TFLAG_SHOOTABLE)`)**:
   - Triggered **ONLY** when an alive player (or D2 Guide-Bot) crosses from segment `seg_prev` into `seg_next` (`seg_prev != seg_next`) during `step_ship_motion()`!
   - Record every crossed `(from_seg, from_side)` portal hop during `step_ship_motion()` (if a single tick skips across 2 adjacent portals, walk the 1–2 hop portal path so no trigger is ever missed!).
   - For each crossed `(from_seg, from_side)`, fire every non-disabled, non-shootable `lvl->triggers[ti]` matching `src_seg == from_seg && src_side == from_side`!
   - **Never** fire fly-through triggers by proximity radius (`d2 < 22*22`) or from the wrong side of a one-way portal!
   - **Repeatable vs One-Shot**: ONLY set `gs->trig_disabled[ti] = 1u` if `(tr->flags & D64_TFLAG_ONE_SHOT)`! Repeatable fly-through triggers (like `OPEN_WALL` / `CLOSE_WALL` pairs or auto-closing door triggers) fire every time the player crosses that portal face!
   - For `D64_TACT_MATCEN`: do not re-trigger a matcen that is already `active` or within its `150`-tick (`5 s`) post-wave cooldown (`mc->cooldown`).
2. **Shootable Switches (`tr->flags & D64_TFLAG_SHOOTABLE`)**:
   - Triggered **ONLY** when a **player weapon** (including Lasers, Super Lasers, Vulcan, Gauss, Spreadfire, Helix, Plasma, Phoenix, Fusion, **Flares**, **Omega Cannon**, and all Missiles!) hits the switch face `(hit_seg, hit_side)` — NEVER by flying near it!
   - **Solid-wall hit order (`s->coll[]`)**: BEFORE sticking a Flare, bouncing a Phoenix bolt, or detonating on `ct`, extract `hit_side = (uint8_t)(ct->side_flags & 7u)` and run `check_shot_hit_side(lvl, sh->seg, hit_side, prev_pos, sh->owner)`!
     - If an enabled shootable trigger matches `(sh->seg, hit_side)`: break its `src_panel_idx` (if `!= 0xFFFF`, swapping the switch texture to its destroyed/toggled bitmap with `D64_SFX_MONITOR` + FX + `+100` score and disabling the trigger once blown out!), and call `fire_level_trigger(lvl, ti, sh->owner, prev_pos, 1)`.
     - Also break any unbroken non-trigger `lvl->panels[]` matching `(sh->seg, hit_side)`.
   - **Blocking-portal hit check (`s->portal[]`)**: Check blocking portals (`d64_door_blocks(gs, pt->door_idx)` and `plane_dist_q14(pt->plane_n, pt->plane_d, sh->pos) < 0`) for **BOTH** player shots AND robot shots inside the projectile substep loop!
     - On a player shot hitting a blocking portal: first run `check_shot_hit_side(lvl, sh->seg, pt->side, prev_pos, sh->owner)` (handles `WALL_CLOSED` shootable switches like `d2leva-4` `0:2` and swaps `dr->material_id = tr->dest_mat`!). Then handle forcefield bounce, blastable wall damage, or `try_open_door()`!
   - **Preserve `dr->wall_type`, `trig_disabled[]`, and `panel_broken[]` in Save/Load (`d64_game_save_pack` / `unpack`)**: pack `dr->wall_type` into the top 4 bits of door bytes `[2..3]` (`hp` in low 12 bits), pack `trig_disabled[0..63]` (64 bits = 8 bytes) in save header bytes `[48..55]`, and `panel_broken[0..11]` across `[20..23]` + `[56..63]`, preserving the exact 64-byte save header size!


## Seamless Shoot-Only Secret Doors (`WCF_HIDDEN` / `D64_DOOR_FLAG_HIDDEN`)

- **Hidden Door Detection**:
  - `WCF_HIDDEN = 0x08` (`bit 3`) in `WallAnims[clip_num].flags` marks concealed secret doors in both Descent 1 and Descent 2.
  - At cook time (`cook_pack.c`), set `D64_DOOR_FLAG_HIDDEN (0x04u)` in `dr->d2_flags` whenever a door's `WallAnim` has `(wa->flags & 0x08u) != 0u`.
- **Seamless Wall Lighting**:
  - When baking the closed portal quad for a door with `D64_DOOR_FLAG_HIDDEN`, compute each corner's vertex RGB using the **exact same `uvls[c].l` lighting formula as solid segment walls** (with neutral white `255, 255, 255` base color and NO `lum >= 150` bright floor and NO colored key/door tint) so closed secret doors blend seamlessly into adjacent walls instead of glowing brightly.
- **Shoot-Only Activation (Zero Proximity Auto-Open)**:
  - Doors with `D64_DOOR_FLAG_HIDDEN` NEVER auto-open when the player flies nearby; they open ONLY when **shot** by a weapon (or opened by a trigger).
  - Normal non-hidden `D64_WALL_DOOR` doors tighten proximity bump-open distance from `26` units to `12` units (opening when shot or bumped right at the door face rather than from across the room).


## Smooth Full-Frame Door & Sub-Tick Animation Interpolation

- **Full-Frame `WallAnim` Doors (`D64_DOOR_MAX_FRAMES = 12`)**:
  - Expand `anim_mats[]` in `d64_door_spawn_t` and `d64_door_t` from `5` to `12` frames (`D64_DOOR_MAX_FRAMES = 12u`) so Descent 1 & 2 doors preserve all 100% of their authentic `WallAnim` frames (6–11 frames instead of decimated 5-frame steps).
  - Map `open_frac` (`0..30`) smoothly across `0..(anim_count - 1)` using sub-tick interpolation (`eff_open_q8 = (open_frac << 8) + (state == 1 ? +interp_q8 : (state == 3 ? -interp_q8 : 0))`).
- **Sub-Tick 60 FPS Render Interpolation (`d64_render_set_interp(uint8_t q8)`)**:
  - In `engine/core/app.c`'s interactive loop, pass `interp_q8 = (uint8_t)((accum_us * 256u) / D64_TICK_US)` (`0..255`; `0` in deterministic selftest so frame hashes remain bit-exact) to the renderer:
    - **Doors**: interpolate `open_frac` across all `anim_count` frames (`<= 12`).
    - **Robot Joint Animations**: advance `anim_t` smoothly between 30 Hz ticks (`min(255, anim_t + ((step * interp_q8) >> 8))`) so articulated robot arms/turrets/legs swing smoothly at up to 60 FPS.
    - **Sliding Wall & Forcefield UVs**: compute UV offsets from `(tick << 8) + interp_q8` (`>> 8`) so lava, water, and forcefields scroll smoothly at 60 FPS.
    - **Flying Projectiles & Tumbling Debris**: extrapolate non-stuck projectile positions by `(vel / 30) * interp_q8 >> 8` and advance explosion/sprite frames cleanly across sub-ticks.


## Automated Level 1 Playthrough Capture (`D64_PLAYTHROUGH=1`)

- **Build-Gated Harness (`D64_PLAYTHROUGH=1`, default `0`)**:
  - Compiled exclusively when `D64_PLAYTHROUGH=1` (zero bytes added to standard cart builds), placed in `.tlbcode.test` (`engine/code/test.c`).
  - Plays a real, unscripted, 6-DOF virtual-pilot playthrough of Level 1 (`level_index = 0`) on `TRAINEE` difficulty:
    1. Brief Title screen (`30` frames) and Briefing screen with spinning 3D robot preview (`90` frames).
    2. Real-time BFS-guided 6-DOF flight through Level 1 using genuine `d64_game_tick()` and `d64_pad_t` inputs (never teleporting):
       - Engages nearby hostile robots with LOS using lasers/missiles, fires flares in corridors, collects reachable keys (`POW 4/5/6`), shoots shootable switches/doors blocking progression, destroys the Reactor, and flies all the way through the 4-stage escape tunnel + exterior explosion + Mission Tally (`60` frames).
    3. Captures every rendered frame (`30 Hz` locked, `sys_shot()`) and emits structured `PT_MUSIC <frame> <song>` and `PT_SFX <frame> <sfx_id> <vol> <pan>` lines to the harness log so an offline host tool (`tools/run/make_playthrough_video.py`) can mix the cooked `DSFX` sound effects + `FluidR3_GM` WAV soundtrack into a synchronized 30 fps H.264/AAC `.mp4` video.

## Blast Scorch Decals, Emissive Glow & Live 3D PIP Camera (Wave 2)

All three world-rendering enhancements are runtime-configurable via `g_d64_opts` (`decals_on`, `emissive_on`, `pip_mode`) with zero post-boot heap allocations and zero impact on stock 4 MiB RDRAM budgets:

1. **Wall Blast Scorch Decals (`g_d64_opts.decals_on`, `D64_GPU_DECAL`)**:
   - Store a compact ring buffer of `D64_MAX_DECALS = 32u` wall decals (`d64_decal_t`: `int16_t pos[3]` world units, `int8_t normal[3]` Q0.7 unit normal, `uint16_t seg`, `uint8_t radius` in world units `2..6`, `uint8_t active`, `uint16_t ttl` ticks up to `900u` = 30 s) inside `d64_game_state_t` (cleared on level start, zero heap).
   - Whenever a projectile impacts a solid wall (using the exact hit position, segment, and collision triangle outward normal from `collide_sphere_segment` / wall hit check; skip flares and vulcan/non-explosive misses or give small `2 u` laser/vulcan burn marks vs `5 u` missile/plasma/fusion scorch craters), record a decal in the ring buffer (`decal_head = (decal_head + 1u) % D64_MAX_DECALS`).
   - Each tick, decrement `ttl` and clear expired decals (`ttl == 0`).
   - In `engine/render/render.c`: when `g_d64_opts.decals_on != 0u`, for each active decal in a visible segment (`s_seg_vis_flags[dc->seg]`), build a tangent-plane quad (`±radius` along orthonormal tangent vectors `u, v` perpendicular to `normal`, nudged `+0.25 u` along `normal`) in GPU scratch memory (`d64_gpu_scratch_verts`), render using `D64_GPU_FLAT | D64_GPU_DECAL | D64_GPU_TRANSLUCENT | D64_GPU_TWO_SIDED` (or dark scorch texture/shaded octagon/quad with dark charcoal center `0x1085u` fading smoothly during its last `60` ticks via `d64_gpu_set_xlu_alpha`) so N64 hardware `ZMODE_DECAL` eliminates Z-fighting cleanly against coplanar walls.
2. **Full-Bright Emissive Glow (`g_d64_opts.emissive_on`)**:
   - When `g_d64_opts.emissive_on != 0u`:
     - **Lava, Forcefields & Intact Lit Wall Panels**: In `engine/render/render.c`, wall batches whose material has `D64_MAT_LAVA` or `D64_MAT_FORCEFIELD`, or batches belonging to an intact lit panel (`(p->flags & D64_PANEL_FLAG_LIGHT) != 0u` and not broken in `gs->panel_broken`), ignore `seg_light_dim` darkening and apply a `+40` vertex brightness boost so lights and lava stay vividly glowing even in darkened or shot-out rooms.
     - **Robot Thruster / Core Glow**: Active non-cloaked, non-reactor robots moving faster than `6 u/s` (or with `awareness > 0`) emit a subtle translucent engine-glow billboard (`D64_SPR_MUZZLE` / `D64_SPR_SPARK_3`, `D64_GPU_TRANSLUCENT`, `xlu_alpha = 110u`) slightly behind their rear (`r->pos - r->fwd * radius`) so active enemies remain legible and atmospheric in dark/fogged corridors.
   - When `g_d64_opts.emissive_on == 0u`: disable the emissive boost and robot thruster glow billboards.
3. **Live 3D Picture-in-Picture (PIP) Camera (`g_d64_opts.pip_mode`)**:
   - Configurable modes: `0 = OFF`, `1 = GUIDED` (auto-shows live nose-cam when P1 has an active `D64_SHOT_GUIDED` in flight), `2 = REAR+GUIDED` (persistent rear-view mirror in 1P gameplay, automatically switching to Guided Missile nose-cam when a Guided Missile is active).
   - Also toggleable on the fly during 1P gameplay via **L + C-Down** (edge-triggered, cycling `pip_mode` or toggling rear-view mirror on/off and displaying a brief HUD toast `"REAR VIEW ON"` / `"REAR VIEW OFF"`).
   - Disabled automatically during 2P splitscreen, exterior exit sequence, and automap/pause screens to stay well within stock 4 MiB frame budgets.
   - **Rendering (`engine/core/app.c` & `engine/render/render.c`)**:
     - Placed in the top-right corner below the score line (`logical x=216, y=22, w=96, h=64`, mapped proportionally to physical display width/height for `320×240`, `640×240`, `640×400`, and `320×240 32B`).
     - Clear only that sub-rectangle's color & Z-buffer (`d64_gpu_clear_rect(216, 22, 96, 64, 0x0001u, 1, 1)`), construct a temporary `d64_ship_t pip_cam` (for Guided Missile: `pos = sh->pos`, `seg = sh->seg`, `orient` facing `sh->vel`; for Rear-View: `pos = p0->pos`, `seg = p0->seg`, `orient.f = -p0->orient.f`, `orient.r = -p0->orient.r`, `orient.u = p0->orient.u`), and render with `d64_render_world_ex(lvl, gs, &pip_cam, &pip_vp, NULL)` (using a compact portal visibility cap when rendering PIP so frame time stays fast on stock 4 MiB!).
     - Draw a crisp 1 px HUD border (`0x2fe9u` green for `GUIDED`, `0x07ffu` cyan for `REAR`) and tiny label (`"GUIDED"` / `"REAR"`) in the 2D HUD pass right after.

