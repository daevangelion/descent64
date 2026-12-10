#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Clean-room Redbook CD-Audio (.cue/.inst + .bin/.gog) extractor for descent64.

Extracts CD-DA AUDIO tracks (44,100 Hz 16-bit signed LE stereo PCM), downsamples to
22,050 Hz (configurable via --rate), and writes MS IMA-ADPCM .wav files (or 16-bit PCM
with --pcm) named track02.wav, track03.wav, ... ready for sd:/descent64/music/d2/.

Zero external dependencies (Python 3 standard library only).
"""

import argparse
from array import array
import os
from pathlib import Path
import re
import struct
import sys

SECTOR_BYTES = 2352
FRAMES_PER_SEC = 75
CD_SAMPLE_RATE = 44100

IMA_STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)

IMA_INDEX_TABLE = (
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
)


def parse_msf(msf_str: str) -> int:
    """Convert MM:SS:FF Redbook timestamp to absolute sector count (75 sectors/sec)."""
    parts = msf_str.strip().split(":")
    if len(parts) != 3:
        raise ValueError(f"Invalid MM:SS:FF timestamp: {msf_str!r}")
    mm, ss, ff = (int(x, 10) for x in parts)
    return (mm * 60 + ss) * FRAMES_PER_SEC + ff


def resolve_image_path(cue_dir: Path, filename: str) -> Path:
    """Resolve a CUE FILE reference relative to cue_dir (case-insensitive fallback)."""
    clean = filename.replace("\\", "/")
    cand = cue_dir / clean
    if cand.is_file():
        return cand
    base = Path(clean).name
    cand2 = cue_dir / base
    if cand2.is_file():
        return cand2
    low = base.lower()
    for entry in cue_dir.iterdir():
        if entry.is_file() and entry.name.lower() == low:
            return entry
    raise FileNotFoundError(f"CD image file not found: {filename!r} (in {cue_dir})")


def parse_cue_sheet(cue_path: Path):
    """Parse .cue/.inst sheet into list of dicts: {track, mode, file, start_sector, end_sector}."""
    text = cue_path.read_text(encoding="utf-8", errors="ignore")
    cue_dir = cue_path.parent
    cur_file = None
    tracks = []
    cur_track = None

    file_re = re.compile(r'^\s*FILE\s+(?:"([^"]+)"|(\S+))\s+(\S+)', re.IGNORECASE)
    track_re = re.compile(r"^\s*TRACK\s+(\d+)\s+(\S+)", re.IGNORECASE)
    index_re = re.compile(r"^\s*INDEX\s+(\d+)\s+(\d+:\d+:\d+)", re.IGNORECASE)

    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("REM "):
            continue
        m = file_re.match(line)
        if m:
            fname = m.group(1) or m.group(2)
            cur_file = resolve_image_path(cue_dir, fname)
            continue
        m = track_re.match(line)
        if m:
            cur_track = {
                "track": int(m.group(1), 10),
                "mode": m.group(2).upper(),
                "file": cur_file,
                "index00": None,
                "index01": None,
            }
            tracks.append(cur_track)
            continue
        m = index_re.match(line)
        if m and cur_track is not None:
            idx = int(m.group(1), 10)
            sec = parse_msf(m.group(2))
            if idx == 0:
                cur_track["index00"] = sec
            elif idx == 1:
                cur_track["index01"] = sec

    # Compute start/end byte spans per track within each backing file.
    by_file = {}
    for t in tracks:
        if t["file"] is None:
            raise ValueError(f"Track {t['track']:02d} has no preceding FILE directive")
        if t["index01"] is None:
            t["index01"] = t["index00"] if t["index00"] is not None else 0
        by_file.setdefault(t["file"], []).append(t)

    result = []
    for fpath, ftracks in by_file.items():
        file_sectors = fpath.stat().st_size // SECTOR_BYTES
        for i, t in enumerate(ftracks):
            start_sec = t["index01"]
            if i + 1 < len(ftracks):
                nxt = ftracks[i + 1]
                end_sec = nxt["index00"] if nxt["index00"] is not None else nxt["index01"]
            else:
                end_sec = file_sectors
            if end_sec < start_sec:
                end_sec = start_sec
            result.append({
                "track": t["track"],
                "mode": t["mode"],
                "file": fpath,
                "start_sector": start_sec,
                "end_sector": end_sec,
            })

    result.sort(key=lambda x: x["track"])
    return result


def parse_track_filter(spec: str):
    """Parse --tracks specification like '2-9' or '2,4,6-8' into a set of track ints."""
    out = set()
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            a, b = part.split("-", 1)
            for n in range(int(a, 10), int(b, 10) + 1):
                out.add(n)
        else:
            out.add(int(part, 10))
    return out


def resample_stereo_pcm(raw_bytes: bytes, in_rate: int, out_rate: int):
    """Downsample/resample 16-bit signed LE stereo PCM into separate (L, R) int16 lists."""
    pcm = array("h")
    pcm.frombytes(raw_bytes)
    if sys.byteorder != "little":
        pcm.byteswap()
    n_in = len(pcm) // 2
    if n_in == 0:
        return [], []

    if out_rate == in_rate:
        return pcm[0::2].tolist(), pcm[1::2].tolist()

    if in_rate == 44100 and out_rate == 22050:
        # Clean 2-tap box filter for exact 2:1 downsampling.
        n_out = n_in // 2
        out_l = [0] * n_out
        out_r = [0] * n_out
        for i in range(n_out):
            k = i * 4
            out_l[i] = (pcm[k] + pcm[k + 2]) >> 1
            out_r[i] = (pcm[k + 1] + pcm[k + 3]) >> 1
        return out_l, out_r

    # General Q16.16 linear resampler.
    step_q16 = (in_rate << 16) // out_rate
    n_out = (n_in * out_rate) // in_rate
    out_l = [0] * n_out
    out_r = [0] * n_out
    pos_q16 = 0
    last_idx = n_in - 1
    for i in range(n_out):
        idx = pos_q16 >> 16
        frac = pos_q16 & 0xFFFF
        if idx >= last_idx:
            out_l[i] = pcm[last_idx * 2]
            out_r[i] = pcm[last_idx * 2 + 1]
        else:
            k0 = idx * 2
            l0 = pcm[k0]
            r0 = pcm[k0 + 1]
            out_l[i] = l0 + (((pcm[k0 + 2] - l0) * frac) >> 16)
            out_r[i] = r0 + (((pcm[k0 + 3] - r0) * frac) >> 16)
        pos_q16 += step_q16
    return out_l, out_r


def encode_ms_ima_adpcm_stereo(samples_l, samples_r, block_align: int) -> bytes:
    """Encode stereo int16 samples into standard Microsoft IMA-ADPCM (wFormatTag=0x0011)."""
    if block_align < 16 or (block_align % 8) != 0:
        raise ValueError("stereo MS IMA-ADPCM block_align must be a multiple of 8 >= 16")
    chunks_per_block = (block_align - 8) // 8
    samples_per_block = 1 + chunks_per_block * 8
    total = len(samples_l)
    if total == 0:
        return b""

    step_tbl = IMA_STEP_TABLE
    idx_tbl = IMA_INDEX_TABLE
    pack_hdr = struct.Struct("<hBBhBB").pack

    n_blocks = (total + samples_per_block - 1) // samples_per_block
    out = bytearray(n_blocks * block_align)
    idx_l = 0
    idx_r = 0
    out_pos = 0

    for b in range(n_blocks):
        base = b * samples_per_block
        pred_l = samples_l[base] if base < total else 0
        pred_r = samples_r[base] if base < total else 0

        out[out_pos:out_pos + 8] = pack_hdr(pred_l, idx_l, 0, pred_r, idx_r, 0)
        out_pos += 8

        cur = base + 1
        for _ in range(chunks_per_block):
            # 4 bytes (8 nibbles) Left
            for byte_i in range(4):
                s0 = samples_l[cur] if cur < total else 0
                cur_next = cur + 1
                s1 = samples_l[cur_next] if cur_next < total else 0
                cur += 2

                # Low nibble
                step = step_tbl[idx_l]
                diff = s0 - pred_l
                nib0 = 0
                if diff < 0:
                    nib0 = 8
                    diff = -diff
                vpdiff = step >> 3
                if diff >= step:
                    nib0 |= 4
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib0 |= 2
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib0 |= 1
                    vpdiff += step
                pred_l = pred_l - vpdiff if (nib0 & 8) else pred_l + vpdiff
                if pred_l > 32767:
                    pred_l = 32767
                elif pred_l < -32768:
                    pred_l = -32768
                idx_l += idx_tbl[nib0]
                if idx_l < 0:
                    idx_l = 0
                elif idx_l > 88:
                    idx_l = 88

                # High nibble
                step = step_tbl[idx_l]
                diff = s1 - pred_l
                nib1 = 0
                if diff < 0:
                    nib1 = 8
                    diff = -diff
                vpdiff = step >> 3
                if diff >= step:
                    nib1 |= 4
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib1 |= 2
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib1 |= 1
                    vpdiff += step
                pred_l = pred_l - vpdiff if (nib1 & 8) else pred_l + vpdiff
                if pred_l > 32767:
                    pred_l = 32767
                elif pred_l < -32768:
                    pred_l = -32768
                idx_l += idx_tbl[nib1]
                if idx_l < 0:
                    idx_l = 0
                elif idx_l > 88:
                    idx_l = 88

                out[out_pos + byte_i] = nib0 | (nib1 << 4)

            # 4 bytes (8 nibbles) Right (same 8 sample positions)
            rcur = cur - 8
            for byte_i in range(4):
                s0 = samples_r[rcur] if rcur < total else 0
                rcur_next = rcur + 1
                s1 = samples_r[rcur_next] if rcur_next < total else 0
                rcur += 2

                step = step_tbl[idx_r]
                diff = s0 - pred_r
                nib0 = 0
                if diff < 0:
                    nib0 = 8
                    diff = -diff
                vpdiff = step >> 3
                if diff >= step:
                    nib0 |= 4
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib0 |= 2
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib0 |= 1
                    vpdiff += step
                pred_r = pred_r - vpdiff if (nib0 & 8) else pred_r + vpdiff
                if pred_r > 32767:
                    pred_r = 32767
                elif pred_r < -32768:
                    pred_r = -32768
                idx_r += idx_tbl[nib0]
                if idx_r < 0:
                    idx_r = 0
                elif idx_r > 88:
                    idx_r = 88

                step = step_tbl[idx_r]
                diff = s1 - pred_r
                nib1 = 0
                if diff < 0:
                    nib1 = 8
                    diff = -diff
                vpdiff = step >> 3
                if diff >= step:
                    nib1 |= 4
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib1 |= 2
                    diff -= step
                    vpdiff += step
                step >>= 1
                if diff >= step:
                    nib1 |= 1
                    vpdiff += step
                pred_r = pred_r - vpdiff if (nib1 & 8) else pred_r + vpdiff
                if pred_r > 32767:
                    pred_r = 32767
                elif pred_r < -32768:
                    pred_r = -32768
                idx_r += idx_tbl[nib1]
                if idx_r < 0:
                    idx_r = 0
                elif idx_r > 88:
                    idx_r = 88

                out[out_pos + 4 + byte_i] = nib0 | (nib1 << 4)

            out_pos += 8

    return bytes(out)


def write_wav_pcm(out_path: Path, samples_l, samples_r, sample_rate: int):
    """Write 16-bit signed LE stereo PCM RIFF/WAVE file."""
    n = len(samples_l)
    interleaved = array("h", [0] * (n * 2))
    interleaved[0::2] = array("h", samples_l)
    interleaved[1::2] = array("h", samples_r)
    if sys.byteorder != "little":
        interleaved.byteswap()
    data = interleaved.tobytes()
    fmt = struct.pack("<HHIIHH", 0x0001, 2, sample_rate, sample_rate * 4, 4, 16)
    riff_size = 4 + (8 + len(fmt)) + (8 + len(data))
    with out_path.open("wb") as f:
        f.write(struct.pack("<4sI4s", b"RIFF", riff_size, b"WAVE"))
        f.write(struct.pack("<4sI", b"fmt ", len(fmt)))
        f.write(fmt)
        f.write(struct.pack("<4sI", b"data", len(data)))
        f.write(data)


def write_wav_ima_adpcm(out_path: Path, samples_l, samples_r, sample_rate: int, block_align: int):
    """Write 4-bit stereo MS IMA-ADPCM RIFF/WAVE file (wFormatTag=0x0011)."""
    n_samples = len(samples_l)
    samples_per_block = 1 + ((block_align - 8) // 8) * 8
    data = encode_ms_ima_adpcm_stereo(samples_l, samples_r, block_align)
    avg_bytes_per_sec = max(1, (sample_rate * block_align) // samples_per_block)
    fmt = struct.pack(
        "<HHIIHHHH",
        0x0011,
        2,
        sample_rate,
        avg_bytes_per_sec,
        block_align,
        4,
        2,
        samples_per_block,
    )
    fact = struct.pack("<I", n_samples)
    riff_size = 4 + (8 + len(fmt)) + (8 + len(fact)) + (8 + len(data))
    with out_path.open("wb") as f:
        f.write(struct.pack("<4sI4s", b"RIFF", riff_size, b"WAVE"))
        f.write(struct.pack("<4sI", b"fmt ", len(fmt)))
        f.write(fmt)
        f.write(struct.pack("<4sI", b"fact", len(fact)))
        f.write(fact)
        f.write(struct.pack("<4sI", b"data", len(data)))
        f.write(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("cue", type=Path, help="Path to .cue or .inst CD image sheet")
    ap.add_argument("--out", type=Path, default=Path("music"), help="Output directory for trackNN.wav files")
    ap.add_argument("--rate", type=int, default=22050, help="Output sample rate in Hz (8000..48000, default 22050)")
    ap.add_argument("--pcm", action="store_true", help="Output uncompressed 16-bit PCM instead of MS IMA-ADPCM")
    ap.add_argument("--block-align", type=int, default=512, help="MS IMA-ADPCM block align in bytes (default 512)")
    ap.add_argument("--tracks", type=str, default="", help="Optional track filter (e.g. '2-9' or '2,3,4')")
    args = ap.parse_args()

    if args.rate < 8000 or args.rate > 48000:
        sys.exit("error: --rate must be between 8000 and 48000 Hz")
    if not args.pcm and (args.block_align < 16 or (args.block_align % 8) != 0):
        sys.exit("error: --block-align must be a multiple of 8 >= 16")

    tracks = parse_cue_sheet(args.cue)
    wanted = parse_track_filter(args.tracks) if args.tracks else None
    audio_tracks = [
        t for t in tracks
        if t["mode"] == "AUDIO" and (wanted is None or t["track"] in wanted)
    ]
    if not audio_tracks:
        sys.exit("error: no matching AUDIO tracks found in cue sheet")

    args.out.mkdir(parents=True, exist_ok=True)
    codec = "16-bit PCM" if args.pcm else f"MS IMA-ADPCM (blk={args.block_align})"
    print(f"rip_cd_audio: extracting {len(audio_tracks)} track(s) -> {args.out} ({args.rate} Hz stereo {codec})")

    for t in audio_tracks:
        n_sec = t["end_sector"] - t["start_sector"]
        if n_sec <= 0:
            print(f"  track{t['track']:02d}: skipping empty track")
            continue
        off_bytes = t["start_sector"] * SECTOR_BYTES
        n_bytes = n_sec * SECTOR_BYTES
        with t["file"].open("rb") as f:
            f.seek(off_bytes)
            raw = f.read(n_bytes)

        samples_l, samples_r = resample_stereo_pcm(raw, CD_SAMPLE_RATE, args.rate)
        out_path = args.out / f"track{t['track']:02d}.wav"
        if args.pcm:
            write_wav_pcm(out_path, samples_l, samples_r, args.rate)
        else:
            write_wav_ima_adpcm(out_path, samples_l, samples_r, args.rate, args.block_align)

        dur_s = len(samples_l) / float(args.rate)
        sz_kb = out_path.stat().st_size / 1024.0
        print(f"  {out_path.name}: {dur_s:6.1f}s  {sz_kb:8.1f} KiB")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
