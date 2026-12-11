# Behavioral Spec: Audio, SFX & Standalone `libn64midi` Music

**Scope:** Clean-room behavioral specification for music playback, sound effects, mixing, and resource budgets in `descent64` (`engine/snd/music.c`, `plat/n64/snd.c`) and the standalone MIT library `libn64midi`.

---

## 1. Architecture & Memory Budgets

- **Sample rate**: `11,025 Hz` stereo 16-bit PCM output (`audio_init(11025, 4)` on N64).
- **Zero post-boot heap allocations**:
  - `midi` pool (`98,304 B` / 96 KiB): holds the active song's cooked `MIDD` record (stripped SMF + instrument/region directory).
  - `audio` pool (`131,072 B` / 128 KiB): holds libdragon AI DMA ring buffers and RSP audio state initialized during boot before heap freeze.
  - `io` pool (`163,840 B` / `160 KiB`, up from `64 KiB` — still leaving `454 KiB` free on stock 4 MiB N64): holds resident full-length 4-bit IMA-ADPCM `DSFX` 28-sound bank (`~140 KiB`) + PI DMA staging.
- **Streaming ADPCM samples**: `MIDB` (B64A 4-bit ADPCM instrument bank) stays on cartridge ROM and is paged on-demand via `d64_io_read_sync` callbacks inside `libn64midi`.

---

## 2. Soundtrack State Mapping

All 12 Demo `.HMP` songs are cooked offline with General MIDI instruments into `D64_FID_MIDD` (`0x05`) and `D64_FID_MIDB` (`0x06`):

| Game State | Song Name | Loop |
|---|---|---|
| Title / Main Menu / Difficulty / Options / Game Over | `DESCENT` | Yes |
| Intro Briefing & Level 1–7 Planet Briefings | `BRIEFING` | Yes |
| Credits Screen | `CREDITS` | Yes |
| Levels 1–7 Gameplay | `GAME01` .. `GAME07` (levels 8+ wrap `lvl % 7`) | Yes |
| End-of-Level Tally Screen | `ENDLEVEL` | Yes |
| Level 7 Demo / Inner Planets Ending | `ENDGAME` | Yes |

- **Continuous pumping**: `sys_snd_frame()` is called on **every** frontend frame, paused frame, and gameplay tick/frame so AI DMA buffers never underrun during menu navigation or pause.
- **Volume & Mute**: toggling `g_d64_opts.music_on` calls `d64_music_volume(200)` (on) or `d64_music_volume(0)` (muted) without losing playback position.

---

## 3. Authentic 28-Sound `DSFX` Bank (4-Bit IMA-ADPCM + 3D Stereo Mixer)

- **Zero truncation**: Every sound in `DSFX` is cooked at its **full authentic Descent 1 length** (`11,025 Hz` mono), DC-mean-centered to eliminate start/stop clicks, and compressed at cook time with **standard 4-bit IMA-ADPCM** (`D64_SFX_FLAG_ADPCM = 1`, low nibble first, 2 samples/byte, `~140 KiB` total for all 28 sounds; synthetic `--synth` fallback continues to support uncompressed signed 8-bit PCM when `flags == 0`).
- **8-voice stereo mixer (`plat/n64/snd.c`)**:
  - Up to `8` simultaneous voices mix additively into left/right stereo channels with `libn64midi` and saturate cleanly to `int16_t` (`[-32768, 32767]`).
  - Voice allocation picks the first free voice, or steals the **oldest / quietest** voice (never unconditionally clobbering voice 0 mid-explosion!).
  - Decodes 4-bit IMA-ADPCM on the fly (`int16_t pred; int8_t idx;` per voice, zero dynamic allocation) at `11,025 Hz` with per-voice `(vol_l, vol_r)` gain (`0..255`).
- **3D Distance Attenuation & Stereo Panning (`game/game.c` -> `engine/core/app.c` -> `sys_snd_play_3d`)**:
  - Replace the 8-bit `sfx_events` bitmask with a per-tick `d64_sfx_ev_t sfx_queue[8]` (`{ uint8_t id, vol; int8_t pan; uint8_t pad; }`) + `uint8_t sfx_qcount`.
  - Player-owned local sounds (`owner < player_count` for weapon fire, shield damage, pickups, fuel, weapon switch, cloak) play centered (`pan = 0`) at full volume (`vol = 255`).
  - World sounds (robot lasers, robot alerts, distant explosions, doors, matcens) attenuate linearly over `0..240` world units from Player 0's camera (`dist >= 240` suppressed) and pan stereo via `pan = clamp(-127..+127)` from `dot(norm(pos - cam.pos), cam.orient.r)`.

| ID | Constant | Registered D1 Source | Authentic Descent 1 Trigger |
|---|---|---|---|
| `0` | `D64_SFX_LASER` | `laser03` | Player Laser Level 1 & 2 (`SOUND_LASER_FIRED = 10`) |
| `1` | `D64_SFX_HIT` | `doorhit` | Laser/shot impact on solid wall or door (`SOUND_WEAPON_HIT_DOOR = 27`) |
| `2` | `D64_SFX_DMG` | `shit01` | Player shield hit (`SOUND_PLAYER_GOT_HIT = 71`, full 1.37 s) |
| `3` | `D64_SFX_MISSILE` | `missile1` | Concussion & Homing missile launch (`SOUND[130]`, full 0.64 s) |
| `4` | `D64_SFX_DOOR` | `door1o` | Door opening (`SOUND[142]`, full 1.43 s) |
| `5` | `D64_SFX_POWERUP` | `power03` | Powerup & key pickup (`SOUND[80]`, full 0.69 s) |
| `6` | `D64_SFX_EXPLODE` | `explode1` | Robot hit/destruction, blastable wall, missile burst (`SOUND[11/20]`, full 1.32 s) |
| `7` | `D64_SFX_ALARM` | `siren01` | Reactor alarm & final 10-second self-destruct siren (`SOUND[32]`, full 0.65 s) |
| `8` | `D64_SFX_LASER_HI` | `laser01` | Player Laser Level 3 & 4 (`SOUND[16]`) |
| `9` | `D64_SFX_VULCAN` | `vulcan` | Vulcan Cannon rapid fire (`SOUND[115]`) |
| `10` | `D64_SFX_SPREAD` | `laser05` | Spreadfire Cannon (`SOUND[12]`) |
| `11` | `D64_SFX_PLASMA` | `plasma` | Plasma Cannon (`SOUND[25]`) |
| `12` | `D64_SFX_FUSION` | `fusion` | Fusion Cannon blast (`SOUND[24]`, full 1.39 s) |
| `13` | `D64_SFX_FUSION_CHG` | `fusion2a` | Fusion Cannon charge hum (`SOUND[34]`) |
| `14` | `D64_SFX_FLARE` | `flare` | Flare launch (`SOUND[23]`) |
| `15` | `D64_SFX_MISSILE_BIG` | `missile3` | Smart & Mega missile launch (`SOUND[132]`, full 1.42 s) |
| `16` | `D64_SFX_PROX` | `dropbomb` | Proximity Bomb drop (`SOUND[26]`) |
| `17` | `D64_SFX_EXPLODE_BIG` | `explode2` | Reactor destruction, Boss death, big exit explosion (`SOUND[31]`, full 2.77 s) |
| `18` | `D64_SFX_BUMP` | `ramfast` | Player bumps wall or collides with robot (`SOUND[70]`) |
| `19` | `D64_SFX_DOOR_CLOSE` | `door1c` | Auto-door closing (`SOUND[143]`, full 1.45 s) |
| `20` | `D64_SFX_HOSTAGE` | `gothost` | Hostage rescued (`SOUND[91]`) |
| `21` | `D64_SFX_FUEL` | `power04` | Energy Center recharge (`SOUND[62]`, rate-limited) |
| `22` | `D64_SFX_MONITOR` | `monitor` | Destructible display/monitor shatter (`SOUND[157]`) |
| `23` | `D64_SFX_MATCEN` | `mtrl02` | Matcen robot materialization (`SOUND[93]`) |
| `24` | `D64_SFX_ROBOT_LASER` | `laser04` | Robot laser/plasma weapon fire (`SOUND[14]` — NOT missile1!) |
| `25` | `D64_SFX_ROBOT_SEE` | `robot01` | Robot first spots/alerts on player (`SOUND[170]`) |
| `26` | `D64_SFX_CLOAK` | `cloakon` | Cloak / Invulnerability pickup & activation (`SOUND[160]`) |
| `27` | `D64_SFX_WPN_SW` | `change1` | Primary/Secondary weapon switch & HUD chirp (`SOUND[153]`) |

- Toggling `g_d64_opts.sfx_on = 0` immediately suppresses new SFX triggers while allowing music to continue independently.

---

## 4. Determinism & Netplay Capture

- `libn64midi`'s B64A 4-bit ADPCM decode & stereo mixer (`n64midi_mix_exec`) is bit-exact between host C99 and N64 RSP (`rsp_n64midi.S`).
- Every gameplay SFX emission also invokes `g_d64_qw_capture->snd_play(sfx_id, owner, x, y, z, vol)` when an online QuakeWorld server capture hook is attached.


## General MIDI 1 / SoundFont 2.01 Playback Parity (`libn64midi` & Cookers)

- **Exact Centibel Attenuation Law**:
  - Centibels (`1 dB = 10 cB`) attenuate amplitude by `10^(-cB / 200) = 2^(-cB / 60.206)` (`60.206 cB` per amplitude octave, fixed-point multiplier `1089 / 65536` per cB — never `109 / 65536`!).
  - Calibrate mixer output scaling (`gain` shift in `midi.c`) so typical GM polyphony matches TiMidity++/FluidSynth RMS with generous headroom below full-scale `±32767`.
- **Voice Allocation & Release Lifecycle**:
  - Terminate released or full-decay voices once envelope attenuation reaches `600 cB` (`-60 dB`, `< 0.1%` amplitude, inaudible at 11,025 Hz 4-bit ADPCM) instead of holding silent ghosts to `960 cB` for 3–9 seconds.
  - On re-triggered note-on for the same `(chan, key)`: immediately silence any already-released duplicate voice on that `(chan, key)` before releasing any held voice so rapid double-hits never leak duplicate voices.
  - When voice stealing is needed, prefer stealing the **quietest** released voice (highest current total `cB`, tie-broken by oldest `age`), then quietest held voice.
- **Linear Interpolation Resampling**:
  - `n64midi_mix_exec()` performs 2-tap linear interpolation between `gather[idx]` and `gather[idx + 1]` using the 8-bit fractional phase `(frac >> 8) & 0xFF`, with `plan_op()` requesting `+2` lookahead samples and clamping the final sample safely at end-of-stream.
- **SoundFont 2.01 Sample Cooking (`cook.py`, `sf2.py`, `bake_gmbk.py`, `d64_midi_cook.c`)**:
  - Treat SF2 signed generators (`modEnvToPitch` gen 7, `modEnvToFilterFc` gen 11, `modLfoToPitch` gen 5, `vibLfoToPitch` gen 6, `modLfoToFilterFc` gen 10, `keynumToVolEnvHold` gen 39, `keynumToVolEnvDecay` gen 40) as signed `int16_t`.
  - **Playback-rate compensated sample rate**: When a region is pitched *down* (`lo_c < 0`, e.g., hi-hats/cymbals with `key < root`), allow the cooked sample rate to rise up to `min(src_rate, level_rate / 2^(lo_c/1200), level_rate * 2.0)` (still obeying `STEP_LIMIT`) so playback bandwidth stays at full `11,025 Hz` Nyquist instead of double-lowpassing down to `5–6 kHz`.
  - **Offline `initialFilterFc` low-pass baking**: When SF2 `initialFilterFc` (gen 8) is below `12000` cents, apply an offline 2-pole Butterworth low-pass filter at effective cutoff `fc_eff = fc + 0.35 * max(0, modEnvToFilterFc)` (converted via `8.176 * 2^(cents/1200)` Hz) before resampling/ADPCM encoding so synth basses and warm pads match FluidSynth/TiMidity timbre without runtime filter CPU cost.
  - **Offline percussive `modEnvToPitch` baking**: For percussive/decaying regions (`sustainVolEnv >= 900` or unlooped) with `|modEnvToPitch| >= 100` cents (such as GM `prog=118` Synth Drum), bake the pitch-envelope sweep into the resampled waveform at cook time so synth toms sweep pitch authentically.
  - **D2 Large-SMF CC Thinning**: In both `cook.py` and `d64_midi_cook.c`, begin progressive CC/pitch-bend thinning whenever the stripped SMF exceeds `row_bytes - 28672` (reserving at least `28 KiB` for high-rate 11,025 Hz instrument samples inside the 96 KiB row!).
