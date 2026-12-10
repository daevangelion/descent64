#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Append libn64midi MIDD (0x05) and MIDB (0x06) lumps into a cooked D64F pack.

Sources real .HMP music from Descent 1 / Descent 2 HOG archives when present,
or synthesizes a deterministic GM demo melody in data-free (--synth) mode.
"""
import argparse
import os
import struct
import sys
import zlib
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[2]
_N64MIDI_ENV = os.environ.get("N64MIDI_DIR")
N64MIDI_TOOLS = (Path(_N64MIDI_ENV) / "tools") if _N64MIDI_ENV else (_REPO_ROOT / ".." / "n64midi" / "tools").resolve()
sys.path.insert(0, str(N64MIDI_TOOLS))
from n64midi_cook import cook  # noqa: E402

FID_MIDD = 0x00000005
FID_MIDB = 0x00000006
D64F_MAGIC = 0x44363446


def pad16(data):
    rem = len(data) & 15
    return data if rem == 0 else data + bytes(16 - rem)


def read_hog_hmps(hog_path, max_songs=12):
    raw = hog_path.read_bytes()
    if raw[:3] != b"DHF":
        return []
    pos, out = 3, []
    preferred = ("descent.hmp", "briefing.hmp", "credits.hmp", "endlevel.hmp",
                 "endgame.hmp", "game01.hmp", "game02.hmp", "game03.hmp",
                 "game04.hmp", "game05.hmp", "game06.hmp", "game07.hmp")
    all_hmps = {}
    while pos + 17 <= len(raw):
        name = raw[pos:pos + 13].split(b"\x00", 1)[0].decode("ascii", errors="ignore")
        sz = struct.unpack_from("<I", raw, pos + 13)[0]
        payload = raw[pos + 17:pos + 17 + sz]
        pos += 17 + sz
        if name.lower().endswith(".hmp") and sz > 64:
            all_hmps[name.lower()] = (name, payload)
    for pref in preferred:
        if pref in all_hmps and len(out) < max_songs:
            out.append(all_hmps[pref])
    for k in sorted(all_hmps):
        if len(out) >= max_songs:
            break
        if all_hmps[k] not in out:
            out.append(all_hmps[k])
    return out


def make_synth_song():
    # Compact 120 BPM sci-fi arpeggio SMF Format 0 for data-free builds
    trk = bytearray(b"\x00\xff\x51\x03\x07\xa1\x20\x00\xc0\x50")
    notes = [45, 52, 57, 60, 57, 52, 48, 55, 60, 64, 60, 55, 43, 50, 55, 59]
    for n in notes:
        trk += bytes([0x00, 0x90, n, 100, 0x3C, 0x80, n, 0])
    trk += b"\x00\xff\x2f\x00"
    return b"MThd" + struct.pack(">IHHH", 6, 0, 1, 120) + b"MTrk" + struct.pack(">I", len(trk)) + bytes(trk)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", required=True, type=Path)
    ap.add_argument("--hog", type=Path, default=None)
    ap.add_argument("--soundfont", type=Path, default=None)
    ap.add_argument("--synth", action="store_true")
    ap.add_argument("--max-songs", type=int, default=12)
    args = ap.parse_args()

    songs = []
    if not args.synth and args.hog and args.hog.is_file():
        songs = read_hog_hmps(args.hog, max_songs=args.max_songs)
    if not songs:
        songs = [("DESCENT.MID", make_synth_song())]

    sf2_path = args.soundfont if (args.soundfont and args.soundfont.is_file()) else None
    if sf2_path is None and not args.synth:
        cands = []
        env_sf2 = os.environ.get("D64_SF2")
        if env_sf2:
            cands.append(Path(env_sf2))
        cands.extend((
            Path("/usr/share/sounds/sf2/FluidR3_GM.sf2"),
            Path("/usr/share/sounds/sf2/TimGM6mb.sf2"),
        ))
        for cand in cands:
            if cand.is_file():
                sf2_path = cand
                break
    midd, midb, rep = cook.cook_songs(songs, sf2_path=sf2_path, row_bytes=98304)

    # Read existing D64F pack and rebuild filetable sorted by file_id with MIDD + MIDB inserted
    raw = args.pack.read_bytes()
    magic, ver, count, tbl_bytes, total_bytes, crc_hdr = struct.unpack_from(">IIIIII", raw, 0)
    if magic != D64F_MAGIC:
        raise SystemExit(f"pack_midi: invalid D64F magic in {args.pack}")

    files = {}
    for i in range(count):
        fid, off, sz, crc = struct.unpack_from(">IIII", raw, 32 + i * 16)
        if fid in (FID_MIDD, FID_MIDB):
            continue
        files[fid] = raw[off:off + sz]

    files[FID_MIDD] = pad16(midd)
    files[FID_MIDB] = pad16(midb)

    fids = sorted(files.keys())
    new_tbl_bytes = (32 + len(fids) * 16 + 15) & ~15
    body = bytearray()
    entries = []
    cur_off = new_tbl_bytes
    for fid in fids:
        blob = pad16(files[fid])
        crc = zlib.crc32(blob) & 0xFFFFFFFF
        entries.append((fid, cur_off, len(blob), crc))
        body += blob
        cur_off += len(blob)

    entries_blob = bytearray()
    for fid, off, sz, crc in entries:
        entries_blob += struct.pack(">IIII", fid, off, sz, crc)
    while 32 + len(entries_blob) < new_tbl_bytes:
        entries_blob += b"\x00"

    tbl_crc = zlib.crc32(entries_blob) & 0xFFFFFFFF
    hdr = struct.pack(">IIIIIIII", D64F_MAGIC, ver, len(fids), new_tbl_bytes, cur_off, tbl_crc, 0, 0)
    args.pack.write_bytes(hdr + bytes(entries_blob) + bytes(body))
    print(f"pack_midi PASS: {len(rep)} songs -> MIDD={len(midd)}B MIDB={len(midb)}B pack={cur_off}B")


if __name__ == "__main__":
    main()
