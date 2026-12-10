# Provenance rules

descent64 is a clean-room MIT-licensed C99 Nintendo 64 engine for Descent 1 and
Descent 2 content cooked locally from the player's own game files. It contains
no Parallax Software / Interplay / DXX-Rebirth game code and no copyrighted
game data.

The project is built behind a strict **Chinese wall** (modeled on `ge64`):
- A **dirty side** (Main orchestrator, spec writers, oracle operators) may
  inspect reference behaviour, vaulted data, and run the original game as an
  oracle, and writes **only** clean specifications, oracle fixtures, wall/audit
  tooling, and provenance logs.
- A **clean side** (isolated subagents) writes all shipped engine, game, cook,
  platform, header, and test code strictly against the committed specifications,
  public hardware specifications, libdragon documentation, allowed MIT sibling
  code, and the non-executable game data extract.

## Licences

| Tree | Licence | Notes |
|---|---|---|
| whole repository (`descent64`) | MIT (`LICENSE`) | engine, game simulation, cook tools, WASM/web patcher, tests, docs |
| standalone MIDI library (`libn64midi`) | MIT | extracted from MIT `build64` + clean-room HMP parser |
| pre-baked GM sample bank (`web/gm_bank.bin`) | MIT (`web/FluidR3_GM-LICENSE.txt`) | cooked from MIT-licensed `FluidR3_GM.sf2` |
| game data (`$D64_DATA`, outside git) | not distributed | players supply their own D1/D2 files; cooked locally or in-browser |

## Sides

| Side | Who | May read | May write |
|---|---|---|---|
| Dirty | Main (orchestrator), spec writers, oracle operators | reference docs/behaviour, non-executable data & oracle runs | `docs/PROVENANCE.md`, `docs/provenance-incidents.md`, `docs/provenance-audit.md`, `docs/formats/*.md`, `docs/specs/*.md`, `tools/wall/*`, `tools/run/provcheck.py`, `AGENTS.md` |
| Clean | every subagent that writes `engine/`, `game/`, `plat/`, `tools/cook/`, `include/`, `Makefile` | the allowed sources below | everything outside the dirty-side paths |

An agent stays on one side for its entire lifetime. A dirty agent never writes
or edits clean-side code after the wall is established (see
`docs/provenance-incidents.md` Incident #1 for the pre-wall remediation).

## Forbidden to the clean side (never open, inspect, disassemble, copy, or paraphrase)

- Any legacy Rebirth-adjacent repository, including `d1x-rebirth/`, `d2x-rebirth/`,
  `common/`, and legacy `n64/port/`.
- Any Parallax Software, Interplay, D1X-Rebirth, D2X-Rebirth, or DXX-Rebirth
  source code or headers.
- Original DOS/Windows executables (`DESCENT.EXE`, `DESCENT2.EXE`, `DESCENTR.EXE`)
  or any disassembly, symbol list, or RAM dump of them.
- Nintendo proprietary N64 SDK (`libultra` / `ultra64`) source code or headers.
- Any `podman`, `unshare`, `nsenter`, or `bwrap` command.
- Any dirty agent transcript (`transcript.jsonl`, `transcript_full.jsonl`) or
  anything outside committed specifications and the task brief.

## Allowed to the clean side

- Committed `docs/PROVENANCE.md`, `docs/provenance-audit.md`, `docs/formats/*.md`,
  `docs/specs/*.md`, `AGENTS.md`.
- User-supplied non-executable game data files (`*.HOG`, `*.PIG`, `*.HAM`,
  `*.S11`, `*.S22`) solely as binary test inputs for the offline cooker.
- Pinned libdragon (`tlbcode` rev `87ae4713d922`) headers & docs (`$N64_INST`).
- Standalone MIT `libn64midi` library (`$N64MIDI_DIR`).
- Public hardware and standard format specs (N64 RCP/RDP/RSP/MIPS, ZSoft PCX,
  1992 IMA ADPCM, SMF 1.0, SoundFont 2.01).
- Our own MIT-licensed N64 platform/RSP code from sibling ports (`ac3n64`,
  `build64`) when cited in `docs/provenance-audit.md`.

## What a spec may contain

Specs state binary layouts, units, coordinate conventions, value ranges,
state machines, and observed/measured behaviour in prose and tables. They must
never contain original source code, lifted control-flow pseudocode, or
original symbol/file names. Every factual claim carries a provenance tag:

| Tag | Meaning |
|---|---|
| `[data]` | verified directly by inspecting non-executable asset data |
| `[oracle <ref>]` | observed/measured from running the original game |
| `[hw]` | N64 hardware / RDP / RSP / standard format rule from public docs |
| `[spec]` | clean-room engine design or public clean format specification |

## Enforcement

1. **Transcript audit (`tools/wall/audit.py`).** Before any Clean subagent's
   work is accepted, `tools/wall/audit.py --agent <name> <transcript.jsonl>`
   scans its entire transcript against `tools/wall/blocklist.txt`. Any hit
   discards the work and logs an incident in `docs/provenance-incidents.md`.
2. **Repository check (`make provcheck`).** `tools/run/provcheck.py` verifies
   MIT/Unlicense SPDX headers on every source file, bans C++/game-data/ROM
   extensions, and rejects forbidden provenance references.
3. **File-level audit (`docs/provenance-audit.md`).** Tracks the provenance
   status (`CLEAN`, `REWRITTEN-CLEAN`, `TAINTED-DELETED`) of every source file.
