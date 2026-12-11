# Behavioral Spec: Descent 2 Weapons, Ship Systems, AI & World Mechanics

**Scope:** Clean-room behavioral specification for Descent 2 gameplay parity (`include/d64/{pack.h,game.h}`, `tools/cook/cook_pack.c`, `game/game.c`, `engine/render/render.c`, `engine/ui/front.c`) running cleanly inside the unified stock 4 MiB N64 engine alongside Descent 1. Provenance tags follow `docs/PROVENANCE.md` (`[data]`, `[spec]`).

---

## 1. Descent 2 Weapons (Primary 5..8, Super Laser L5–L6, Secondary 5..9)

`[data]` Parameters verified from `DESCENT2.HAM` (`HAM!` v3):

### 1.1 Primary Weapons (`primary_weapon = 0..8`, `laser_level = 1..6`)
| Slot | Weapon | Powerup ID | Damage | Speed (u/s) | Fire Wait | Cost | Behavior |
|---|---|---|---|---|---|---|---|
| `0` | Laser L1–L4 + **Super Laser L5–L6** | `3` (L1–4), `32` (L5–6) | `12.0` (L5), `12.5` (L6) | `135` | `0.250 s` (8 t) | `0.75` en | Picking up `POW_SUPER_LASER` (`32`) upgrades `laser_level` `4 -> 5 -> 6` (or `1 -> 5` if `< 5`); fires vivid green/cyan twin (or quad) bolts. |
| `5` | **Gauss Cannon** | `28` | `25.0` | `700` | `0.150 s` (5 t) | `2` Vulcan ammo | Shares Vulcan ammo pool; high-velocity explosive slug (`splash = 10 u`, bright spark burst on impact). |
| `6` | **Helix Cannon** | `29` | `11.0 × 5` | `130` | `0.150 s` (5 t) | `0.75` en | Fires a **5-bolt fan spread** (`-20°, -10°, 0°, +10°, +20°`) whose fan plane rotates `36°` per shot; glowing teal plasma bolts. |
| `7` | **Phoenix Cannon** | `30` | `12.0` | `140` | `0.120 s` (4 t) | `1.00` en | **Wall-bouncing** plasma fireball (`bounces_left = 2`; reflects velocity `v' = v - 2*(v·n)*n` off solid walls before detonating on the 3rd wall or any robot hit). |
| `8` | **Omega Cannon** | `31` | `7.0`/tick | hitscan `100 u` | `0.100 s` (3 t) | Omega cap (`0..100`) | Instant lightning arc snapping to nearest visible robot within `25°` cone & `100 u` range; drains internal `omega_charge` (`8`/shot), which recharges from ship energy (`+3`/tick) when idle. |

- `[spec]` Cycling primary weapons (`D-Left` / `C-Left` / weapon-cycle button) cycles cleanly through all owned primaries (`0..8` when `D64_GAME_FLAG_D2`, `0..4` on D1).

### 1.2 Secondary Weapons (`secondary_weapon = 0..9`)
| Slot | Weapon | Powerup ID(s) | Damage | Speed (u/s) | Fire Wait | Splash (u) | Behavior |
|---|---|---|---|---|---|---|---|
| `5` | **Flash Missile** | `38` (1), `39` (4) | `9.0` | `110` | `0.600 s` (18 t) | `80` | Blinding flash detonation: stuns robots within `80 u` (`blind_ticks = 90` = 3 s, halting their firing & causing aimless drift). |
| `6` | **Guided Missile** | `40` (1), `41` (4) | `55.0` | `60` | `0.300 s` (9 t) | `40` | High-turn-rate tracking missile (steers smoothly toward aimed/nearest visible hostile robot). |
| `7` | **Smart Mine** | `42` (pack of 4) | `30.0` | `0` (stationary) | `0.200 s` (6 t) | `24` | Arm delay `1.0 s`, triggers when hostile enters `18 u`, detonates AND spawns **3 homing smart-mine plasma bolts** (`dmg = 12`, `speed = 110`). |
| `8` | **Mercury Missile** | `43` (1), `44` (4) | `50.0` | `400` | `0.750 s` (22 t) | `30` | Ultra-fast straight-flying sniper missile. |
| `9` | **Earthshaker Missile** | `45` (1) | `220.0` | `120` | `1.500 s` (45 t) | `80` | Massive shockwave detonation + spawns **6 homing Earthshaker submunitions** (`dmg = 40`, `speed = 90`) + `20`-tick camera shake! |

---

## 2. Descent 2 Ship Systems (`d64_ship_t`)

`[spec]` Compact per-ship fields (zero heap):
- `uint8_t d2_flags`: bitmask of owned D2 ship systems:
  - `D64_D2_AFTERBURNER = 1u << 0` (`POW_AFTERBURNER = 36`)
  - `D64_D2_HEADLIGHT   = 1u << 1` (`POW_HEADLIGHT   = 37`)
  - `D64_D2_CONVERTER   = 1u << 2` (`POW_CONVERTER   = 34`)
  - `D64_D2_AMMO_RACK   = 1u << 3` (`POW_AMMO_RACK   = 35`)
  - `D64_D2_HEADLIGHT_ON = 1u << 4` (active toggle)
- `uint8_t afterburner_charge` (`0..255`, starts full `255` on pickup):
  - `[data]` `AFTERBURNER_USE_SECS = 3`: while Afterburner input is active and charge > 0, drains `3` units/tick (~2.8 s full burn) and boosts forward thrust to `2.0×` max speed. When released and `energy > 10`, recharges `+1`/tick while drawing `0.33` energy/tick.
  - `[spec]` N64 control binding: holding **Z + L** (or **L** while moving forward with C-Up) activates Afterburner when owned; HUD displays an `AB` bar when owned.
- **Headlight**: toggleable in Pause menu (and auto-enabled on pickup when `energy > 25`); boosts lighting on forward-facing walls/robots (`+48` light bonus inside `80 u`) while draining `1` energy every `60` ticks (auto-offs at `energy <= 10`).
- **Energy-to-Shield Converter**: converts `2` energy -> `1` shield (triggered from Pause quick-action or automatically when player triggers converter hotkey while `shields < 100 && energy > 20`).
- **Ammo Rack**: immediately doubles secondary missile caps (`20 -> 40` Concussion, `10 -> 20` Homing/Prox/Flash/Guided/SmartMine/Mercury, `5 -> 10` Smart/Mega/Earthshaker) and Vulcan/Gauss cap (`10000 -> 20000`).
- **Full Map (`POW_FULL_MAP = 33`)**: immediately marks every segment `0..nsegs-1` as visited in `gs->visited_segs[]`.

---

## 3. Descent 2 Special AI & 6 Planet Bosses

`[data]` Extend `d64_rob_def_t` (using compact bytes so `DROB` stays `< 6 KiB`) with D2 archetype flags from `DESCENT2.HAM`:
- `uint8_t weapon_type2`, `uint8_t d2_flags` (`bit0 = companion/Guide-Bot`, `bit1 = thief`, `bit2 = kamikaze`, `bit3 = energy_drain`), `uint8_t energy_blobs`.

### 3.1 Guide-Bot (`companion == 1`, robot ID `33`)
`[spec]`
- **Friendly**: never fires at players, never damaged by player shots, excluded from `robots_total` hostile count and boss checks.
- **Navigation**: periodically computes a BFS target segment in priority order:
  1. Nearest uncollected Key (`BLUE` -> `GOLD` -> `RED` needed by a locked door in the level)
  2. Nearest unopened Reactor or Boss segment (if reactor alive)
  3. Exit segment (once reactor destroyed)
- Moves smoothly toward the player when far (`> 90 u`), then leads 1–2 segments ahead along the BFS path toward the current goal, glowing brightly so the player can follow it through complex mines.

### 3.2 Thief-Bot (`thief == 1`, robot ID `42`)
`[spec]`
- Fast, agile robot (`speed × 1.35`) that rushes toward the player; on contact (`dist < r_ship + r_bot + 4`), steals one owned upgrade (priority: Quad Lasers, Cloak, Invulnerability, highest secondary/primary weapon, or `20` energy), records the stolen item ID in `gs->thief_stolen[8]`, plays `D64_SFX_POWERUP`, displays HUD alert `"THIEF STOLE ITEM!"`, and flees away from the player for `180` ticks (`6 s`).
- When the Thief-Bot is destroyed, it drops all stolen items back into the mine at its death position!

### 3.3 Kamikaze & Energy-Drain Robots
- **Kamikaze** (`robots 35, 49, 58`): charges directly toward the player; on contact (`dist < r_ship + r_bot + 4`), detonates immediately (`35` splash damage within `25 u`, self-destructs with explosion FX & debris).
- **Energy-Drain** (`robot 44`): melee/attack additionally drains `12` player energy per hit.

### 3.4 All 6 Descent 2 Planet Bosses (`boss_flag = 21..26`)
`[data]` Verified from `DESCENT2.HAM` and D2 boss tables (`idx = boss_flag - 21`, `0..5`):
- `hp`: `[2750, 3250, 3750, 3250, 4750, 5500]` (scaled by difficulty `{0.5, 0.75, 1.0, 1.25, 1.5}`).
- **Dual weapons**: alternates between `weapon_type` and `weapon_type2` when firing.
- **Cloak & Teleport**: all 6 D2 bosses cloak (`7 s` duration every `10–15 s`) and teleport to a valid BFS segment after accumulating hit damage, matching D1 boss behavior.
- **Boss Gating / Spew**:
  - `spews_energy[6] = { 1, 1, 0, 1, 0, 1 }`: when hit by an energy weapon, eligible bosses gate in helper robots (up to active cap) and/or fire `energy_blobs` bursts.
  - `spews_matter[6] = { 0, 0, 1, 1, 1, 1 }`: when hit by a matter/missile weapon (Vulcan/Gauss/missiles), eligible bosses gate in helper robots.
  - `spew_more[6]    = { 0, 1, 0, 0, 0, 0 }`: Quartzon Boss (`boss_flag 22`) gates 2 helpers on 50% of gates.
- Destroying any boss with `boss_flag != 0` opens the level's reactor control doors and starts the mine self-destruct countdown.

---

## 4. Descent 2 World Triggers, Forcefields & Sliding Textures

`[spec]`
- **Extended Trigger Kinds (`include/d64/pack.h`)**:
  - Keep existing `0=NONE, 1=EXIT, 2=OPEN_DOORS, 3=MATCEN, 4=SECRET_EXIT`, and add:
  - `5 = D64_TRIG_CLOSE_DOOR` (`trigger_action 1, 8, 10`: closes/locks linked door or forcefield)
  - `6 = D64_TRIG_UNLOCK_OPEN` (`trigger_action 7, 9, 11`: unlocks linked locked door OR disables linked forcefield/closed wall permanently!)
  - `7 = D64_TRIG_LIGHT_TOGGLE` (`trigger_action 12, 13`: toggles lighting on linked segment)
- **Forcefields (`D64_DOOR_FLAG_FORCEFIELD`)**:
  - Cooked from `tmap_info.flags & 0x04` (on `tmap1` or `tmap2` of a wall).
  - While active (`state == 0`), blocks movement, bounces the ship back, deals `4` shield damage with spark/hum SFX, and renders with `D64_GPU_TRANSLUCENT` shimmer.
  - When disabled by a linked `D64_TRIG_UNLOCK_OPEN` switch (or `D64_TRIG_OPEN_DOORS`), opens permanently so the player can fly through!
- **Lava Damage & Sliding Textures (`d64_material_t`)**:
  - Pack `int8_t slide_u, slide_v` (scaled from `tmap_info.slide_u/v`) and `uint8_t mat_flags` (`bit0 = LAVA`, `bit1 = WATER`, `bit2 = FORCEFIELD`) in `d64_material_t` (using existing padding bytes so `sizeof(d64_material_t)` stays unchanged!).
  - Renderer offsets UVs by `(slide_u * tick, slide_v * tick)` modulo 1024 on sliding lava/water/energy materials.
  - Colliding with a `LAVA` solid face deals `4` shield damage (rate-limited every `10` ticks) with hit SFX.

---

## 5. Authentic Damage Parity Rules (D1 & D2)

`[data]` `[spec]` Exact runtime combat math required across both Descent 1 and Descent 2:
1. **D2 Spreadfire Weapon ID**: On `D64_GAME_FLAG_D1`, player Spreadfire reads `DWPN[20]` (`10` dmg, `200 u/s`); on `D64_GAME_FLAG_D2`, player Spreadfire MUST read **`DWPN[12]`** (`9` dmg, `130 u/s`), because `W20` is a robot weapon in D2.
2. **Enemy Smart Missile Children (`W29` vs `W19`)**: When `detonate_shot()` spawns Smart Missile (`D64_SHOT_SMART`) children, use **`DWPN[29]`** (`[11,12,13,14,15]` D1, `[4,6,9,11,13]` D2) when `owner == SHOT_OWNER_ROBOT`, and **`DWPN[19]`** (`35`) only when `owner < player_count`.
3. **D1 Level 27 Super Boss (`boss_flag == 2`)**: Never override `def->weapon_type` with `17` when `def->weapon_type` is valid — Level 7 Boss (`R17`) uses `def->weapon_type == 17` (Smart), and Level 27 Super Boss (`R23`) uses **`def->weapon_type == 28`** (`ROBOT_MEGA_ID`: `[80,80,80,120,150]`, `splash=80`, `homing=1`).
4. **Authentic Splash Damage (`apply_splash`)**:
   - Linear distance falloff: `dmg = (max_dmg * (radius - dist)) / radius` (clamped `>= 1` when `dist < radius`).
   - Wall visibility check: require `d64_los_clear(lvl, gs, seg, center, target_seg, target_pos)` so blasts do not pass through solid walls.
   - Apply splash to **all** valid targets in range including the player shooter (`owner < player_count` hurts self if within `radius`, taking `dmg / 4` on D2 Trainee `diff == 0` and full falloff otherwise; robots hurt players and other robots of different type).
5. **D2 Earthshaker & Smart Mine Submunitions**:
   - Player Earthshaker (`W40`): spawns **6** homing `W54` (`EARTHSHAKER_MEGA_ID`) submunitions reading **`DWPN[54]`** (`dmg=100`, `speed=285`, `splash=80`).
   - Robot Earthshaker (`W58`, Level 24 Boss `R64`): map `wp_id == 58` in `robot_shot_kind()` to `D64_SHOT_EARTHSHAKER`; on detonation spawns **6** homing `W59` submunitions reading **`DWPN[59]`** (`[9,15,20,27,30]`, `speed=80`, `splash=50`).
   - Player Smart Mine (`W38`): spawns **6** homing `W47` (`SMART_MINE_HOMING_ID`) submunitions reading **`DWPN[47]`** (`dmg=25`, `speed=90`).
   - Robot Smart Mine (`W53`, Quartzon Boss `R46`): map `wp_id == 53` to `D64_SHOT_SMART_MINE`; spawns **6** homing `W49` submunitions reading **`DWPN[49]`** (`[12,13,14,15,16]`, `speed=65`).
6. **Fusion Charge Multiplier**:
   - Authentic formula: `multiplier = 1.0 + charge_sec / 2.0` -> at `chg` ticks (`0..60`, 30 Hz = `0..2.0 s`), `dmg = (base_dmg * (60 + chg)) / 60` (`1.0×` uncharged to **`2.0×`** at 2.0 s: `60..120`/bolt in D1, `30..60`/bolt in D2; halved in non-coop MP).
7. **D2 Quad Laser `0.75×` Multiplier**:
   - On `D64_GAME_FLAG_D2`, when `sh->quad_lasers` is active, scale each laser bolt's damage by `3 / 4` (`(dmg * 3 + 2) / 4`). Keep `1.0×` on `D64_GAME_FLAG_D1`.
8. **D2 Gauss vs Bosses & Matter-Resistant Bosses**:
   - When `D64_SHOT_GAUSS` (`W32`) hits any boss (`bot->is_boss`), scale damage by `(10 - diff) / 10` (`100%` Trainee -> `60%` Insane).
   - Bosses with matter-resistance (`boss_flag == 23` Brimspark Boss) take `splash_dmg / 4` from splash explosions.
9. **Data-Driven `DWPN[30..40]` & Rounded Cooking**:
   - `cook_weapons()` rounds `(src->strength[d] + 32768) >> 16` instead of truncating (`9.8 -> 10`, `10.5 -> 11`, `11.2 -> 11`, `12.5 -> 13`), and all D2 player weapons (`30..40`) read `DWPN[wp_id]` with fallback constants.
10. **Melee / Claw Damage Scaling**:
    - Scale melee claw damage fairly across difficulties (`[5, 9, 12, 15, 18]` — `5` on Trainee `diff == 0`, matching D2's Trainee `÷ 2` rule).
11. **D2 `badass` Robot Death Explosions**:
    - Cook `uint8_t badass` into `d64_rob_def_t` from `DESCENT2.HAM` (`robot_info + 126`, `0` on D1).
    - Whenever a robot with `badass > 0` dies (whether shot dead or kamikaze contact!), trigger `apply_splash(lvl, SHOT_OWNER_ROBOT, bot->pos, bot->seg, badass * 2 + 10, badass * 2)` (e.g. kamikaze `badass=20` -> `dmg=40, radius=50`, Thief `badass=17` -> `dmg=34, radius=44`, with linear falloff + LOS!).

---

## 5b. Additional Weapon Parity Rules (D1 & D2)

`[data]` `[spec]` Close all remaining weapon/projectile edge cases verified against `DESCENT2.HAM`:
1. **Energy Weapons Bounce Off Active Forcefields**:
   - When a player energy weapon (`!sh->is_matter` and `sh->kind != D64_SHOT_FLARE`) hits an active forcefield portal (`(dr->d2_flags & D64_DOOR_FLAG_FORCEFIELD) && dr->wall_type == D64_WALL_CLOSED && dr->state == 0u`), reflect velocity `v' = v - 2*(v·n)*n` off `pt->plane_n`, nudge `sh->pos` off the plane, emit `D64_SFX_HIT` + spark FX, and subtract `15` ticks from `sh->ttl` (so bolts cannot bounce forever between facing forcefields). Matter weapons (`is_matter == 1`) and Flares do NOT bounce off forcefields.
2. **Omega Cannon vs Walls, Switches, Doors, Blastable Walls & PvP Players**:
   - In addition to locking onto visible hostile robots within its `25°` cone & `100 u` range, allow Omega to lock onto hostile PvP players in Anarchy/Team Anarchy (scaled by D2 `multi_damage_scale = 0.50×`).
   - When no robot/PvP target is locked, ray-march along `sh->orient.f` up to `100 u` (4 u steps, tracking `seg` through open portals): on hitting a solid wall (`s->coll[]`) or blocking portal (`s->portal[]`), snap `omega_bolt_p1` to the impact point, run `check_shot_hit_side()` (firing shootable switches & breaking panels!), damage `WALL_BLASTABLE`, or call `try_open_door()` on unlocked `WALL_DOOR`!
3. **Explosive Weapon Expiration (`sh->ttl == 0`)**:
   - Whenever an active projectile with `sh->splash > 0u` OR `kind` in `{D64_SHOT_SMART, D64_SHOT_PROX, D64_SHOT_SMART_MINE, D64_SHOT_EARTHSHAKER, D64_SHOT_FLASH}` expires (`sh->ttl == 0u`), call `detonate_shot(lvl, sh, sh->pos)` instead of silently deleting it!
4. **D2 Robot Special Weapons (`robot_shot_kind` & `fire_robot_weapon`)**:
   - `W44` / `W45` (Robot Phoenix / Super-Phoenix): map to `D64_SHOT_PHOENIX` and set `bounces_left = 2u` (robot shots bounce off both solid walls AND closed portals while `bounces_left > 0`!).
   - `W50` (Robot Flash Missile): map to `D64_SHOT_FLASH`.
   - `W51` (Robot Prox Bomb) & `W53` (Robot Smart Mine, Boss 22): map to `D64_SHOT_PROX` / `D64_SHOT_SMART_MINE`; drop at gentle drift velocity (do NOT clamp speed up to `40 u/s`), `arm_ticks = 30u`, `ttl = 900u`, and allow robot-owned mines (`sh->owner == SHOT_OWNER_ROBOT`) to detonate when an alive player enters trigger radius (`14 u` Prox / `18 u` Smart Mine)!
   - `W52` (Robot Gauss): map to `D64_SHOT_GAUSS`.
   - `W55` (Robot Mercury): map to `D64_SHOT_MERCURY`.
   - `W57` (Robot Smart Missile): map to `D64_SHOT_SMART` (spawns `W29` smart children!).
5. **D2 `energy_blobs` (All Robots) & `smart_blobs` (On Death)**:
   - Pack `smart_blobs` (`0..15`) into the high nibble of `d64_rob_def_t.energy_blobs` (`(smart_blobs << 4) | (energy_blobs & 0x0F)` — zero struct size change!).
   - When ANY active robot with `(energy_blobs & 0x0F) > 0` (including non-boss `R34`, `R40`, `R54` and bosses `R31`, `R52`, `R62`, `R64`) takes a hit from a player energy weapon (`!is_matter`), probabilistically release `1..2` homing `W29` (`D64_SHOT_SMART_PLASMA`) blobs!
   - When a robot with `(energy_blobs >> 4) > 0` (`R24`, `R59`, `smart_blobs = 4`) is destroyed, release `smart_blobs` homing `W29` (`D64_SHOT_SMART_PLASMA`) blobs around its death position!
6. **Guided Missile Glancing Bounce, D2 PvP Weapon Scaling, Flash Player Blind & D2 Zero-Energy Flares**:
   - Guided Missile (`D64_SHOT_GUIDED`): starts with `bounces_left = 1u`; if it hits a wall at a glancing angle (`dot(dir, n) > -10922`, i.e. `> -1/6`), bounce once cleanly instead of detonating; on a direct hit (`<= -1/6`), clear `bounces_left = 0` and detonate!
   - D2 Multiplayer `multi_damage_scale`: in non-coop PvP, scale Helix by `3/4` (`0.75×`), Phoenix by `3/5` (`0.60×`), Omega by `1/2` (`0.50×`), matching `DESCENT2.HAM`.
   - Flash Missile (`D64_SHOT_FLASH`): in addition to blinding robots within `80 u`, blind any alive player within `80 u` with LOS (`pl->flash_ticks = 45..75`, scaled by proximity; enemy Flash missiles or PvP Flash missiles).
   - Flares: on `D64_GAME_FLAG_D2`, allow firing Flares even when `sh->energy == 0` (draining `1` energy if `energy > 0`, otherwise free); in both D1 and D2, Flares trigger shootable switches and open unlocked doors on impact!

---

## 6. Verification (`selftest-d2`)

- Expand `verify_d2_gameplay()` (`selftest-d2`) in `engine/core/app.c` (runs when `D64_GAME_FLAG_D2`) verifying:
  - Phoenix wall bounce (`bounces_left` decrements and velocity reflects), Helix 5-bolt fan spawn, Flash missile robot blinding, Afterburner speed boost & charge drain, Guide-Bot friendliness & pathfinding, Thief-Bot item steal & drop on death, Forcefield energy-bolt bounce & switch disable, D2 Spreadfire (`W12` dmg=9), Fusion `2.0×` charge cap, enemy Smart child `W29` damage, linear splash falloff + LOS, D2 Quad Laser `0.75×` scaling,
  - **D2 Trigger & Switch Integrity**: verify `lvl->hdr->ntriggers > 0`, shooting a `WALL_OVERLAY` solid-wall switch fires its trigger & breaks its switch panel, crossing a fly-through portal fires its directional trigger (and does NOT fire on proximity without crossing), `OPEN_WALL`/`CLOSE_WALL` toggle a wall/forcefield cleanly, `UNLOCK_DOOR` unlocks a locked door, `MATCEN` activates its exact linked matcen segment, Omega beam hits a shootable switch, and explosive `ttl == 0` calls `detonate_shot()`!


## Descent 2 Authentic Powerup & Weapon Sprite Parity (`DSPR` v2 62-Slot Extension)

- **Dynamic `DSPR` Bank Size**:
  - Descent 1 & Synth continue cooking `37` sprite slots (`D64_SPR_COUNT = 37`).
  - Descent 2 cooks **`62` sprite slots** (`D64_SPR_D2_COUNT = 62`), appending all 18 authentic D2 powerups (`37..54`) and all 7 authentic D2 weapon projectile vclips (`55..61`) directly from `DESCENT2.HAM` + `GROUPA.PIG` (`2` frames per D2 powerup, `2`–`3` frames per D2 weapon vclip, keeping total `state` pool usage comfortably under `557,056 B`):
    - Powerups (`37..54`): `POW 28` Gauss (`vc 69`), `POW 29` Helix (`vc 70`), `POW 30` Phoenix (`vc 71`), `POW 31` Omega (`vc 72`), `POW 32` Super Laser (`vc 77`), `POW 33` Full Map (`vc 73`), `POW 34` Converter (`vc 74`), `POW 35` Ammo Rack (`vc 75`), `POW 36` **Afterburner** (`vc 76`), `POW 37` Headlight (`vc 83`), `POW 38` Flash x1 (`vc 78`), `POW 39` Flash x4 (`vc 89`), `POW 40` Guided x1 (`vc 79`), `POW 41` Guided x4 (`vc 90`), `POW 42` Smart Mine x4 (`vc 91`), `POW 43` Mercury x1 (`vc 81`), `POW 44` Mercury x4 (`vc 102`), `POW 45` Earthshaker (`vc 82`).
    - Weapon vclips (`55..61`): `D64_SPR_D2_HELIX_BLOB` (`vc 98`, `sprdblb3`), `D64_SPR_D2_PHOENIX_BLOB` (`vc 68`, `phnxblob`), `D64_SPR_D2_OMEGA_BLOB` (`vc 103`, `omegblob`), `D64_SPR_D2_SMART_MINE` (`vc 80`, `spbomb`), `D64_SPR_D2_DIM_BLOB` (`vc 97`, `dimblob`), `D64_SPR_D2_ICE_BLOB` (`vc 67`, `sprdblb2`), `D64_SPR_D2_SM_BLOB` (`vc 92`, `smblob`).
- **Authentic D2 Enemy & Player Projectile Rendering**:
  - `W41` (PEST / ITSC TI Stream) -> `D64_SHOT_LASER` (bright yellow-green bolt), `W43` (PIG Xenon Laser) -> `D64_SHOT_LASER` (bright cyan-blue dual-core bolt).
  - `W51` (Robot Guided Missile) -> `D64_SHOT_HOMING` (Guided/Homing missile POF, NOT Proximity Bomb); `W61` (Boss 4 Missile) -> `D64_SHOT_HOMING` / `D64_SHOT_CONCUSSION` (missile POF).
  - `W33` (Helix) -> `D64_SPR_D2_HELIX_BLOB`; `W34`/`W44`/`W45` (Phoenix / Smelter) -> `D64_SPR_D2_PHOENIX_BLOB`; `W35`/`W60` (Omega) -> `D64_SPR_D2_OMEGA_BLOB`; `W38`/`W53` (Smart Mine) -> `D64_SPR_D2_SMART_MINE`; `W42` (ITD / TRN Racer) -> `D64_SPR_D2_DIM_BLOB`; `W46` (ICE Spindle) -> `D64_SPR_D2_ICE_BLOB`; `W47`/`W48`/`W49`/`W56` (BPER / Sidearm Phase Energy) -> `D64_SPR_D2_SM_BLOB`.
  - Gracefully fall back to the D1 slot whenever `sb->hdr->count <= slot` (so D1 and Synth packs remain 100% compatible).


## Destructible Wall Lights (`D64_PANEL_FLAG_LIGHT` & Room Dimming)

- **Cooking Both Overlay (`tmap2`) and Base (`tmap1`) Destructible Lights**:
  - In `d64_formats.{h,c}`, retain `uint8_t tmap_lit[D64_MAX_TMAPS]` (1 when `tmap_info[slot].lighting > 0`).
  - In `cook_pack.c`, check BOTH `tmap2` AND `tmap1` against `find_destructible_dest_tmap()` (covering D2 base-texture lights `tmap 291, 293, 296, 298` with `tmap_destroyed >= 0` in addition to overlay `eclip.dest_bm_num >= 0` lights `tmap 364..382`).
  - Store `D64_PANEL_FLAG_LIGHT (0x01u)` in `d64_panel_t.flags` (reusing `d64_panel_t.pad` with zero struct size change!) whenever the destroyed `tmap2` or `tmap1` has `tmap_lit[slot] != 0`.
- **Runtime Light-Out Dimming**:
  - When a shot or Omega ray destroys a `d64_panel_t` with `D64_PANEL_FLAG_LIGHT` in `check_shot_hit_side()`, in addition to swapping the panel's texture to `dest_mat`, spawning sparks, and playing shatter SFX, darken the host segment (`seg_light_dim[seg]`) AND its immediate open-portal 1-hop neighbor segments (via a per-segment dim level or `seg_light_dim` bitset in `d64_game_state_t`!).
  - In `render.c`, reduce segment vertex brightness proportionally (e.g., `-96` for a darkened light segment and `-48` for dimmed neighbors, clamped so walls never wrap below dark ambient `16`) so shooting out lights in a Descent 2 room genuinely plunges it into darkness (making Flares and the Headlight pop!).
