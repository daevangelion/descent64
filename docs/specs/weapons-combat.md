# Behavioral Spec: Weapons, Combat, Powerups & Lives

**Scope:** Clean-room behavioral specification for primary and secondary weapons, projectile physics, powerup pickups, player damage, lives, and PvP combat in `descent64` (`include/d64/game.h`, `game/game.c`).

---

## 1. Primary Weapons (`[data]` Verified from `DESCENT.PIG` `Weapon_info[0..14]`)

Players begin every new game with **Laser Level 1** (`primary_mask = 1 << D64_WP_LASER`). Picking up a higher-tier weapon unlocks its bit in `primary_mask` and auto-selects it. Players cycle owned primary weapons with `D-Pad Left / Right`.

| ID | Weapon | `DWPN` Ref | Energy / Ammo | Cooldown (ticks @ 30 Hz) | Pattern | Damage / Bolt | Speed (u/s) | Special Behavior |
|---|---|---|---|---|---|---|---|---|
| `0` | **Laser (L1–L4)** | `wp[0..3]` | `0.5` energy (1 per 2 shots) | `8 / 8 / 6 / 6` | Dual wingtip (`±2.23, -0.91`), or **4 bolts** with Quad (`±3.40, -1.80`) | `10 / 11 / 12 / 13` | `120..135` | Exact twin/quad wingtip mounts; authentic per-tier dual-core colors (L1 Red/Gold, L2 Magenta/Pink, L3 Blue/LightBlue, L4 Green/PaleGreen) |
| `1` | **Vulcan Cannon** | `wp[11]` | `1` vulcan ammo | `2` (`0.05s`) | Center rapidfire + slight spread | `4` | `500` | Authentic `render=NONE` (no bolt POF); fast ballistic stream with `spark01` wall/robot impact sparks |
| `2` | **Spreadfire Cannon** | `wp[20]` (cost `wp[12]`) | `1.5` energy | `6` (`0.20s`) | 3-bolt fan alternating **Horizontal** & **Vertical** each shot at `±1/16` (`F1_0/16`) spread! | `10` | `200` | Authentic `sprdblob` glowing blue-white energy orbs (`D64_SPR_SPREAD_BLOB`), `spark03` blue impact sparks |
| `3` | **Plasma Cannon** | `wp[13]` | `1.0` energy | `5` (`0.15s`) | Dual wingtip animated green plasma | `11` | `150` | Authentic animated `plasblob` (`D64_SPR_PLASMA_BLOB`) fireballs, `spark04` green impact sparks |
| `4` | **Fusion Cannon** | `wp[14]` | `2..6` energy | `30` (`1.00s`) | **Hold `Z` to charge**, release to fire **2 dual wingtip bolts** (`gun 0` & `gun 1`, converging)! | `60..180` (`1×..3×` charge) | `150` | **`persistent = 1`: pierces straight through robots** (damaging each robot once, dying only on wall/door/TTL); dual-core purple/magenta POF (`POF[66]`+`POF[67]`); purple HUD border while charging; overload `> 2.0s` deals self-damage; `exp22` purple impact blast |
| — | **Flare** | `wp[9]` | `1` energy | `10` | Single glowing flare (`L + B`) | `1` | `120` | Textured `POF[63]` + pulsing translucent light halo (`D64_SPR_MUZZLE`); sticks to walls for `5.0s` (`150` ticks) |

---

## 2. Secondary Weapons (`[data]` Verified from `DESCENT.PIG` `Weapon_info[8,15..19]`)

Players begin every new game with **7..3 Concussion Missiles** (`2 + 5 - diff`: 7 Trainee .. 3 Insane). Fire with `R`; cycle with `D-Pad Up / Down`. Concussion & Homing alternate left/right under-wing missile pods (`±2.23 R, -1.40 U, +2.80 F`, converging on crosshair); Smart & Mega launch from center (`0, 0, +4.0 F`).

| ID | Weapon | `DWPN` Ref | Cooldown | Direct Damage | Speed (u/s) | TTL | Splash Radius | Special Behavior |
|---|---|---|---|---|---|---|---|---|
| `0` | **Concussion Missile** | `wp[8]` | `15` (`0.50s`) | `30` | `90` | `300` | `30` | Textured `POF[62]` + rear thruster glow; `exp06` fireball |
| `1` | **Homing Missile** | `wp[15]` | `15` (`0.50s`) | `40` | `90` | `600` | `20` | Distinct textured `POF[68]` + rear thruster glow; actively homes toward nearest target within `180` u |
| `2` | **Proximity Bomb** | `wp[16]` | `15` | `30` | `0` (inherits reverse drift & bounces) | `1050` | `40` | Animated 4-frame `pbomb` (`D64_SPR_PROX_BOMB`) floating mine; **2.0s (`60` tick) arming delay**; **destroyable by weapon fire**; detonates when enemy (or owner once armed) enters `14` u |
| `3` | **Smart Missile** | `wp[17]` + `wp[19]` | `15` | `25` | `85` | `90` | `20` | Distinct textured `POF[69]` + rear thruster glow; on impact spawns **6 homing animated `plasblob` Smart Plasma children (`wp[19]`, `dmg=35`, `spd=90`)** targeting nearby enemies! |
| `4` | **Mega Missile** | `wp[18]` | `15` | `199` | `85` | `300` | `80` | Textured `POF[70]` + bright rear thruster glow; homing warhead + massive `30 u` `exp06` nuke fireball + camera shake |

### Homing Steering Rule
- Each tick, a player-owned Homing or Smart missile searches active robots/reactors within `160` world units and blends its velocity vector `vel = (vel * 3 + desired_vel) >> 2` (fixed-point exponential turn toward target).

### Splash Damage Rule
- When a projectile with `splash > 0` impacts a wall, robot, reactor, or boss, all active robots/reactors/bosses within `splash` world units receive `max_dmg / 2 + 1` splash damage.

---

## 3. Powerup & Collectible Table (`[data]` Verified from `DESCENT.PIG`)

Collection radius is `11` world units around the player ship. Every collection emits `D64_SFX_POWERUP`, awards `+250` score (except Hostages: `+1000`), and displays a 2.5-second HUD notification.

| Powerup ID | Item | `DSPR` Slot | Effect | Cap / Notes |
|---|---|---|---|---|
| `0` | Extra Life | `0` (`life01`) | `lives += 1` | Max `9` lives |
| `1` | Energy | `1` (`pwr01`) | `energy += 25` | Max `200` |
| `2` | Shield Boost | `2` (`pwr02`) | `shields += 25` | Max `200` |
| `3` | Laser Upgrade | `3` (`laser`) | `laser_level += 1` | Max `4` |
| `4` | **Blue Key** | `4` (`key01`) | `keys \|= D64_KEY_BLUE` | Shared across all players in Co-op |
| `5` | **Gold Key** | `5` (`key03`) | `keys \|= D64_KEY_GOLD` | Shared across all players in Co-op |
| `6` | **Red Key** | `6` (`key02`) | `keys \|= D64_KEY_RED` | Shared across all players in Co-op |
| `10` / `11` | Concussion (`×1` / `×4`) | `7` / `8` | `sec_ammo[CONCUSSION] += 1 / 4` | Max `20` |
| `12` | Quad Lasers | `9` (`quad`) | `quad_lasers = 1` | Persists across campaign levels |
| `13` | Vulcan Cannon | `10` (`vulcan`) | Unlock Vulcan + `vulcan_ammo += 100` | Max `999`; auto-selects |
| `14` | Spreadfire Cannon | `11` (`spread`) | Unlock Spreadfire | Auto-selects |
| `15` | Plasma Cannon | `12` (`plasma`) | Unlock Plasma | Auto-selects |
| `16` | Fusion Cannon | `13` (`fusion`) | Unlock Fusion | Auto-selects |
| `17` | Proximity (`×4`) | `14` (`pbombs`) | `sec_ammo[PROX] += 4` | Max `20` |
| `18` / `19` | Homing (`×1` / `×4`) | `15` / `16` | `sec_ammo[HOMING] += 1 / 4` | Max `20`; auto-selects |
| `20` | Smart Missile | `17` (`smissile`) | `sec_ammo[SMART] += 1` | Max `10`; auto-selects |
| `21` | Mega Missile | `18` (`mmissile`) | `sec_ammo[MEGA] += 1` | Max `10`; auto-selects |
| `22` | Vulcan Ammo | `19` (`vammo`) | `vulcan_ammo += 50` | Max `999` |
| `23` | Cloaking Device | `20` (`cloak`) | `cloak_ticks = 900` (30 s) | Robots & reactors cannot acquire cloaked ship |
| `25` | Invulnerability | `21` (`invuln`) | `invuln_ticks = 600` (20 s) | Blocks all shield damage; gold HUD border |
| `OBJ_HOSTAGE` | Hostage | `22` (`hostage`) | `hostages_rescued += 1`, `score += 1000` | Tracked on HUD & End-of-Level Tally |

### Converging Wingtip Aiming & Perspective-Correct Projectile Rendering (`[spec]`)
- **Crosshair convergence (angled wingtip fire)**: Wingtip primary weapons (Dual/Quad Lasers & Plasma) MUST NOT fire parallel to `orient.f` from behind the camera near plane!
  - Spawn inner wingtip bolts at `±2.23 R, -0.91 U, +2.60 F` (cleanly ahead of `view.near = 2.0` so frame 0 renders without near-plane distortion!) and outer Quad Laser mounts at `±3.40 R, -1.80 U, +2.80 F`.
  - Compute aim convergence target `aim_pt = ship.pos + ship.orient.f * 160` (160 world units straight down the crosshair) and fire each wingtip bolt along `dir = d64_vec3_norm(aim_pt - muzzle)` so left and right bolts visibly angle inward toward the center reticle!
- **Perspective-correct 3D orientation (`mat3_mul_cam` & authentic FOV)**:
  - For every 3D entity (robots, reactors, ships, debris, lasers, missiles), camera-space orientation MUST be `R_cam * R_obj^T`:
    - `out.r = { dot(cam.r, obj.r), dot(cam.r, obj.u), dot(cam.r, obj.f) }`
    - `out.u = { dot(cam.u, obj.r), dot(cam.u, obj.u), dot(cam.u, obj.f) }`
    - `out.f = { dot(cam.f, obj.r), dot(cam.f, obj.u), dot(cam.f, obj.f) }`
    (so when `obj == cam`, `out == Identity`, and every laser bolt foreshortens straight down its flight path from ANY camera angle!).
  - Render gameplay with authentic Descent 1 `Render_zoom = 0x9000` FOV (`view.focal_x = 213 * D64_FIX_ONE`, `view.focal_y = 213 * D64_FIX_ONE` on 320×240 -> `73.7° H × 58.7° V`, matching `portal.c` projection!) so robots, doors, and tunnels appear at exact Descent 1 screen scale (not 90° wide-angle shrunk!).
  - Use authentic per-weapon shapes, colors, and translucent glow (`D64_GPU_TRANSLUCENT = 8`, implemented on N64 RDP via `RDPQ_BLENDER_MULTIPLY_CONST` with `fog_color = RGBA32(0, 0, 0, 148)` + `rdpq_mode_zbuf(true, false)` + `ZMODE_XLU` — NEVER `RDPQ_BLENDER_ADDITIVE`, which wraps RGB on real N64 RDP hardware! — and 50/50 alpha blend on host software GPU):
    - **Dual-Core Lasers (`D64_SHOT_LASER`, `wp_id = 0..3, 10, 24, 25`)**: Draw opaque inner core `D64_MESH_LASER_INNER` (`POF[49]`) first, then translucent outer sheath `D64_MESH_LASER` (`POF[46]`, `D64_GPU_TRANSLUCENT`) in exact Descent 1 colors:
      - L1 (`wp_id=0, 24`): outer Red `0xf801`, inner Gold `0xfde1`
      - L2 (`wp_id=1`): outer Magenta `0xd01f`, inner Pink `0xfc3f`
      - L3 (`wp_id=2, 10`): outer Blue `0x843f`, inner Light-Blue `0xb5bf`
      - L4 (`wp_id=3, 25`): outer Green `0x0721`, inner Pale-Green `0xc7b9`
    - **Dual-Core Fusion (`D64_SHOT_FUSION`, `wp_id = 14`)**: Draw opaque inner core `D64_MESH_FUSION_INNER` (`POF[67]`, `0xf03f`) first, then translucent outer sheath `D64_MESH_FUSION` (`POF[66]`, `0xb019`, `D64_GPU_TRANSLUCENT`).
    - **Vulcan (`D64_SHOT_VULCAN`, `wp_id = 11`)**: Authentic `render=NONE` (draw no bolt mesh; feedback comes from rapid muzzle flash & `spark01` wall/robot impact sparks).
    - **Spreadfire (`D64_SHOT_SPREAD`, `wp_id = 20, 23`)**: Translucent glowing billboard `D64_SPR_SPREAD_BLOB` (`sprdblob`, radius `~1.5 u`).
    - **Plasma (`D64_SHOT_PLASMA`, `wp_id = 13, 26`) & Smart Homing Children (`D64_SHOT_SMART_PLASMA`, `wp_id = 19, 29`)**: Animated 4-frame translucent glowing billboard `D64_SPR_PLASMA_BLOB` (`plasblob`, radius `~2.0 u` / `~2.2 u`).
    - **Proximity Bomb (`D64_SHOT_PROX`, `wp_id = 16`)**: Animated 4-frame opaque cutout billboard `D64_SPR_PROX_BOMB` (`pbomb`, radius `~3.0 u`).
    - **Missiles**: Render textured POFs with neutral `0xffffu` tint (no flat over-tint) plus a pulsing translucent `D64_SPR_MUZZLE` thruster glow behind the missile tail (`pos - fwd * 1.8 u`):
      - Concussion (`wp_id=8, 22`): `D64_MESH_MISSILE` (`POF[62]`)
      - Homing (`wp_id=15, 21`): `D64_MESH_HOMING` (`POF[68]`)
      - Smart (`wp_id=17`): `D64_MESH_SMART` (`POF[69]`)
      - Mega (`wp_id=18, 28`): `D64_MESH_MISSILE_HVY` (`POF[70]`)
    - **Flare (`D64_SHOT_FLARE`, `wp_id = 9`)**: Textured `D64_MESH_FLARE` (`POF[63]`, `0xffffu`) plus pulsing translucent `D64_SPR_MUZZLE` light halo (`radius ~3.5 u`).
    - **Robot Energy Blobs (`D64_SHOT_ROBOT`)**:
      - `wp_id == 4`: animated translucent `D64_SPR_BLOB_01` (`blob01`, radius `~1.8 u`)
      - `wp_id == 5` (Class 1 Drone) or `27` (Spider): animated translucent `D64_SPR_BLOB_02` (`blob02`, radius `~1.8 u`)
      - `wp_id == 6` (Mine Reactor): animated translucent `D64_SPR_BLOB_03` (`blob03`, radius `~2.2 u`)
      - `robot_shot_kind()` maps `wp_id=10,24,25` -> `D64_SHOT_LASER`, `wp_id=23` -> `D64_SHOT_SPREAD`, `wp_id=26` -> `D64_SHOT_PLASMA`, `wp_id=28` -> `D64_SHOT_MEGA`, `wp_id=29` -> `D64_SHOT_SMART_PLASMA` and preserves exact `wp_id` on every `d64_shot_t`!
    - **Segment Visibility Culling**: Only submit shots whose `sh->seg < lvl->hdr->nsegs && s_seg_vis_flags[sh->seg]`.

### Visual Explosions, Per-Weapon Sparks, Muzzle Flashes & 3D Debris (`d64_fx_t`, `d64_debris_t`, `[spec]`)
- **Expanded `D64_MAX_FX = 32`**: `d64_fx_t` carries `uint8_t spr_slot` (`D64_SPR_*`) and `uint8_t flags` (`bit 0 = D64_FX_TRANSLUCENT`).
- **Per-weapon wall & robot impact FX** (spawned on EVERY projectile hit, including non-splash weapons!):
  - L1 (`wp=0,24`) / Vulcan (`wp=11`): `D64_SPR_SPARK_1` (`ttl=8, size=3`, translucent)
  - L2 (`wp=1`): `D64_SPR_SPARK_2` (`ttl=8, size=3`, translucent)
  - L3 (`wp=2,10`) / Spreadfire (`wp=20,23`): `D64_SPR_SPARK_3` (`ttl=8, size=3`, translucent)
  - L4 (`wp=3,25`) / Plasma (`wp=13,26`) / Smart Plasma (`wp=19,29`): `D64_SPR_SPARK_4` (`ttl=8, size=4`, translucent)
  - Fusion (`wp=14`): `D64_SPR_FUSION_HIT` (`ttl=12, size=6`, translucent)
  - Robot Blobs (`wp=4,5,6,27`): `D64_SPR_SPARK_1` (`ttl=8, size=3`, translucent)
  - Concussion / Homing / Prox / Smart (`splash > 0`): `D64_SPR_EXP_BIG` (`ttl=14, size=10..14`)
  - Mega (`wp=18,28`): `D64_SPR_EXP_BIG` (`ttl=20, size=30` — rendered up to `36 u` radius using `draw_large_billboard` when `rad > 18`!)
  - Robot / Reactor / Boss death: `D64_SPR_EXPLOSION` (`exp18`, `ttl=14, size=16..18`)
- **Muzzle Flashes**: Robots and Reactors (and remote players in 2P) spawn a brief `D64_SPR_MUZZLE` flash (`ttl=4, size=3`, translucent) at the gun barrel when firing.
- **Fusion Charge Cockpit Tint**: When `players[player_idx].fusion_charge > 0`, draw a pulsing purple/magenta top & bottom HUD border strip (intensifying as charge approaches overload `>= 60` ticks).
- **3D exploding robot debris (`d64_debris_t[D64_MAX_DEBRIS]`, `D64_MAX_DEBRIS = 32`)**:
  - Static pooled array inside `d64_game_state_t` (zero malloc): `{ d64_vec3 pos, vel, rotvel; d64_mat3 orient; uint16_t seg; uint8_t mesh_id; uint8_t submodel; uint8_t active; uint8_t ttl; uint8_t max_ttl; uint8_t pad; }`.
  - When any robot, Reactor, or Boss is destroyed, spawn up to `min(n_submodels, 6)` tumbling 3D debris chunks from its cooked POF submodels (`submodel = 0..n_submodels-1`; for single-submodel models like Reactor or Class 2 Drone `nsub==1`, spawn `3` staggered chunks from `submodel = 0` with small positional offsets!).
  - Initial velocity = `parent_vel + random_unit_dir * (12..38 u/s)`; initial `rotvel` = fast deterministic 3-axis tumble (`±300..±900` angle units/tick); lifetime = `45..75` ticks (`1.5–2.5 s` @ 30 Hz).
  - Each tick: integrate `pos += vel / 30`, rotate `orient` by `rotvel`, bounce off mine walls/doors (`collide_sphere_segment(..., radius = 2 u, restitution = 12)`), update `seg`, and emit trailing small explosion puffs (`spawn_fx(..., ttl=8, size=5)`) every `~6` ticks while alive!
  - Render each active debris chunk in visible segments with `draw_entity_mesh_submodel(mb, d->mesh_id, d->submodel, cam, d->pos, &d->orient, 0xffffu)`!

### Robot Archetypes & Powerup Drop Physics (`[data]` via `DROB`, `[spec]`)
- Each robot spawns with HP, score, collision radius, `attack_type` (melee robots rush within `12` u and deal contact claw damage instead of firing lasers), `cloak_type` (cloaked robots flicker semi-transparently / only fully materialize briefly after firing), `boss_flag`, and `contains_*` drop parameters from `DROB`.
- **Pickup velocity & wall bounce (`d64_item_t.vel`)**:
  - When a robot/boss with `contains_type == 7` (powerup) and `contains_prob > 0` dies (or a player drops powerups on death), spawn the powerup with outward velocity: `it->vel = parent_vel + random_dir * (12..32 u/s)` (deterministic PRNG; map-placed static items start with `vel = {0, 0, 0}`).
  - Each 30 Hz tick, for every active item with non-zero velocity:
    - Integrate `pos += vel / 30`, bounce off mine walls & closed doors via `collide_sphere_segment(lvl, it->seg, prev, &it->pos, &it->vel, D64_I2F(3), 12, NULL, NULL)`, and update `it->seg = track_segment(...)`.
    - Apply gentle linear drag (`vel -= vel >> 5` per 30 Hz tick, matching D1 `drag = 512/65536`) and zero out tiny residual speed (`|vx|,|vy|,|vz| < 4096`).

---

## 4. Damage, Lives, Respawn & PvP

- **Player shield hit**: ignored if `!alive` or `invuln_ticks > 0`. Otherwise decrements `shields`, sets `flash_ticks = 8` (red border), increments `hits_taken`, and emits `D64_SFX_DMG`.
- **Ship destruction (`shields <= 0`)**:
  - Emits `D64_SFX_EXPLODE`, marks `alive = 0`, increments `deaths`, sets `respawn_ticks = D64_RESPAWN_TICKS`.
  - **Solo Campaign**: if `lives > 1`, decrements `lives` and redeploys at spawn with `100` shields, `100` energy, and `60` ticks spawn invulnerability (preserving level door/key progress). If `lives <= 1`, sets `game_over = 1`.
  - **Co-op / Anarchy / Team Anarchy**: respawns automatically after `respawn_ticks`; Anarchy spreads spawns across distinct mine segments.
- **PvP Hits**: enabled in `D64_MODE_ANARCHY`, `D64_MODE_TEAM_ANARCHY` (opposing team only), or Co-op when `D64_MATCH_FRIENDLY_FIRE` is set. Killing another player awards `+1` kill, `+1000` score, increments `pvp_frags` (and `team_score[team]` in Team Anarchy), and ends the match when `kills >= match.frag_limit`.


## Dynamic Flare Point Lighting

- **Lifetime**: Flares live for `150` ticks (`5.0 s` at `30 Hz`, matching Descent 1/2 `Weapon_info[9].lifetime`), sticking to walls/doors on impact (`stuck = 1`, zero velocity).
- **Active Flare Gathering**: Before submitting visible mine geometry, collect up to `8` active flares (`sh->active && sh->kind == D64_SHOT_FLARE`) with integer world position `(fx, fy, fz)` and intensity `intens` (`0..256`):
  - Full brightness is `256` with warm deterministic per-flare flicker (`224 + ((tick * 17 + slot * 53) & 31)`).
  - During the final `30` ticks (`1.0 s`), smoothly fade intensity linearly (`intens = (intens * ttl) / 30`).
- **Per-Vertex Mine Illumination**:
  - For each visible segment whose bounding sphere overlaps any active flare's influence sphere (`dist(seg_center, flare) <= seg_radius + 72`), render its batches via a per-vertex dynamic lighting pass instead of static vertex colors.
  - For each vertex `v` in a lit part, compute distance `d` (fast L2/octagonal approximation `max + (mid + min)/2`) to each flare within `72` world units; accumulate warm orange-yellow additive falloff `w = ((72 - d) * intens) >> 8` (quadratic or steep linear curve):
    - `R += min(255, (w * 150) >> 6)`
    - `G += min(255, (w * 115) >> 6)`
    - `B += min(255, (w * 58) >> 6)`
    clamping each RGB channel independently to `[0, 255]`.
  - Apply the same warm brightness boost to doors and robots whose centers lie within `72` world units of an active flare (modulating/brightening their lighting or tint toward warm white-amber).
- **Flare Visual**: Keep the 3D flare polymodel (`D64_MESH_FLARE`) plus a flickering warm translucent halo billboard scaled by `intens` so stuck flares clearly glow against dark walls.


## Dynamic Colored Weapon & Explosion Point Lighting

- **Generalized 8-Light Pool (`d64_dyn_light_t`)**:
  - Generalize the per-frame dynamic point-light pool in `engine/render/render.c` from flares-only to up to `8` colored dynamic lights (`int16_t x, y, z; uint8_t r, g, b, radius;`), gathered in priority order:
    1. **Active Flares** (`D64_SHOT_FLARE`): warm flickering amber-gold (`r=255, g=200, b=100`, `radius=72`, 30-tick linear fade).
    2. **Active Explosions** (`gs->fx[]` with `size >= 10u`): bright orange-white blast flash (`r=255, g=176, b=84`, `radius=84`, intensity scaled linearly by `ttl / max_ttl`).
    3. **Glowing Player & Enemy Projectiles** (`gs->shots[]`, excluding `D64_SHOT_VULCAN` / `D64_SHOT_PROX` / `D64_SHOT_SMART_MINE` and prioritizing shots closest to the camera):
       - Lasers (`D64_SHOT_LASER`): L1/W24 warm red-orange `(255, 96, 48)`, L2 magenta `(240, 80, 220)`, L3/W43 cyan-blue `(80, 175, 255)`, L4/W41 vivid green `(80, 240, 110)`, L5 bright green-cyan `(80, 255, 200)`, L6 electric cyan `(120, 240, 255)`, `radius=44`.
       - Plasma / Smart Plasma: bright lime-green `(96, 255, 110)`, `radius=52`.
       - Fusion: intense violet `(210, 85, 255)`, `radius=56`.
       - Spreadfire / Helix: cyan-teal `(85, 225, 255)`, `radius=44`.
       - Phoenix: fiery orange `(255, 135, 48)`, `radius=52`.
       - Missiles (Concussion/Homing/Smart/Mega/Flash/Guided/Mercury/Earthshaker/Shaker-Sub): warm rocket glow `(255, 170, 72)`, `radius=48`.
       - Robot energy blobs: warm amber/red `(255, 120, 72)` or blue-purple `(160, 110, 255)` for Phase/Omega (`W47/48/49/56/60`), `radius=40`.
  - Apply the same per-vertex distance falloff (`d < radius`, `w = (radius - d) / radius`) to visible segment walls, nearby doors, and nearby robots, keeping static geometry on the zero-overhead unlit fast path when no dynamic light overlaps the segment sphere.
