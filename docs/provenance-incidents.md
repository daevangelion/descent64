# Provenance incidents

| Date | Side / Agent | Event | Resolution |
|---|---|---|---|
| 2026-12-09 | Pre-wall bootstrap (Main) | 18 legacy cooker parser files (`d1_texmap`, `dseg`, `hog`, `pal_tlut`, `pcx8`, `pig_sfx`, `pig_tex`, `rdl_game`, `rdl_mine` `.c`/`.h`) were copied from a prior Rebirth-adjacent prototype (with Rebirth source citations in comments) and comments were scrubbed instead of replacing the files clean-room; Main also wrote code before establishing `tools/wall/audit.py` and Dirty/Clean separation. | Logged incident; installed `ge64`-model `docs/PROVENANCE.md`, `tools/wall/audit.py`, and `tools/wall/blocklist.txt`; deleted all 18 tainted files from `tools/cook/`; rewrote the entire `tools/cook/` parser suite strictly via an isolated Clean subagent audited with `tools/wall/audit.py` (`hits=0`) from tagged `docs/formats/*.md` specs. All subsequent Clean-side edits strictly routed through transcript-audited Clean subagents. |
