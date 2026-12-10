# descent64 — agent notes

## Strict Chinese Wall (`docs/PROVENANCE.md`)

`descent64` follows the `ge64` Dirty / Clean Chinese-wall architecture:

- **Dirty side (Main orchestrator / spec writers)**:
  - Writes **only** `docs/PROVENANCE.md`, `docs/provenance-incidents.md`, `docs/provenance-audit.md`, `docs/specs/*.md`, `docs/formats/*.md`, `tools/wall/*`, `tools/run/provcheck.py`, `AGENTS.md`.
  - **Never** writes or edits Clean-side code (`engine/`, `game/`, `plat/`, `tools/cook/`, `include/`, `Makefile`).
- **Clean side (isolated subagents)**:
  - Writes all `engine/`, `game/`, `plat/`, `tools/cook/`, `tools/wasm/`, `web/`, `include/`, `Makefile` code strictly from committed `docs/specs/` and `docs/formats/`, libdragon headers (`$N64_INST`), `libn64midi` (`$N64MIDI_DIR`), and non-executable game data (`$D64_DATA`).
  - **Never** opens any legacy/Rebirth/Parallax source tree, original `.EXE` files, or dirty transcripts.
  - Every Clean subagent's `transcript.jsonl` MUST pass `tools/wall/audit.py --agent <name> <transcript.jsonl>` (`hits=0`) before its work is accepted.

## Engineering Rules

1. **Strict MIT C99**: `-std=c99` across host, cooker, `engine/`, and `game/` (`-std=gnu99` only in `plat/n64/` for libdragon headers). Zero C++, zero floating point in `game/` or simulation-called `engine/` code.
2. **4 MiB stock N64 first**: Static bank-carved pools (`include/d64/pools.def`), Bank 2 (`fb`) vs Bank 3 (`zbuf`) separation, frozen wrapped heap (`post_boot_allocations=0`), cold code in 4 KiB `tlbcode` units (`engine/code/units.def`).
3. **Multiplayer-first**: Deterministic `d64_input_t`, `d64_match_t` (Solo / Co-op / Anarchy / Team Anarchy, `1..8` players), split-screen, and `d64_game_predict_player` / `g_d64_qw_capture`.
4. **Music via `libn64midi`**: Links standalone MIT `libn64midi` (`N64MIDI_DIR`).
5. **Never commit copyrighted game data, user paths, or build artifacts**.

## Verification Gates

```bash
make provcheck
make unit
make rom
make test-ares-4mb
make test-ares-8mb
```
