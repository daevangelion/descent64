#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Ported from MIT build64/tr64.
"""Strict linked-ELF physical resident image extent gate against pools.def."""
import argparse
import collections
import json
import pathlib
import re
import struct

ROOT = pathlib.Path(__file__).resolve().parents[2]


def read_sections(data):
    if data[:6] != b"\x7fELF\x01\x02":
        raise ValueError("expected 32-bit big-endian cart ELF")
    h = struct.unpack_from(">16sHHIIIIIHHHHHH", data)
    off, stride, count, shstr = h[6], h[11], h[12], h[13]
    rows = [struct.unpack_from(">10I", data, off + i * stride) for i in range(count)]
    names = data[rows[shstr][4]:rows[shstr][4] + rows[shstr][5]]
    out = []
    for r in rows:
        end = names.find(b"\0", r[0])
        name = names[r[0]:end].decode("ascii")
        if r[2] & 2:
            kind = "bss" if r[1] == 8 else "text" if r[2] & 4 else "data" if r[2] & 1 else "rodata"
            out.append({"name": name, "address": r[3], "bytes": r[5], "kind": kind,
                        "unit": name.startswith(".tlbcode.")})
    return out, rows


def read_symbols(data, rows):
    out = []
    for r in rows:
        if r[1] != 2:
            continue
        strtab = rows[r[6]]
        names = data[strtab[4]:strtab[4] + strtab[5]]
        for off in range(r[4], r[4] + r[5], r[9]):
            n, val, sz, info, _, sec = struct.unpack_from(">IIIBBH", data, off)
            end = names.find(b"\0", n)
            out.append({"name": names[n:end].decode("ascii"), "address": val, "bytes": sz})
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("elf", type=pathlib.Path)
    ap.add_argument("--json", type=pathlib.Path)
    ap.add_argument("--pools", type=pathlib.Path, default=ROOT / "include/d64/pools.def")
    ns = ap.parse_args()

    data = ns.elf.read_bytes()
    secs, raw_rows = read_sections(data)
    syms = read_symbols(data, raw_rows)
    totals = {k: sum(r["bytes"] for r in secs if not r["unit"] and r["kind"] == k)
              for k in ("text", "rodata", "data", "bss")}
    units = [r for r in secs if r["unit"]]

    m = re.search(r"D64_POOL\(image,\s*(\d+),\s*IMAGE\)", ns.pools.read_text())
    if not m:
        raise SystemExit("size_gate ERROR: missing D64_POOL(image, ..., IMAGE)")
    budget = int(m[1]) * 1024
    actual = next(s["address"] for s in syms if s["name"] == "__bss_end") - 0x80000000
    status = "OVER" if actual > budget else "PASS"

    print(f"size_gate {status} pool=image resident={actual} budget={budget} "
          + " ".join(f"{k}={v}" for k, v in totals.items()))
    for u in units:
        print(f"  unit {u['name']:20s} bytes={u['bytes']:6d} pages={(u['bytes']+4095)//4096} va=0x{u['address']:08x}")

    objects = collections.Counter()
    map_path = ns.elf.with_suffix(".map")
    if map_path.exists():
        for line in map_path.read_text().splitlines():
            mm = re.search(r"\s(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s+(\S+\.(?:o|a)(?:\([^)]*\))?)\s*$", line)
            if not mm:
                continue
            addr, sz = int(mm[1], 16), int(mm[2], 16)
            if sz and any(not r["unit"] and r["address"] <= addr < r["address"] + r["bytes"] for r in secs):
                owner = mm[3].split("/cart/", 1)[1] if "/cart/" in mm[3] else mm[3].rsplit("/", 1)[-1]
                objects[owner] += sz

    if ns.json:
        ns.json.parent.mkdir(parents=True, exist_ok=True)
        ns.json.write_text(json.dumps({
            "status": status, "resident": actual, "budget": budget,
            "totals": totals, "units": units, "objects": objects
        }, indent=2) + "\n")

    return 1 if actual > budget else 0


if __name__ == "__main__":
    raise SystemExit(main())
