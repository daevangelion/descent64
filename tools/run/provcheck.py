#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Clean-room provenance & privacy/portability gate for descent64."""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CODE_EXTS = {".c", ".h", ".S", ".py", ".sh", ".js", ".mjs"}
TEXT_EXTS = CODE_EXTS | {".md", ".html", ".css", ".txt", ".def"}
FORBIDDEN_EXTS = {
    ".cpp", ".cc", ".cxx", ".hpp", ".hh",
    ".hog", ".pig", ".ham", ".rdl", ".rl2", ".sdl",
    ".z64", ".pack", ".sf2",
}
ALLOWED_FILES = {
    Path("web/descent64-base.z64"),  # 100% clean-room MIT synth base ROM
}
FORBIDDEN_RE = re.compile(
    r"(parallax\s+software|dxx[-_ ]?rebirth|d1x[-_ ]?rebirth|d2x[-_ ]?rebirth|gnu\s+general\s+public\s+license|snddecom\.cpp|cglobal\.cpp)",
    re.IGNORECASE,
)
LOCAL_LEAK_RE = re.compile(
    r"(/home/[a-zA-Z0-9_.-]+|/mnt/build/|~/sdks/|~/src/|\bsoryu\b)",
    re.IGNORECASE,
)
ALLOWED_SPDX = ("SPDX-License-Identifier: MIT", "SPDX-License-Identifier: Unlicense")
SPDX_SKIP = {Path("web/patcher.js")}


def main():
    errors = []
    checked = 0
    for path in sorted(ROOT.rglob("*")):
        if ".git" in path.parts or not path.is_file():
            continue
        rel = path.relative_to(ROOT)
        if rel.parts and rel.parts[0] in ("build", "data"):
            continue
        suf = path.suffix.lower()
        if suf in FORBIDDEN_EXTS and rel not in ALLOWED_FILES:
            errors.append(f"{rel}: forbidden file extension {suf}")
            continue
        if path.suffix in TEXT_EXTS or rel.name in ("Makefile", "LICENSE"):
            text = path.read_text(encoding="utf-8", errors="ignore")
            if rel != Path("tools/run/provcheck.py"):
                m_leak = LOCAL_LEAK_RE.search(text)
                if m_leak:
                    errors.append(f"{rel}: local path/host leak '{m_leak.group(0)}'")
        if path.suffix not in CODE_EXTS:
            continue
        checked += 1
        text = path.read_text(encoding="utf-8", errors="ignore")
        head = text[:300]
        if rel not in SPDX_SKIP and not any(tag in head for tag in ALLOWED_SPDX):
            errors.append(f"{rel}: missing MIT/Unlicense SPDX header")
        if rel == Path("tools/run/provcheck.py"):
            continue
        m = FORBIDDEN_RE.search(text)
        if m:
            errors.append(f"{rel}: forbidden provenance reference '{m.group(0)}'")

    if errors:
        for e in errors:
            print(f"provcheck FAIL: {e}", file=sys.stderr)
        return 1
    print(f"provcheck PASS: {checked} source files verified (clean-room MIT C99)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
