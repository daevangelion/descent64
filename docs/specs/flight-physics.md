# Behavioral Spec: 1:1 6-DOF Flight Physics & Swept Collision (`fvi`)

**Scope:** Clean-room `[data]`-verified 1:1 behavioral specification for Descent 1 player ship kinematics, rotational inertia, swept sphere-segment collision, entity-entity elastic collisions, and lava damage (`game/game.c`).

---

## 1. Real `Player_ship` Constants (`[data]` from `DESCENT.PIG` @ `0x7e856`)

All simulation math runs in deterministic Q16.16 fixed-point at `30 Hz` (`dt = 1/30 s`, i.e., `2` reference 60 Hz sub-steps per 30 Hz tick, or equivalent exact integrated constants):

| Constant | Raw Q16.16 | Float Value | Gameplay Role |
|---|---|---|---|
| `SHIP_MASS` | `262144` | `4.0` | Linear & angular mass |
| `SHIP_DRAG` | `2162` | `0.0330` | Per-60Hz exponential damping (`(1 - drag)^2 ≈ 0.9351` per 30 Hz tick!) |
| `SHIP_MAX_THRUST` | `511180` | `7.8` | Linear forward/reverse/strafe thrust force (`accel = thrust / mass = 1.95` per 60Hz sub-step -> `3.90` per 30 Hz tick; terminal speed `≈ 60 u/s`!) |
| `SHIP_MAX_ROTTHRUST` | `9175` | `0.14` | Angular torque (`rotaccel = rotthrust / mass`); damped by `SHIP_ROTDRAG` each tick! |
| `SHIP_WIGGLE` | `32768` | `0.5` | Subtle sinusoidal hover bob along `orient.u` when ship speed `< 8 u/s` |
| `SHIP_RADIUS` | `308019` | `4.7` | Ship sphere radius for walls, doors, and entities |
| `GUN_POINTS[0..3]` | `±2.23, -0.91, +0.54` / `±3.40, -1.80, +2.26` | wingtip mounts | Exact dual / quad laser bolt spawn offsets |

---

## 2. Linear & Rotational Inertia Integration (`[spec]` 1:1 Descent Feel)

Every 30 Hz tick performs **two 60 Hz physics half-steps** (`sub = 0..1`, `dt_sub = 1/60 s`) so exponential drag, terminal velocity, rotational inertia, and wall deflection match the original 60 Hz reference dynamics identically:

1. **Rotational Inertia (`sh->rotvel`, `d64_vec3` in fixed angle units/sub-step)**:
   - Input `pitch`, `yaw`, `roll` (`-127..+127`) apply rotational acceleration:
     - `rotvel.x += (pitch * ROT_ACCEL) / 127`
     - `rotvel.y += (yaw * ROT_ACCEL) / 127`
     - `rotvel.z += (roll * ROT_ACCEL) / 127`
     where `ROT_ACCEL = 115` fixed angle units/sub-step (`65536 = 360°`, so max turn rate at steady state `≈ 115 / 0.14 ≈ 820` units/sub-step `≈ 270°/sec`, with smooth acceleration & coasting stop!).
   - Apply rotational damping each 60 Hz sub-step: `rotvel -= (rotvel * 9) >> 6` (`~0.859×` per 60 Hz step -> responsive zero-drift turn feel with real inertia!).
   - Rotate ship orthonormal basis: `d64_mat3_rotate_local(&sh->orient, rotvel.x, rotvel.y, rotvel.z)`.
   - Re-orthonormalize `sh->orient`.

2. **Linear Inertia (`sh->vel`, Q16.16 u/s)**:
   - Compute input thrust vector in world space:
     `force = orient.f * thrust_in + orient.r * strafe_x_in + orient.u * strafe_y_in`
     (normalized so diagonal thrust+strafe does not exceed `1.35×` single-axis thrust).
   - Apply linear acceleration: `vel += force * (3.90 / 2)` per 60 Hz sub-step (`dv = (force * 127795) >> 16`).
   - Apply linear drag (`SHIP_DRAG = 2162 / 65536 ≈ 0.033`): `vel -= d64_fix_mul(vel, 2162)`.
   - Clamp `|vel| <= 65.0` u/s (`D64_I2F(65)`).
   - Add subtle idle hover wiggle along `orient.u` (`sin(tick * 1800) * 0.15` when `|vel| < 6.0`).

3. **Weapon Recoil & Damage Knockback**:
   - Firing Fusion/Mega applies backward impulse `vel -= orient.f * recoil`.
   - Taking weapon/explosion damage applies knockback impulse along impact direction plus small random-deterministic `rotvel` kick so hits feel physical!

---

## 3. Swept Sphere-Segment Collision (`fvi`, `[spec]`)

- Advance `pos` across `dx = vel / 60` per sub-step using up to **3 slide iterations**:
  1. Test the swept segment `[pos, pos + dx]` against all solid `d64_coll_tri_t` planes and blocking door planes in `sh->seg` (plus immediate neighbor segments if within `SHIP_RADIUS` of an open portal!).
  2. For any plane where the ship penetrates `dist < radius`:
     - Push `pos` out to `dist == radius`.
     - If `dot(vel, n) < 0`: project out inward velocity with slight restitution (`vel -= n * (dot(vel, n) * 9 / 8)`), so glancing hits slide cleanly and head-on wall slams bounce slightly with `wall_hits++`!
     - If the collided wall carries `D64_COLL_FLAG_LAVA` (`tmap[333]` or `tmap[356]`), deal lava damage (`10` shields/sec, i.e., `1` shield every `3` ticks) + red damage flash!
  3. Re-run `track_segment()` across open portals after each slide iteration.

---

## 4. Ship-Robot & Robot-Wall Collisions (`[spec]`)

- **Robot-vs-Wall Collision**: every moving robot runs the same `collide_sphere_segment(lvl, r->seg, &r->pos, &r->vel, r->radius)` against solid walls and closed doors so robots **NEVER clip through mine walls or closed doors**!
- **Ship-vs-Robot Elastic Collision**:
  - When `dist(ship.pos, robot.pos) < SHIP_RADIUS + robot.radius`:
    - Separate along collision normal `n` weighted by inverse mass.
    - Reflect relative closing velocity (`v_rel = dot(ship.vel - robot.vel, n) < 0`) so both ship and robot bounce apart cleanly!
    - If `robot.attack_type == 1` (Melee Lifter/Claw), trigger claw damage (`10 + difficulty * 2`) + `D64_SFX_DMG`; otherwise minor bump damage (`2`) if closing speed > `25 u/s`.

---

## 5. N64 Controls & Client Prediction

- Controls remain ergonomic center+right prong (`Stick` = Yaw/Pitch, `A/B` = Thrust/Rev, `C-Buttons` = 4-way Strafe, `Z` = Fire Primary / hold to charge Fusion, `R` = Fire Secondary, `D-Pad L/R` = Primary Weapon, `D-Pad U/D` = Secondary Weapon, `L` = Roll Left / tap with `B` = Flare, `START` = Pause / Automap).
- `d64_game_predict_player()` executes the exact same 2-substep `step_ship_motion()` inertia + collision loop as `tick_player()`.

### Monotonic Segment Containment (`track_segment`)
Descent mines frequently contain slanted, beveled, or slightly non-planar 6-sided segments. Testing only whether `plane_dist_q14(pt->plane_n, pt->plane_d, pos) < 0` on the *first* portal can prematurely jump `seg` across an infinite slanted portal plane into an adjacent room that does not actually contain `pos`, or oscillate across a warped portal face, causing doorway/room visibility pop-out.

- Define `seg_min_plane_dist(lvl, seg, pos)` as the minimum signed inward `plane_dist_q14()` across all portals (`s->portal_count`) and solid collision triangles (`s->coll_count`) of segment `seg` (non-negative when `pos` is strictly inside the convex segment, negative by penetration depth when outside).
- On each hop (`0..3`) of `track_segment(lvl, seg, pos)`:
  - Compute `cur_score = seg_min_plane_dist(lvl, seg, pos)`.
  - Inspect every open portal (`!d64_door_blocks(gs, pt->door_idx)`) of `seg` whose `plane_dist_q14(pt->plane_n, pt->plane_d, pos) < 0`.
  - Evaluate `nb_score = seg_min_plane_dist(lvl, pt->neighbor_seg, pos)` and pick the open neighbor with the **highest** `nb_score` that strictly improves on `cur_score` (`nb_score > cur_score`).
  - Stop immediately when no open neighbor improves containment score.
- Because `seg_min_plane_dist` strictly increases on every hop, `track_segment()` is guaranteed oscillation-free and never jumps prematurely across a slanted infinite portal plane into a segment the craft has not entered.


## Portal Symmetry & Monster-Closet Anti-Clipping

- **Symmetric Two-Sided Portal Wall Binding**:
  - At cook time, every portal between segments `(si, ch)` MUST bind `pt->door_idx` whenever any cooked door/wall connects `{si, ch}` in either direction, even if only one side of the segment pair carried a non-empty `wall_num` in the `.rdl`/`.rl2` file. This eliminates one-way "roach motel" walls where a player could fly into a monster closet from the open side and be trapped by the closed side.
- **Collision-Before-Transition & Tunneling Guard**:
  - During each substep of `step_ship_motion()`, run `collide_sphere_segment()` against the starting segment `prev_seg` *before* calling `track_segment_log()`, and if `sh->seg` changes after `track_segment_log()`, run `collide_sphere_segment()` on the new segment as well.
  - Inside `collide_sphere_segment()`, whenever `prev_q14 >= 0` (the ship started on the valid interior side of a solid wall or blocking door plane) and `dist_q14 < radius_q14`, always push the ship back out to `>= radius_q14` regardless of how far negative `dist_q14` went (preventing high-speed / Afterburner tunneling through thin monster-closet walls).
- **Continuous Door-Closing Obstruction Check**:
  - While a door is closing (`dr->state == 3u`), check `door_obstructed(dr, 16)` on *every* tick (not just `open_frac == 15u`) and immediately reverse to `dr->state = 1u` if a player or robot occupies the doorway.
