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

## 5. Verification (`selftest-d2`)

- Add `verify_d2_gameplay()` (`selftest-d2`) in `engine/core/app.c` (runs when `D64_GAME_FLAG_D2`) verifying:
  - Phoenix wall bounce (`bounces_left` decrements and velocity reflects), Helix 5-bolt fan spawn, Flash missile robot blinding, Afterburner speed boost & charge drain, Guide-Bot friendliness & pathfinding, Thief-Bot item steal & drop on death, and Forcefield switch disable!
