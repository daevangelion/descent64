# Binary Format Spec: Cooked `D64F` ROM Pack & RDRAM Pools

**Scope:** Clean-room specification of the offline-cooked big-endian `D64F` pack (`include/d64/pack.h`, `include/d64/pools.def`) mounted at cart offset `0x100000`.

---

## 1. `D64F` Pack Header & File Table

All payloads are **big-endian**, **16-byte aligned**, and **zero-pointer-fixup** (cart DMA lands directly into native C structs on N64; `-m32` LE host swaps in-place inside `load_level.c`).

- Header (`32` bytes): `magic="D64F"`, `version=1`, `count`, `table_bytes`, `total_bytes`, `table_crc32`, `pad[2]`.
- Entries (`count × 16` bytes, sorted ascending by `id` for binary search): `{ uint32_t id, offset, size, crc32 }`.

### File IDs
| File ID | Magic | Contents |
|---|---|---|
| `0x00000001` | `D64F` | Pack Manifest (`level_count`, `ui_count`, `sfx_count`, `flags`) |
| `0x00000002` | `DMSH` | Pre-baked full-detail textured POF 3D polymodel bank (`34` slots: 24 full D1 robots with all submodels, Reactor `POF[39]`, Pyro-GX `POF[43]`, Laser `POF[46]`, Concussion/Homing `POF[62]`, Heavy/Mega `POF[70]`, Fallback Door, Fusion `POF[66]`, Flare `POF[63]`, Intact Mine Exit `POF[41]` (`D64_MESH_EXIT = 32`), Destroyed Mine Exit `POF[42]` (`D64_MESH_EXIT_DESTROYED = 33`); multi-part 32-vert RSP chunks with per-part `tex_id` & `submodel` metadata for textured rendering and 3D exploding debris, `shift = 3` Q13.3 precision) |
| `0x00000003` | `DSFX` | `11,025 Hz` mono 4-bit IMA-ADPCM (`D64_SFX_FLAG_ADPCM = 1`, DC-centered, full untruncated length; raw s8 fallback for `--synth`) SFX bank (`28` authentic Descent 1 slots, `~140 KiB`) |
| `0x00000004` | `DBRF` | Pre-wrapped briefing, credits & ending pages (`<= 64` pages) |
| `0x00000005` | `MIDD` | `libn64midi` song directory & stripped SMF records |
| `0x00000006` | `MIDB` | `libn64midi` B64A 4-bit ADPCM instrument bank |
| `0x00000007` | `DSPR` | Multi-frame animated `32×32` CI4 billboard sprite bank (`24` slots × 4–6 frames = ~98 frames: spinning keys, pulsing powerups, waving hostage, 6-frame explosion) |
| `0x00000008` | `DROB` | `24`-entry authentic D1 robot archetype table (`v2`: 5-difficulty arrays + `gun_pts`) |
| `0x00000009` | `DWPN` | `30`-entry authentic D1 weapon table (`Weapon_info[0..29]`) |
| `0x0000000a` | `DOBJ` | `32×32` CI4 POF object texture bank (all 53 unique `ObjBitmaps` across robots, reactor, ship, missiles; `~29 KiB`) |
| `0x00000010 + i` | `DUI8` | `320×200` CI8 UI backdrop + 512 B RGBA5551 TLUT (`i = 0..10`) |
| `0x00000100 + l` | `DLVL` | Cooked level `l`: segments, material batches, RSP parts/verts/indices (un-subdivided 1×1 wall quads sharing exact integer corner vertices so there are zero T-junctions or seams, with lossless per-quad modulo-1024 UV recentering), portals, collision tris, robots/reactors (preserving `.rdl` `AIB_STILL` stationary flag and explicit `.rdl` `contains`), items/hostages, animated door quads (`d64_door_spawn_t` with `anim_mats[5]` & `anim_count`, including quad geometry for `WALL_OPEN` portals targeted by `CLOSE_WALL`/`ILLUSORY_WALL`), explicit cooked trigger table (`d64_trig_spawn_t`, up to `D64_MAX_TRIGGERS = 64` entries × `40 B`, indexed via `hdr->ntriggers` & `hdr->off_triggers` in the reserved header pad slots so `sizeof(d64_lvl_hdr_t)` is unchanged), `matcens[]`, destructible display/switch/light panels (`d64_panel_t`, up to `D64_MAX_PANELS = 192` per level, each referencing its dedicated single-quad `batch_idx` and shattered `dest_mat`), and pre-baked exit exterior terrain parts (`16` RSP parts from `lev01ter.bbm` `16×16` heightmap) + `d64_exit_exterior_t` metadata (`exit_seg`, `exit_side`, `exit_point`, `exit_side_point`, `exit_orient`, `surface_orient`, `sat_dir`, `station_dir`, `sat_size`, `terrain_mat`, `sat_mat`, `terr_part_first`, `terr_part_count`) |
| `0x00000200 + l` | `DTEX` | Cooked level `l` textures: pre-composited `tmap1 + tmap2` `64×64` CI4 (`2048 B` texels + `32 B` RGBA5551 TLUT per material), including multi-frame `WallAnims` cutout door frames, multi-frame `ECLIP` animated walls (`anim_count`, `anim_ticks`), shattered `dest_bm_num` display materials for destructible monitors, plus the level's exterior planet surface (`moon01..03.bbm`, `64×64` CI4) and sky satellite billboard (`earth.bbm`/`sun.bbm`, `64×64` CI4 cutout) |

---

## 1a. N64 RSP Near-Plane Reciprocal & Perspective-Correct Texturing Contract

- **No adaptive wall quad subdivision**: Solid mine wall quads MUST remain 1×1 quads sharing exact integer segment corner vertices (`int16_t`). Subdividing walls based on edge length creates T-junctions and ±0.5 unit integer rounding cracks along shared edges. Keep **lossless modulo-1024 UV recentering** (`recenter_quad_uv`) so per-quad UVs stay compact near `[0, 1024)`.
- **RSP reciprocal saturation fix (`plat/n64/gpu/rsp_d3gpu.S` + `plat/n64/gpu/gpu.c`)**:
  - In `d64_gpu_set_view()`, power-of-two near planes (such as `view->near = 2.0`) normalize `near_val` to `1.0` (`0x10000`). Near-clipped vertices land at `w_clip ≈ 1.0` (`w/64 = 0x0400`).
  - Previously, `SS2_ProjectPair` and `ss2_vtx_loop` computed `rho = r0 * 1024 = 2^31 / w` using signed saturating `vmadh`, which saturated `+32768` (`0x8000`) down to `+32767` (`0x7FFF`) whenever `w_clip <= 1.0001`. That made `delta = (w * rho >> 16) - 2^31` artificially negative, causing the Newton step to overshoot `R = 2^30 / w` above `2^30`. In `rsp_d3gpu_tri.inc`, `(min_Wq * INVW) >> 32` then overflowed `0xFFFF` to `0x0001`, and `vsubc K1` wrapped normalized `invw` to **`0x0000`** on every near-clipped vertex — turning every close wall/floor triangle into smeared straight parallel streaks!
  - **Fix**:
    1. In `gpu.c` `d64_gpu_xform()`, set `half[8][2] = (uint16_t)-16384` (`0xC000`, representing `-2^30` in `ACC_HI:MD`) instead of `1`.
    2. In `rsp_d3gpu.S` (both `SS2_ProjectPair` and `ss2_vtx_loop`), compute the reciprocal directly from `R0 = r0 * 512 = 2^30 / w` (which stays positive signed 16-bit for all `w > 0.5`, never saturating at `w = 1.0`!):
       - `delta = (w * R0 >> 16) - 2^30` (initialized via `vmudh vSCR, vXK, K1` where `vXK.e2 = -16384`)
       - `delta4 = 4 * delta` (`vmudn` / `vmadh` by `K4`)
       - Newton step: `corr = (R0 * delta4 >> 32) + 8` (initialized via `vmudh vSCR, vXK, K8` where `vXK.e3 = 1`), `R = R0 - corr`
       - Guarantees `R < 2^30 / w` and `(min_Wq * INVW) >> 32 <= 0xFFFF` (`norm = 0x7FFF`, ZERO wraparound!) for all `w_clip` down to `0.625` (even with clipper rounding below `1.0`).
    3. Additionally set `view.near = (3 * D64_FIX_ONE) / 2` (`1.5` world units) in `render.c` so players can fly slightly closer to walls without near-plane clipping and `near_val = 0x18000` sits squarely in mid-range.

---

## 2. Stock 4 MiB RDRAM Static Pool Map (`include/d64/pools.def`)

- Strict **Bank 2 (`fb`) vs Bank 3 (`zbuf`)** separation eliminates RDRAM row-miss stalls during RDP rasterization.
- Wrapped heap freezes immediately after boot (`post_boot_allocations == 0`).
- **8 MiB Expansion Pak** (optional): unlocks triple-buffered async framebuffers, `640×240` / `640×400i`, and 2P–4P split-screen via `pak_extra` regions without changing any 4 MiB pool budgets.

| Pool | Budget | Lifetime / Purpose |
|---|---|---|
| `image` | `512 KiB` | Resident `.text/.rodata/.data/.bss` (`~326 KiB` used) |
| `tex` | `672 KiB` | Active level `DTEX` including multi-frame `WallAnims` doors & `ECLIP` walls (or borrowed by active `DUI8` backdrop in frontend) |
| `gpu` | `192 KiB` | RSP/RDP display lists & command buffers |
| `state` | `352 KiB` | Fixed `d64_game_state_t` (including `d64_debris_t[32]` & item velocities) + persistent full-detail `DMSH` (`~155 KiB`) + `DOBJ` (`~29 KiB`) + multi-frame `DSPR` (`~53 KiB`) + `DROB` + `DWPN` |
| `audio` | `128 KiB` | Libdragon AI DMA buffers + RSP audio state |
| `code` | `96 KiB` | 4 KiB TLB code unit frames (`init`, `load`, `front`, `split`, `test`) |
| `midi` | `96 KiB` | Active `libn64midi` song row |
| `io` | `160 KiB` | Persistent full-length 28-slot 4-bit IMA-ADPCM `DSFX` (`~140 KiB`) + PI DMA staging |
| `fb` | `300 KiB` | Double-buffered `320×240` RGBA16 framebuffers (Bank 2) |
| `level` | `768 KiB` | Active level `DLVL` (or borrowed by `DBRF` in frontend) |
| `libheap` | `16 KiB` | Boot-only SDK allocations (frozen after boot) |
| `zbuf` | `150 KiB` | `320×240` 16-bit depth buffer (Bank 3) |
| `stack` | `64 KiB` | Main stack |
Total = `3642 KiB` of `4096 KiB` (**454 KiB free headroom** on stock 4 MiB N64!).


## `DMSH` v2 Articulated Rig Extension & `DROB` v3 Joint Poses

- **`DMSH` (`d64_mesh_hdr_t` v2)**:
  - Keeps existing `entries`, `parts`, `part_meta`, `verts`, `indices`, and appends an optional 16-byte-aligned `d64_mesh_rig_t rigs[nrigs]` table (`off_rigs`, `nrigs` stored in `d64_mesh_hdr_t`).
  - `d64_mesh_entry_t.pad[0]` becomes `uint8_t rig_idx` (`0xFF` = static mesh with submodel offsets pre-baked into root coordinates; `0..nrigs-1` = articulated mesh with submodel `1..9` vertices baked in submodel-local coordinates).
  - `d64_mesh_rig_t` (`72` bytes): `uint8_t parent[10]`, `uint8_t pad[2]`, `int16_t offset[10][3]` (Q13.3 local units relative to parent submodel, matching `shift = 3`).
  - Single-submodel meshes and non-animated POFs remain static (`rig_idx = 0xFF`) for zero overhead.
- **`DROB` (`d64_rob_hdr_t` v3)**:
  - Header adds `uint16_t njoints` and `uint32_t off_joints` pointing to a 16-byte-aligned `d64_rob_joint_t joints[njoints]` table.
  - Each `d64_rob_joint_t` (`8` bytes): `uint8_t sm; uint8_t pad; int16_t p, b, h;`.
  - Each `d64_rob_def_t` adds `uint16_t anim_off[5]`, `uint8_t anim_cnt[5]`, `uint8_t pad_anim` indexing the deduplicated union of submodel target poses across `gun = 0..n_guns` for each state `0..4` (`AS_REST..AS_FLINCH`).
  - **Cooker extraction**:
    - D1 `DESCENT.PIG` v1.4a: `N_robot_joints` (`uint32_t` = `500`) immediately follows `Robot_info[30]` (`0x0cf1c` count, `0x0cf20` array of `8`-byte `{ int16_t jointnum, p, b, h }`); each `Robot_info` (`486` B) holds `anim_states[9][5]` (`45 × 4` B of `{ int16_t n_joints, offset }`) at byte offset `+302`.
    - D2 `DESCENT2.HAM` v3: `N_robot_joints` immediately follows `d2_robot_info[n_robots]` (`480` B each, `anim_states[9][5]` at byte offset `+296`, sentinel `0x0000ABCD` at `+476`).
  - Only POFs referenced by a robot with at least one non-zero joint pose (or `n_submodels > 1` with animated states) are emitted as articulated rigs (`rig_idx != 0xFF`).
