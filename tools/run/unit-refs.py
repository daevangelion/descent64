#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Ported from MIT build64 test/run/unit-refs.py.
"""Verify resident code enters TLB code units only via engine/code dispatch table
and no code unit directly references another code unit."""
import pathlib
import struct
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: unit-refs.py ELF UNITS_DEF")

elf_path, units_def = sys.argv[1], sys.argv[2]
engine = {line.split("#", 1)[0].split()[0]
          for line in pathlib.Path(units_def).read_text().splitlines()
          if line.split("#", 1)[0].split()}

data = pathlib.Path(elf_path).read_bytes()
h = struct.unpack_from(">16sHHIIIIIHHHHHH", data)
sh = [struct.unpack_from(">10I", data, h[6] + i * 40) for i in range(h[12])]
names_at = sh[h[13]][4]
names = [data[names_at + s[0]:data.index(b"\0", names_at + s[0])].decode() for s in sh]
units = [(names[i][9:], s[3], s[3] + s[5]) for i, s in enumerate(sh) if names[i].startswith(".tlbcode.")]
if not units:
    raise SystemExit("unit-refs FAIL: no .tlbcode.* sections in " + elf_path)


def unit_of(addr):
    for name, lo, hi in units:
        if lo <= addr < hi:
            return name
    return None


symtab = next(i for i, s in enumerate(sh) if s[1] == 2)
strings = sh[sh[symtab][6]]
symbols = []
for off in range(sh[symtab][4], sh[symtab][4] + sh[symtab][5], 16):
    n, val, sz, info, _, ndx = struct.unpack_from(">IIIBBH", data, off)
    end = data.index(b"\0", strings[4] + n)
    symbols.append((data[strings[4] + n:end].decode(), val, sz, info & 15, ndx))

table = [(v, v + sz) for n, v, sz, t, _ in symbols if n == "units" and t == 1]
if len(table) != 1:
    raise SystemExit("unit-refs FAIL: dispatch table `units` not found once")
t_lo, t_hi = table[0]

bad = []
refs = 0
for s in sh:
    if s[1] != 9 or not (sh[s[7]][2] & 2):
        continue
    src = names[s[7]]
    src_unit = src[9:] if src.startswith(".tlbcode.") else None
    for off in range(s[4], s[4] + s[5], 8):
        at, info = struct.unpack_from(">II", data, off)
        sym = symbols[info >> 8]
        if sym[3] == 3:
            if sym[4] >= len(sh):
                continue
            sec = names[sym[4]]
            tgt_unit = sec[9:] if sec.startswith(".tlbcode.") else None
        else:
            tgt_unit = unit_of(sym[1])
        if not tgt_unit or tgt_unit == src_unit:
            continue
        refs += 1
        if src_unit:
            bad.append(f"unit {src_unit} references unit {tgt_unit} ({sym[0]}) at 0x{at:08x}")
        elif tgt_unit in engine and not (t_lo <= at < t_hi):
            bad.append(f"resident {src}@0x{at:08x} references unit {tgt_unit} ({sym[0]}) outside dispatch table")

if bad:
    print("unit-refs FAIL:\n  " + "\n  ".join(sorted(set(bad))[:30]))
    raise SystemExit(1)

print(f"unit-refs PASS: {len(units)} code units, {refs} dispatch references verified")
