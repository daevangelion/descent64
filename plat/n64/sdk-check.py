#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify N64 SDK MANIFEST.json matches the pinned daevangelion/libdragon tlbcode commit."""
import json
import pathlib
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: sdk-check.py MANIFEST.json LIBDRAGON_REV")

path, dragon = sys.argv[1], sys.argv[2]
manifest = json.loads(pathlib.Path(path).read_text())
if manifest.get("libdragon_rev") != dragon:
    raise SystemExit(
        f"sdk-check FAIL: got {manifest.get('libdragon_rev')!r}, expected {dragon!r}"
    )
print(f"sdk-check PASS libdragon={dragon}")
