# Behavioral Spec: 1:1 Robot AI, Portal LOS, Pathfinding, Reactor & Level 7 Boss

**Scope:** Clean-room `[data]`-verified 1:1 behavioral specification for Descent 1 robot AI, portal line-of-sight, awareness propagation, segment-graph pathfinding, per-robot weapons (`Weapon_info[30]`), Reactor combat, and Level 7 Superhulk Boss (`game/game.c`, `tools/cook/cook_pack.c`).

---

## 1. Cooked `DROB` v2 & `DWPN` Tables (`[data]` from `DESCENT.PIG`)

### 1.1 `DROB` v2 (`D64_FID_ROBOTS = 0x08`, 24 entries × 64 bytes = 1,536 B)
Cooked directly from `DESCENT.PIG` `Robot_info[0..23]` (`0x962c`, stride `486 B`):
- `uint16_t hp` (`strength >> 16`)
- `uint16_t score` (`score_value`)
- `uint8_t mesh_id` (`0..23`), `uint8_t radius` (`POF rad >> 16`, `3..24`), `uint8_t weapon_type` (`0..29`), `uint8_t n_guns` (`1..8`)
- `uint8_t cloak_type` (`0..2`), `uint8_t attack_type` (`0`=ranged, `1`=melee), `uint8_t boss_flag` (`0..2`), `uint8_t mass` (`1..255`)
- `uint8_t contains_type`, `uint8_t contains_id`, `uint8_t contains_count`, `uint8_t contains_prob` (`0..16`)
- **5-difficulty arrays** (`d = 0..4` for Trainee..Insane):
  - `int16_t fov_q14[5]` (`fov[d] >> 2`, dot-product threshold: `-16384` = 360°, `0` = 180°, `-11632` = ~270°)
  - `uint16_t fire_wait_ticks[5]` (`(firing_wait[d] * 30) >> 16`, ticks between bursts)
  - `uint8_t max_speed[5]` (`max_speed[d] >> 16`, u/s)
  - `uint8_t circle_dist[5]` (`circle_dist[d] >> 16`, preferred standoff distance in u)
  - `uint8_t rapidfire[5]` (`rapidfire_count[d]`, shots per burst, `1..8`)
  - `uint8_t evade[5]` (`evade_speed[d]`, lateral dodge aggressiveness `0..4`)
- `int16_t gun_pts[2][3]` (first 2 gun mount offsets in Q13.3 = `q16 >> 13` so shots fire from actual left/right barrels!)

### 1.2 `DWPN` (`D64_FID_WEAPONS = 0x09`, 30 entries × 32 bytes = 960 B)
Cooked directly from `DESCENT.PIG` `Weapon_info[0..29]` (`0xe1e8`, stride `115 B`):
- `uint8_t render_type`, `uint8_t model_id`, `uint8_t homing`, `uint8_t fire_count`
- `uint8_t ammo_usage`, `uint8_t splash_radius` (`damage_radius >> 16`), `uint8_t energy_q4` (`(energy_usage * 16) >> 16`), `uint8_t pad`
- `uint16_t fire_wait_ticks` (`(fire_wait * 30) >> 16`, min 2)
- `uint16_t lifetime_ticks` (`(lifetime * 30) >> 16`)
- `uint16_t damage[5]` (`strength[d] >> 16`)
- `uint16_t speed[5]` (`speed[d] >> 16`, u/s)

---

## 2. Portal Line-of-Sight & Awareness Propagation (`[spec]`)

**CRITICAL 1:1 RULE**: Robots MUST NOT spot or shoot players through solid mine walls or closed doors!

### 2.1 Segment-Ray Line-of-Sight (`d64_los_clear(lvl, gs, seg_a, pos_a, seg_b, pos_b)`)
- Walks segment-to-segment along the ray from `pos_a` to `pos_b` (up to `12` segment hops):
  1. If `cur_seg == seg_b`: check no solid collision triangle in `cur_seg` strictly intersects the segment `[pos_a, pos_b]`; return `1` (clear LOS!).
  2. Otherwise find the open (non-blocking) portal in `cur_seg` whose plane the ray crosses going outward (`dot(plane_n, ray_dir) < 0` and crossing point lies within portal bounds).
  3. If the portal is blocked by a closed door (`door_blocks()`), return `0` (occluded!).
  4. Advance `cur_seg = pt->neighbor_seg` and repeat.
- Fast early-reject if `dist_sq > 240 * 240`.

### 2.2 Robot Awareness Levels (`r->awareness`: `0=NONE`, `1=NEARBY_NOISE`, `2=SEEN_PLAYER`, `3=SHOT`)
- Robots start at `awareness = 0` (`AI_STILL` / idle guard).
- A robot becomes aware when ANY of the following occurs:
  1. **Visual sight**: player is uncloaked, within `180` u, `dot(r->fwd, dir_to_player) >= def->fov_q14[diff]` (in FOV cone!), AND `d64_los_clear(...) == 1` -> `awareness = 2`, `last_seen_seg = player.seg`, `last_seen_pos = player.pos`.
  2. **Gunfire / explosion noise**: player fires weapon or explodes something within `90` u AND within `3` open-portal hops -> `awareness = max(awareness, 1)`, `last_seen_seg = player.seg`.
  3. **Hit by player shot**: immediately sets `awareness = 3`, `last_seen_seg = attacker.seg`, `last_seen_pos = attacker.pos`, AND alerts fellow robots within `2` open-portal hops (`awareness = max(awareness, 2)`)!
- Awareness decays gradually after `10` seconds (`300` ticks) with no LOS so robots don't chase forever across the whole mine.

---

## 3. Robot AI State Machine & Segment-Graph Pathfinding (`[spec]`)

Each active robot maintains `ai_state` (`STILL`, `PURSUE`, `COMBAT`, `EVADE`, `MELEE`), `burst_left`, `burst_cd`, `path_seg` (next waypoint segment toward `last_seen_seg`), and `vel` (Q16.16 with real inertia + wall collision!):

1. **`AI_STILL`** (`awareness == 0`):
   - Hovers in place; checks visual sight every 4 ticks (staggered by `(tick + i) & 3` to stay ultra-fast on N64!).
2. **`AI_COMBAT`** (clear LOS to target player):
   - Smoothly turns `r->fwd` toward `dir_to_player` (bounded by turn rate).
   - **Standoff & Strafe (`attack_type == 0`)**:
     - If `dist > circle_dist + 8`: thrust forward along `dir` up to `def->max_speed[diff]`.
     - If `dist < circle_dist - 6`: back off gently.
     - **Evade / Strafe**: when `def->evade[diff] > 0` or a player shot is approaching within `45` u, apply lateral strafe velocity (`evade_dir` flips every ~45 ticks or on wall bump) proportional to `def->evade[diff]`!
   - **Melee Rush (`attack_type == 1`, Medium/Cloaked Lifters)**:
     - Charge straight at `def->max_speed[diff]` with lateral weave; deal contact claw damage (`10 + diff*2`) + knockback on collision!
   - **Rapidfire Bursts & Per-Robot Weapons**:
     - When `fire_cd == 0` and aimed within `~30°` of player: start a burst of `burst_left = def->rapidfire[diff]` shots spaced `5` ticks apart (`2` ticks for Vulcan Driller `wp=11`!).
     - Each shot spawns from alternating left/right `gun_pts` using the robot's REAL `def->weapon_type` stats from `DWPN` (damage, speed, homing flag, splash radius, projectile mesh)!
     - Reload `fire_cd = def->fire_wait_ticks[diff]` once the burst completes.
3. **`AI_PURSUE`** (`awareness > 0`, no direct LOS):
   - Runs a tiny bounded **BFS over open portals** (`max 24 visited segments` from `r->seg` toward `r->last_seen_seg`, staggered every 15 ticks!) to pick `r->path_seg` (the immediate open neighbor segment on the shortest path to the player!).
   - Flies smoothly toward the center of `r->path_seg` (with wall collision!) until regaining LOS or reaching `last_seen_seg`.
4. **Spider Mini-Spawn (`contains_type == 2`)**:
   - When `bot[2]` (Spider) dies, spawns `2` small fast mini-spiders (`hp=15`, `rad=3`) in its segment (into free `robots[]` slots) just like Descent 1!

### 3.1 Full 6-DOF Robot Starting Orientation (`fvec` + `uvec`) & Guard Facing Contract (`[spec]`, `[data]`)
Descent 1 mines twist freely in 6-DOF space (for example, `51` of `64` robots in Level 2 have tilted, sideways, or inverted `.rdl` `uvec` matching their local tunnel floor/ceiling). Reconstructing robot orientation from `fvec` alone with world `+Y` up rolls robots 90°–180° off their intended pose.
- **Cooked spawn record (`include/d64/pack.h`, `tools/cook/cook_pack.c`, `engine/res/load_level.c`)**:
  - Extend `d64_entity_spawn_t` to `32` bytes by storing BOTH `int16_t fwd[3]` (`o->orient[6..8] >> 2`, Q2.14) and `int16_t up[3]` (`o->orient[3..5] >> 2`, Q2.14), defaulting `up = { 0, 16384, 0 }` for synthetic entities and items. Endian-swap `up[0..2]` on host in `load_level.c`.
- **Runtime robot orientation (`include/d64/game.h`, `engine/core/fixed.{h,c}`, `game/game.c`, `engine/render/render.c`)**:
  - Store `d64_vec3 up` alongside `d64_vec3 fwd` on `d64_robot_t`, initialized from `e->up << 2` (or `(0, D64_FIX_ONE, 0)` if zero).
  - Add `d64_mat3_from_fwd_up(d64_mat3 *m, d64_vec3 fwd, d64_vec3 up)` in `engine/core/fixed.{h,c}`: sets `m->f = d64_vec3_norm(fwd)`, uses `d64_vec3_norm(up)` as `m->u` when non-zero (else world `+Y`/`+Z` fallback), and calls `d64_mat3_orthonormalize(m)` (which handles near-collinearity cleanly).
  - Render robots in `engine/render/render.c`, compute robot gun-point world offsets in `fire_robot_weapon()`, and orient exploding debris in `spawn_robot_debris()` via `d64_mat3_from_fwd_up(&rm, r->fwd, r->up)`.
  - Whenever `r->fwd` smoothly turns via `smooth_turn_fwd()`, immediately re-orthogonalize `r->up` (`d64_mat3_from_fwd_up(&rm, r->fwd, r->up); r->up = rm.u;`) so robots keep their 6-DOF roll frame during combat instead of snapping to world `+Y`.
  - When restoring a mid-level save (`d64_game_save_unpack`), restore `r->up` from matching `lvl->robots[i].up` (or `(0, D64_FIX_ONE, 0)`) and orthonormalize against the unpacked `r->fwd` without changing the 16-byte per-robot SRAM save layout.
- **Stationary Guard Orientation Preservation (`game/game.c`)**:
  - In `AI_PURSUE` (`awareness > 0` without direct LOS), if `r->still_guard != 0u` (`AIB_STILL`), do **NOT** rotate `r->fwd` toward `path_seg` (which otherwise turns stationary guards into adjacent walls/corners on distant gunfire noise); hold their authentic `.rdl` guard orientation until they gain clear LOS to the player.
- **Selftest verification (`engine/core/app.c`)**:
  - Add deterministic `verify_keys_and_robot_orient(lvl)` (logged as `selftest-keys-orient: PASS/FAIL ...` and wired into `SELFTEST`) asserting:
    1. Level 1's key item has `id == 5` (Red Key), grants `D64_KEY_RED` (not `D64_KEY_GOLD`), and Level 1's key-locked door requires `D64_KEY_RED`; synthetic pickup test confirms `id == 6` grants `D64_KEY_GOLD`.
    2. Spawned Level 1 robots match their cooked `lvl->robots[i].fwd` and `lvl->robots[i].up` vectors, `d64_mat3_from_fwd_up` preserves a tilted/inverted `up` vector (`dot(rm.u, up) > 0.95`), and an `AIB_STILL` guard alerted without LOS holds its starting `fwd` orientation unchanged.

---

## 4. Authentic Mine Reactor (`OBJ_CNTRLCEN`) (`[spec]`)

- Fires from alternating multi-gun barrels (`4` radial offsets around reactor core) using `DWPN[20]` (`dmg=10`, `spd=200`) ONLY when `d64_los_clear()` is true and player is uncloaked within `150` u!
- Fire cooldown scales by difficulty (`45 - diff * 6` ticks).
- **Countdown Sequence**:
  - Destroying the reactor spawns `3` staggered explosions, shakes the camera (`gs->shake_ticks`), unlocks all `D64_DOOR_FLAG_REACTOR` doors, plays `D64_SFX_EXPLODE` + `D64_SFX_ALARM`, and runs countdown `(45 - 4*diff)` seconds.
  - Every `20` ticks during countdown, triggers subtle camera rumble + random nearby sparks/explosions; during the final `10` seconds plays the real voiced Descent 1 countdown cues (`count10..count01` if packed, or alarm pulse).

---

## 5. Authentic Level 7 Superhulk Boss (`boss_flag == 1`) (`[spec]`)

- **Stats from `DROB[17]`**: `hp = 2000` (scaled cleanly by difficulty: `1200/1500/2000/2400/2800`), `radius = 24`, `weapon = wp[17]` (Smart Missile / homing plasma volleys in `rf=3` bursts every `2.0s` when LOS is clear!).
- **Cloaking Cycle**: alternates between visible (`6` s) and cloaked (`4` s) during combat; taking damage immediately decloaks for `2` s and triggers a hit flash!
- **Arena Teleportation on Hit**: whenever the Boss takes a burst of damage (`boss_hit_accum >= 120` HP and `teleport_cd == 0`), it emits an explosion flash + alarm roar and **teleports cleanly to another open segment within `2..6` portal hops of its arena** (`teleport_cd = 90` ticks)!
- **Robot Gating**: every `8` seconds (`240` ticks) while engaged in combat (if active helper count `< 4`), the Boss gates in a Level 7 helper drone into an adjacent segment with an explosion flash!
- **Boss Death**: spawns a multi-stage explosion chain and immediately triggers mine self-destruct + unlocks the Level 7 exit door!


## Articulated Submodel Joint Animations

- **Five-State Joint Pose Machine**:
  - Each robot archetype carries cooked joint target poses `(submodel, p, b, h)` for the five animation states: `AS_REST (0)`, `AS_ALERT (1)`, `AS_FIRE (2)`, `AS_RECOIL (3)`, and `AS_FLINCH (4)`.
  - Each robot instance tracks `anim_state`, `anim_prev`, `anim_t` (`0..255` interpolation fraction), and `anim_hold` (ticks before returning to rest/alert).
  - **Transitions**:
    - Idle / unaware (`D64_AI_STILL`): target `AS_REST`.
    - Alert / pursuing / evading: target `AS_ALERT`.
    - Taking damage: immediately transition to `AS_FLINCH` (`anim_hold = 6..8` ticks) then return to `AS_ALERT`.
    - Ranged robot firing (`attack_type == 0`): transition to `AS_FIRE` on shot, hold briefly (`4` ticks), transition to `AS_RECOIL` (`6` ticks), then back to `AS_ALERT`.
    - Melee robot attacking / closing (`attack_type == 1`, e.g., Medium Lifter / Loader): continuously cycle `AS_FIRE <-> AS_RECOIL` while active in melee/pursuit within `96` units of the player (fast swing rate, ~24–32 units of `anim_t` per 30 Hz tick, i.e., ~0.25–0.35 s per half-swing!) so its arms visibly raise and slam down.
  - **Interpolation**: Advance `anim_t` toward `255` each tick (`+16` normal, `+28` for `attack_type == 1` melee swing or `AS_FLINCH`/`AS_RECOIL`). When `anim_state` changes mid-blend, snapshot current pose or swap `anim_prev = anim_state`, `anim_t = 0`. Interpolate `(p, b, h)` using shortest signed 16-bit angle difference (`(int16_t)(dst - src)`).
- **Hierarchical Submodel Transform**:
  - Angles `(p, b, h)` are signed 16-bit turns (`65536 = 360°`, `16384 = 90°`).
  - Local submodel rotation basis `(r, u, f)` from `(p, b, h)`:
    - `r = (cb*ch + sp*sb*sh,  sb*cp,  sp*sb*ch - cb*sh)`
    - `u = (sp*cb*sh - sb*ch,  cb*cp,  sb*sh + sp*cb*ch)`
    - `f = (sh*cp,            -sp,     ch*cp)`
  - Starting from root submodel `0` at `(robot.pos, robot.orient)`, resolve every child submodel `sm` from its parent `par = rig.parent[sm]` (parent offset `rig.offset[sm]` in Q13.3 local units):
    - `world_pos[sm] = world_pos[par] + world_mat[par] * offset[sm]`
    - `world_mat[sm] = world_mat[par] * local_rot(p, b, h)`
  - Submit each submodel's parts using `(world_pos[sm], world_mat[sm])`. Static meshes (`rig_idx == 0xFF`) continue using the single-transform fast path.

## Authentic Robot Velocities, Drag & Movement Bands

Robots must follow authentic linear acceleration, drag, distance bands, and speed clamping rather than snapping directly to `max_speed` or summing radial and lateral speeds above `max_speed`:

1. **Per-Tick Linear Drag (`30 Hz` simulation)**:
   - Each tick, apply exponential drag to `r->vel` before integrating position (`step_robot_motion_ex`):
     - Standard robots (`drag ≈ 0.033` at `64 Hz` substeps): retain `238 / 256` (`≈ 0.930`) of velocity per `30 Hz` tick.
     - Light/tiny low-drag robots (`mass == 1` and `max_speed[0] >= 35`, `drag ≈ 0.010`): retain `250 / 256` (`≈ 0.977`) per `30 Hz` tick.
   - `still_guard` robots do not apply self-thrust, while still decaying any knockback velocity cleanly via drag.
2. **Authentic Acceleration Primitives (per `30 Hz` tick, `dt = 1/30 s`)**:
   - **`robot_move_towards(r, dir, diff, max_spd)`**:
     - Compute `dot = dot(norm(r->vel), r->fwd)` (when `|r->vel| > 0`; `1.0` when stopped).
     - If `dot < 3/4` (`49152` in Q16.16): brake and redirect smoothly via `vel = (vel >> 1) + dir * (32 / 30)` units/s (`69905` Q16.16 per tick).
     - Else: accelerate forward via `vel += dir * ((64 * (diff + 5)) / (4 * 30))` units/s (`+2.67 u/s` per tick on Trainee up to `+4.80 u/s` per tick on Insane).
     - Cap speed: `lim = max_spd`, doubled (`lim = max_spd * 2`) ONLY for charging melee (`attack_type == 1`), Thief, or Kamikaze bots. If `|vel| > lim`, damp `vel = (vel * 3) / 4`.
   - **`robot_move_around(r, dir, rm, fast_flag, max_spd, hp_ratio_q8)`**:
     - Choose 4-way perpendicular evasion vector cycling smoothly every ~32 ticks (`((idx ^ ((tick + 3*idx) >> 5)) & 3)`: `+right`, `-right`, `+up`, `-up`).
     - Base impulse is `32 / 30` units/s per tick (`~1.07 u/s`, yielding a gentle `~15 u/s` steady-state circling speed under `238/256` drag).
     - **Normal circling (`fast_flag < 0`, no incoming shot)**: apply ONLY the base `32 / 30` impulse — NEVER multiply by `evade_speed` when no player shot is approaching!
     - **Active laser evasion (`fast_flag > 0`, incoming player shot near AND facing player `dot > fov`)**: scale impulse by `fast_flag + (hp_ratio_q8 / 256.0)` so healthy evasive bots dodge briskly while wounded bots evade less effectively.
     - Add impulse to `r->vel`; if `|vel| > max_spd`, damp `vel = (vel * 3) / 4`.
   - **`robot_move_away(r, dir, rm, attack_type, max_spd)`**:
     - Gently accelerate away via `vel -= dir * (16 / 30)` units/s per tick (`~0.53 u/s`, yielding `~8 u/s` steady-state retreat).
     - If `attack_type == 1`, add a `±(32 / 30)` perpendicular weave along `rm.r` or `rm.u`.
     - If `|vel| > max_spd`, damp `vel = (vel * 3) / 4`.
3. **Combat Distance Bands & Melee Attack/Retreat**:
   - **Active Evasion**: If `!r->is_boss && shot_near && ev_lvl > 0`, call `robot_move_around` with `fast_flag = ev_lvl` (ranged bots return immediately from movement for that tick; melee/Thief bots may keep charging).
   - **Melee (`attack_type == 1`)**:
     - If `r->fire_cd > 0` and `dist < 30`: retreat after striking (`1/4` `robot_move_around(..., -1)`, `3/4` `robot_move_away(..., 1)`).
     - Otherwise: charge toward player via `robot_move_towards` (with `2 * max_spd` cap).
   - **Ranged (`attack_type == 0`, non-boss)**:
     - `dist < circle_dist`: `robot_move_away(..., 0)`.
     - `dist < circle_dist * 2`: `robot_move_around(..., -1)` (gentle circling, NEVER adding radial velocity on top!).
     - `dist >= circle_dist * 2`: `robot_move_towards` (capped at `max_spd`).
   - **Bosses**: Gentle approach via `robot_move_towards` when `dist > 45`, else gentle `robot_move_around(..., -1)` (respecting `max_spd == 0` for immobile Boss 1, or low drift `<= 18`).
   - **Pursuit (`D64_AI_PURSUE`)**: Accelerate smoothly toward BFS segment waypoint via `robot_move_towards` capped at `max_spd`.

## Event-Driven Robot & Wall Animations (No Spurious Looping)

1. **Melee Robot Joint Animation (`game/game.c`)**:
   - Unaware (`ai_state == D64_AI_STILL`): pose stays at `D64_AS_REST`.
   - Aware / pursuing / retreating (`!has_los || dist > 26 || r->fire_cd > 0`): pose returns to and holds `D64_AS_ALERT` (arms raised ready, NOT flapping continuously).
   - Active close-range lunge (`attack_type == 1 && has_los && dist <= 26 && r->fire_cd == 0`): transition to `D64_AS_FIRE` (raising claws to strike). On melee claw impact, transition to `D64_AS_RECOIL` with `anim_hold = 10` ticks before returning to `D64_AS_ALERT` during retreat.
   - Ranged robots (`attack_type == 0`): hold `D64_AS_REST` when unaware, `D64_AS_ALERT` when aware, transition to `D64_AS_FIRE -> D64_AS_RECOIL -> D64_AS_ALERT` only when firing, and `D64_AS_FLINCH -> D64_AS_ALERT` only when damaged.
2. **Wall `ECLIP` Animation Filtering (`tools/cook/cook_pack.c`)**:
   - `find_eclip_for_tmap()` must ONLY match continuously looping ambient effects:
     - Skip any effect with `ef->play_time <= 0`, `ef->num_frames <= 1`, or `(ef->flags & 7u) != 0u` (`EF_CRITICAL | EF_ONE_SHOT | EF_STOPPED`).
     - Skip any effect index `e` that is referenced as another effect's `dest_eclip` (one-shot monitor-destruction spark clips) or `crit_clip` (reactor-critical warning clips), so broken-monitor and post-reactor alert textures never animate continuously on normal walls.

## Translucent Blended Cloaked Robots

Cloaked robots (`r->cloak_type != 0`, including D1 L4 Cloaked Lifter, Cloaked Hulk, Cloaked Driller, D2 cloaked bots, and cloaked Bosses) must NEVER blink opaque/invisible on a 1-of-16 tick cadence. Instead, render them continuously with smooth N64 RDP hardware translucency:

1. **GPU Variable Translucency Alpha (`include/d64/gpu.h`, `plat/n64/gpu/gpu.c`, `plat/host/gpu.c`)**:
   - Add `void d64_gpu_set_xlu_alpha(uint8_t alpha);` controlling the constant alpha (`rdpq_set_fog_color(RGBA32(0, 0, 0, alpha))`) used by `D64_GPU_TRANSLUCENT` (`RDPQ_BLENDER_MULTIPLY_CONST` + `ZMODE_XLU`).
   - Default value at `d64_gpu_init()` and every `frame_begin_common()` is `148u` (preserving existing lasers, explosions, and forcefields).
   - When `d64_gpu_set_xlu_alpha()` changes the alpha mid-frame while `D64_GPU_TRANSLUCENT` is active, immediately emit the updated `rdpq_set_fog_color` without resetting unrelated RDP state.
2. **Cloaked Robot Blending (`engine/render/render.c`, `game/game.c`)**:
   - Remove the `(gs->tick & 15u) != 0u` visibility skip — cloaked robots are rendered every frame.
   - Extend posed mesh rendering (`draw_mesh_posed_ex`) with a `force_flat` parameter (or internal flag) and `extra_flags` (`D64_GPU_TRANSLUCENT`) so articulated cloaked robots can be rendered as translucent flat-shaded silhouettes or translucent textured models.
   - **Fully Cloaked (`r->flash_ticks == 0u`)**:
     - Smooth triangle-wave shimmer alpha pulsing gently between `52` and `92` (`~20%–36%` opacity, ~`48`-tick full cycle, phase-offset per robot index `i * 7`).
     - Rendered with `D64_GPU_TRANSLUCENT` + `force_flat = 1` + dark charcoal/shadow flat tint `0x294bu` (matching Descent's dark translucent shadow-cloak silhouette rather than flashing bright green).
   - **Decloaking / Recloaking on Fire or Hit (`r->flash_ticks > 0u`, set to `24` ticks on weapon fire, melee hit, or taking damage)**:
     - For `r->flash_ticks > 8u`: render **textured** with `D64_GPU_TRANSLUCENT`, smoothly ramping alpha from `232` (at `flash_ticks >= 24`) down to `96` (at `flash_ticks == 9`) as it fades back into cloak.
     - For `1 <= r->flash_ticks <= 8u`: render dark shadow silhouette (`force_flat = 1`, `D64_GPU_TRANSLUCENT`) ramping alpha smoothly from `112` down into the resting shimmer band (`52..92`).
   - Immediately restore `d64_gpu_set_xlu_alpha(148u)` after drawing each cloaked robot.
   - Interpolate moving robot positions at 60 FPS via `interp_vel_pos(r->pos, r->vel)` (identity at `s_interp_q8 == 0`, preserving deterministic 30 Hz host/selftest hashes).

