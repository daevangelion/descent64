#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Ported from MIT build64/tr64.
"""Fail if cart ELF retains libc printf/float formatters, newlib FILE streams, or SDK inspector."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("elf", type=Path)
p.add_argument("--nm", default=str(Path(os.environ.get("N64_GCCPREFIX", "/opt/mips64-toolchain")) / "bin/mips64-elf-nm"))
p.add_argument("--size-json", type=Path)
a = p.parse_args()

res = subprocess.run([a.nm, "--defined-only", "--format=posix", str(a.elf)],
                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
if res.returncode:
    sys.exit("fmt-link-gate ERROR: " + res.stderr.strip())

stdio = {
    "printf", "iprintf", "fprintf", "fiprintf", "sprintf", "siprintf", "snprintf", "sniprintf",
    "asprintf", "asiprintf", "vprintf", "viprintf", "vfprintf", "vfiprintf", "vsprintf", "vsiprintf",
    "vsnprintf", "vsniprintf", "vasprintf", "vasiprintf", "svfprintf", "svfiprintf",
    "printf_i", "printf_float", "dtoa", "ldtoa", "ftoa",
}
files = {
    "__sfvwrite_r", "__sinit", "_fflush_r", "fflush", "setvbuf", "_fwrite_r",
    "__swsetup_r", "__smakebuf_r", "_fclose_r", "raise", "_raise_r", "signal", "_signal_r",
}
bad, streams = [], []
for line in res.stdout.splitlines():
    fields = line.split()
    if not fields:
        continue
    name = fields[0]
    if name in files:
        streams.append(name)
    base = name.lstrip("_")
    if base.endswith("_r"):
        base = base[:-2]
    if base in stdio:
        bad.append(name)

if bad:
    print("fmt-link-gate FAIL: retained libc printf/float: " + ",".join(sorted(bad)))
    sys.exit(1)
if streams:
    print("fmt-link-gate FAIL: retained FILE stream/signal: " + ",".join(sorted(streams)))
    sys.exit(1)
if a.size_json and a.size_json.exists():
    cluster = {"libdragon.a(inspector.o)", "libdragon.a(console.o)", "libdragon.a(graphics.o)", "libdragon.a(symtable.o)"}
    retained = cluster.intersection(json.loads(a.size_json.read_text())["objects"])
    if retained:
        print("fmt-link-gate FAIL: SDK inspector cluster linked: " + ",".join(sorted(retained)))
        sys.exit(1)

print("fmt-link-gate PASS: zero libc printf/FILE/inspector in cart ELF")
