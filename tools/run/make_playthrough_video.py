#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline audio mixer + H.264/AAC MP4 encoder for D64_PLAYTHROUGH=1 captures.

Reads captured PPM frames (`ares-test-NNNN.ppm` or `host-*-pt.ppm`), parses
`PT_MUSIC <frame> <song>` and `PT_SFX <frame> <sfx_id> <vol> <pan>` events from
the harness log, decodes cooked `DSFX` 4-bit IMA-ADPCM SFX directly from
`descent64.pack`, decodes PCM or MS IMA-ADPCM `.wav` music tracks, mixes stereo
22,050 Hz audio with smooth 150 ms crossfades, and invokes `ffmpeg` to produce a
crisp pixel-scaled 4:3 HD MP4 video.
"""
import argparse
import array
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

OUT_RATE = 22050
D64_FTAB_MAGIC = 0x44363446  # "D64F"
D64_SFX_MAGIC = 0x44534658   # "DSFX"
D64_FID_SFX = 3
D64_SFX_FLAG_ADPCM = 1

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


def decode_ima_nibble(pred: int, idx: int, nib: int) -> tuple[int, int]:
    step = IMA_STEP_TABLE[idx]
    diff = step >> 3
    if nib & 1:
        diff += step >> 2
    if nib & 2:
        diff += step >> 1
    if nib & 4:
        diff += step
    if nib & 8:
        pred -= diff
    else:
        pred += diff
    if pred > 32767:
        pred = 32767
    elif pred < -32768:
        pred = -32768
    idx += IMA_INDEX_TABLE[nib & 0x0F]
    if idx < 0:
        idx = 0
    elif idx > 88:
        idx = 88
    return pred, idx


def decode_dsfx_adpcm(raw: bytes, sample_count: int) -> array.array:
    """Decode raw 4-bit IMA-ADPCM DSFX entry matching plat/n64/snd.c."""
    out = array.array("h", [0]) * sample_count
    pred = 0
    idx = 0
    nbytes = len(raw)
    step_tbl = IMA_STEP_TABLE
    idx_tbl = IMA_INDEX_TABLE
    for i in range(sample_count):
        bi = i >> 1
        if bi >= nbytes:
            break
        b = raw[bi]
        nib = (b >> 4) & 0x0F if (i & 1) else (b & 0x0F)
        step = step_tbl[idx]
        diff = step >> 3
        if nib & 1:
            diff += step >> 2
        if nib & 2:
            diff += step >> 1
        if nib & 4:
            diff += step
        if nib & 8:
            pred -= diff
        else:
            pred += diff
        if pred > 32767:
            pred = 32767
        elif pred < -32768:
            pred = -32768
        idx += idx_tbl[nib]
        if idx < 0:
            idx = 0
        elif idx > 88:
            idx = 88
        out[i] = pred
    return out


def resample_mono(samples: array.array, src_rate: int, dst_rate: int) -> array.array:
    if not samples or src_rate <= 0 or src_rate == dst_rate:
        return samples
    n_in = len(samples)
    n_out = max(1, int(round(n_in * dst_rate / src_rate)))
    out = array.array("h", [0]) * n_out
    step = (src_rate << 16) // dst_rate
    phase = 0
    for i in range(n_out):
        pos = phase >> 16
        frac = phase & 0xFFFF
        if pos >= n_in - 1:
            out[i] = samples[n_in - 1]
        else:
            s0 = samples[pos]
            s1 = samples[pos + 1]
            out[i] = s0 + (((s1 - s0) * frac) >> 16)
        phase += step
    return out


def load_dsfx_bank(pack_path: Path) -> list[array.array]:
    """Extract and decode all DSFX entries from a D64F pack resampled to OUT_RATE."""
    data = pack_path.read_bytes()
    if len(data) < 32:
        raise ValueError(f"pack too small: {pack_path}")
    magic, version, count, ftab_bytes = struct.unpack_from(">IIII", data, 0)
    if magic != D64_FTAB_MAGIC or version != 1:
        raise ValueError(f"invalid D64F header in {pack_path}")
    sfx_off = None
    sfx_size = None
    for i in range(count):
        fid, off, sz, _crc = struct.unpack_from(">IIII", data, 32 + i * 16)
        if fid == D64_FID_SFX:
            sfx_off = off
            sfx_size = sz
            break
    if sfx_off is None or sfx_size is None:
        return []

    chunk = data[sfx_off:sfx_off + sfx_size]
    smagic, _sver, scount, _stotal = struct.unpack_from(">IIII", chunk, 0)
    if smagic != D64_SFX_MAGIC:
        raise ValueError("invalid DSFX magic in pack")

    bank: list[array.array] = []
    for i in range(scount):
        data_off, sample_count, rate_hz, flags = struct.unpack_from(">IIII", chunk, 16 + i * 16)
        if sample_count == 0 or data_off >= len(chunk):
            bank.append(array.array("h"))
            continue
        if flags & D64_SFX_FLAG_ADPCM:
            nbytes = (sample_count + 1) // 2
            pcm = decode_dsfx_adpcm(chunk[data_off:data_off + nbytes], sample_count)
        else:
            raw = chunk[data_off:data_off + sample_count]
            pcm = array.array("h", ((b - 256 if b >= 128 else b) << 8 for b in raw))
        bank.append(resample_mono(pcm, rate_hz or 11025, OUT_RATE))
    return bank


def decode_wav_stereo(wav_path: Path, dst_rate: int = OUT_RATE) -> tuple[array.array, array.array]:
    """Decode RIFF WAV (PCM 8/16/24-bit or MS IMA-ADPCM 4-bit) to stereo OUT_RATE arrays."""
    raw = wav_path.read_bytes()
    if len(raw) < 12 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"not a RIFF WAVE file: {wav_path}")

    pos = 12
    fmt_tag = channels = sample_rate = block_align = bits_per_sample = 0
    data_chunk = None
    while pos + 8 <= len(raw):
        cid = raw[pos:pos + 4]
        csz = struct.unpack_from("<I", raw, pos + 4)[0]
        pos += 8
        if cid == b"fmt " and csz >= 16:
            fmt_tag, channels, sample_rate, _br, block_align, bits_per_sample = struct.unpack_from(
                "<HHIIHH", raw, pos
            )
        elif cid == b"data":
            data_chunk = raw[pos:pos + csz]
            if fmt_tag:
                break
        pos += csz + (csz & 1)

    if not fmt_tag or data_chunk is None or channels not in (1, 2) or sample_rate <= 0:
        raise ValueError(f"unsupported WAV format in {wav_path}")

    left = array.array("h")
    right = array.array("h")

    if fmt_tag == 1:  # PCM
        if bits_per_sample == 8:
            step = channels
            n = len(data_chunk) // step
            left = array.array("h", [0]) * n
            right = array.array("h", [0]) * n
            for i in range(n):
                l = (data_chunk[i * step] - 128) << 8
                r = (data_chunk[i * step + 1] - 128) << 8 if channels == 2 else l
                left[i] = l
                right[i] = r
        elif bits_per_sample == 16:
            pcm = array.array("h")
            pcm.frombytes(data_chunk[:len(data_chunk) & ~1])
            if sys.byteorder != "little":
                pcm.byteswap()
            if channels == 2:
                left = pcm[0::2]
                right = pcm[1::2]
            else:
                left = pcm
                right = array.array("h", pcm)
        elif bits_per_sample == 24:
            step = 3 * channels
            n = len(data_chunk) // step
            left = array.array("h", [0]) * n
            right = array.array("h", [0]) * n
            for i in range(n):
                o = i * step
                l = struct.unpack_from("<h", data_chunk, o + 1)[0]
                r = struct.unpack_from("<h", data_chunk, o + 4)[0] if channels == 2 else l
                left[i] = l
                right[i] = r
        else:
            raise ValueError(f"unsupported PCM bit depth {bits_per_sample} in {wav_path}")
    elif fmt_tag == 0x0011:  # MS IMA-ADPCM (matching engine/snd/sd_wav.c)
        if block_align < 4 * channels:
            raise ValueError(f"invalid IMA block_align {block_align} in {wav_path}")
        step_tbl = IMA_STEP_TABLE
        idx_tbl = IMA_INDEX_TABLE
        dlen = len(data_chunk)
        off = 0
        while off + 4 * channels <= dlen:
            blk_end = min(dlen, off + block_align)
            if channels == 2:
                p0, idx0 = struct.unpack_from("<hB", data_chunk, off)
                p1, idx1 = struct.unpack_from("<hB", data_chunk, off + 4)
                idx0 = min(88, idx0)
                idx1 = min(88, idx1)
                left.append(p0)
                right.append(p1)
                p = off + 8
                while p + 8 <= blk_end:
                    for bi in range(4):
                        b = data_chunk[p + bi]
                        for nib in (b & 0x0F, (b >> 4) & 0x0F):
                            st = step_tbl[idx0]
                            df = st >> 3
                            if nib & 1:
                                df += st >> 2
                            if nib & 2:
                                df += st >> 1
                            if nib & 4:
                                df += st
                            p0 = p0 - df if (nib & 8) else p0 + df
                            if p0 > 32767:
                                p0 = 32767
                            elif p0 < -32768:
                                p0 = -32768
                            idx0 += idx_tbl[nib]
                            if idx0 < 0:
                                idx0 = 0
                            elif idx0 > 88:
                                idx0 = 88
                            left.append(p0)
                    for bi in range(4, 8):
                        b = data_chunk[p + bi]
                        for nib in (b & 0x0F, (b >> 4) & 0x0F):
                            st = step_tbl[idx1]
                            df = st >> 3
                            if nib & 1:
                                df += st >> 2
                            if nib & 2:
                                df += st >> 1
                            if nib & 4:
                                df += st
                            p1 = p1 - df if (nib & 8) else p1 + df
                            if p1 > 32767:
                                p1 = 32767
                            elif p1 < -32768:
                                p1 = -32768
                            idx1 += idx_tbl[nib]
                            if idx1 < 0:
                                idx1 = 0
                            elif idx1 > 88:
                                idx1 = 88
                            right.append(p1)
                    p += 8
            else:
                p0, idx0 = struct.unpack_from("<hB", data_chunk, off)
                idx0 = min(88, idx0)
                left.append(p0)
                right.append(p0)
                p = off + 4
                while p < blk_end:
                    b = data_chunk[p]
                    for nib in (b & 0x0F, (b >> 4) & 0x0F):
                        st = step_tbl[idx0]
                        df = st >> 3
                        if nib & 1:
                            df += st >> 2
                        if nib & 2:
                            df += st >> 1
                        if nib & 4:
                            df += st
                        p0 = p0 - df if (nib & 8) else p0 + df
                        if p0 > 32767:
                            p0 = 32767
                        elif p0 < -32768:
                            p0 = -32768
                        idx0 += idx_tbl[nib]
                        if idx0 < 0:
                            idx0 = 0
                        elif idx0 > 88:
                            idx0 = 88
                        left.append(p0)
                        right.append(p0)
                    p += 1
            off += block_align
    else:
        raise ValueError(f"unsupported WAV format_tag 0x{fmt_tag:04x} in {wav_path}")

    if sample_rate != dst_rate:
        left = resample_mono(left, sample_rate, dst_rate)
        right = resample_mono(right, sample_rate, dst_rate)
    return left, right


def find_music_file(music_dir: Path | None, song_name: str) -> Path | None:
    if not music_dir or not music_dir.is_dir():
        return None
    target = f"{song_name.lower()}.wav"
    for entry in music_dir.iterdir():
        if entry.is_file() and entry.name.lower() == target:
            return entry
    return None


def parse_log(log_path: Path) -> tuple[list[tuple[int, str]], list[tuple[int, int, int, int]]]:
    music_events: list[tuple[int, str]] = []
    sfx_events: list[tuple[int, int, int, int]] = []
    re_music = re.compile(r"PT_MUSIC\s+(\d+)\s+(\S+)")
    re_sfx = re.compile(r"PT_SFX\s+(\d+)\s+(\d+)\s+(\d+)\s+(-?\d+)")

    for line in log_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        m = re_music.search(line)
        if m:
            music_events.append((int(m.group(1)), m.group(2).strip()))
            continue
        m = re_sfx.search(line)
        if m:
            sfx_events.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4))))

    music_events.sort(key=lambda x: x[0])
    sfx_events.sort(key=lambda x: x[0])
    return music_events, sfx_events


def collect_frames(frames_dir: Path) -> tuple[list[Path], str | None]:
    """Return sorted frame paths and optional direct ffmpeg pattern if contiguous."""
    ares = sorted(frames_dir.glob("ares-test-*.ppm"), key=lambda p: int(re.findall(r"\d+", p.stem)[-1]))
    if ares:
        first_idx = int(re.findall(r"\d+", ares[0].stem)[-1])
        contiguous = all(
            int(re.findall(r"\d+", p.stem)[-1]) == first_idx + i for i, p in enumerate(ares)
        )
        if contiguous and first_idx == 0 and len(re.findall(r"\d+", ares[0].stem)[-1]) == 4:
            return ares, str(frames_dir / "ares-test-%04d.ppm")
        return ares, None

    host = sorted(frames_dir.glob("host-*.ppm"), key=lambda p: int(re.findall(r"\d+", p.stem)[0]))
    if host:
        return host, None

    any_ppm = sorted(frames_dir.glob("*.ppm"))
    return any_ppm, None


def mix_audio(
    num_frames: int,
    fps: int,
    music_events: list[tuple[int, str]],
    sfx_events: list[tuple[int, int, int, int]],
    sfx_bank: list[array.array],
    music_dir: Path | None,
    out_wav: Path,
) -> None:
    total_samples = max(1, int(round(num_frames * OUT_RATE / fps)))
    mix_l = array.array("i", [0]) * total_samples
    mix_r = array.array("i", [0]) * total_samples

    # 1. Music layer with smooth 150 ms crossfade at each PT_MUSIC transition.
    fade_len = int(round(OUT_RATE * 0.150))
    music_cache: dict[str, tuple[array.array, array.array] | None] = {}
    music_gain = 112  # ~0.44x (out of 256) so SFX punch cleanly over music

    def get_track(name: str) -> tuple[array.array, array.array] | None:
        key = name.lower()
        if key not in music_cache:
            path = find_music_file(music_dir, name)
            if path:
                try:
                    music_cache[key] = decode_wav_stereo(path, OUT_RATE)
                except Exception as exc:
                    print(f"warning: failed decoding music {path}: {exc}", file=sys.stderr)
                    music_cache[key] = None
            else:
                music_cache[key] = None
        return music_cache[key]

    for seg_i, (start_frame, song) in enumerate(music_events):
        track = get_track(song)
        if not track:
            continue
        tl, tr = track
        tlen = len(tl)
        if tlen == 0:
            continue
        s0 = max(0, int(round(start_frame * OUT_RATE / fps)))
        if seg_i + 1 < len(music_events):
            next_s = max(s0, int(round(music_events[seg_i + 1][0] * OUT_RATE / fps)))
            s1 = min(total_samples, next_s + fade_len)
        else:
            next_s = total_samples
            s1 = total_samples

        fade_in_end = min(s1, s0 + fade_len) if seg_i > 0 else s0
        fade_out_start = next_s if (seg_i + 1 < len(music_events)) else max(s0, total_samples - fade_len)

        for pos in range(s0, s1):
            g = music_gain
            if pos < fade_in_end and fade_len > 0:
                g = (g * (pos - s0)) // fade_len
            elif pos >= fade_out_start and fade_len > 0:
                rem = s1 - pos
                g = (g * max(0, rem)) // max(1, s1 - fade_out_start)
            ti = (pos - s0) % tlen
            mix_l[pos] += (tl[ti] * g) >> 8
            mix_r[pos] += (tr[ti] * g) >> 8

    # 2. SFX layer (stereo panned matching plat/n64/snd.c).
    sfx_gain = 192  # ~0.75x base gain (out of 256)
    for ev_frame, sfx_id, vol, pan in sfx_events:
        if sfx_id < 0 or sfx_id >= len(sfx_bank) or vol <= 0:
            continue
        pcm = sfx_bank[sfx_id]
        plen = len(pcm)
        if plen == 0:
            continue
        s0 = int(round(ev_frame * OUT_RATE / fps))
        if s0 >= total_samples:
            continue
        p_clamped = max(-127, min(127, pan))
        l_pan = 255 if p_clamped <= 0 else max(32, 255 - p_clamped * 2)
        r_pan = 255 if p_clamped >= 0 else max(32, 255 + p_clamped * 2)
        gl = (vol * l_pan * sfx_gain) >> 16
        gr = (vol * r_pan * sfx_gain) >> 16
        end = min(total_samples, s0 + plen)
        for i in range(end - s0):
            s = pcm[i]
            pos = s0 + i
            mix_l[pos] += (s * gl) >> 8
            mix_r[pos] += (s * gr) >> 8

    # 3. Soft-clip headroom + interleave to 16-bit stereo WAV.
    pcm_out = array.array("h", [0]) * (total_samples * 2)
    for i in range(total_samples):
        for ch, val in ((0, mix_l[i]), (1, mix_r[i])):
            if val > 28000:
                val = 28000 + int(4767.0 * math.tanh((val - 28000) / 8000.0))
            elif val < -28000:
                val = -28000 + int(4767.0 * math.tanh((val + 28000) / 8000.0))
            if val > 32767:
                val = 32767
            elif val < -32768:
                val = -32768
            pcm_out[i * 2 + ch] = val

    if sys.byteorder != "little":
        pcm_out.byteswap()
    with wave.open(str(out_wav), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(OUT_RATE)
        wf.writeframes(pcm_out.tobytes())


def main() -> int:
    ap = argparse.ArgumentParser(description="Mix Descent 64 playthrough frames + DSFX + WAV music to MP4.")
    ap.add_argument("--frames-dir", required=True, type=Path, help="Directory with captured PPM frames and log")
    ap.add_argument("--log", type=Path, default=None, help="Path to ares.log (default: <frames-dir>/ares.log)")
    ap.add_argument("--pack", required=True, type=Path, help="Cooked descent64.pack containing DSFX bank")
    ap.add_argument("--music-dir", type=Path, default=None, help="Directory with descent/briefing/game01/endlevel .wav")
    ap.add_argument("--out", required=True, type=Path, help="Output .mp4 path")
    ap.add_argument("--fps", type=int, default=30, help="Frame rate (default: 30)")
    ap.add_argument("--scale", default="960x720", help="Output WxH resolution (default: 960x720)")
    args = ap.parse_args()

    frames_dir = args.frames_dir
    log_path = args.log
    if log_path is None:
        for cand in ("ares.log", "run.log"):
            p = frames_dir / cand
            if p.is_file():
                log_path = p
                break
    if log_path is None or not log_path.is_file():
        print(f"error: log file not found in {frames_dir}", file=sys.stderr)
        return 1

    frames, direct_pattern = collect_frames(frames_dir)
    if not frames:
        print(f"error: no PPM frames found in {frames_dir}", file=sys.stderr)
        return 1

    scale_str = args.scale.replace("x", ":").replace("X", ":")
    music_events, sfx_events = parse_log(log_path)
    sfx_bank = load_dsfx_bank(args.pack)
    print(
        f"playthrough-mux: frames={len(frames)} ({len(frames) / args.fps:.2f}s @ {args.fps}fps) "
        f"sfx_bank={len(sfx_bank)} sfx_events={len(sfx_events)} music_switches={len(music_events)}"
    )

    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="d64-mux-") as tmp:
        tmp_dir = Path(tmp)
        wav_path = tmp_dir / "mixed_audio.wav"
        mix_audio(len(frames), args.fps, music_events, sfx_events, sfx_bank, args.music_dir, wav_path)

        if direct_pattern is not None:
            input_pattern = direct_pattern
        else:
            seq_dir = tmp_dir / "seq"
            seq_dir.mkdir()
            for idx, fp in enumerate(frames):
                os.symlink(fp.resolve(), seq_dir / f"frame-{idx:05d}.ppm")
            input_pattern = str(seq_dir / "frame-%05d.ppm")

        cmd = [
            "ffmpeg", "-y",
            "-framerate", str(args.fps),
            "-i", input_pattern,
            "-i", str(wav_path),
            "-vf", f"scale={scale_str}:flags=neighbor",
            "-c:v", "libx264",
            "-pix_fmt", "yuv420p",
            "-crf", "18",
            "-preset", "medium",
            "-c:a", "aac",
            "-b:a", "192k",
            "-shortest",
            str(args.out),
        ]
        subprocess.run(cmd, check=True)

    print(f"playthrough-mux PASS: wrote {args.out} ({args.out.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
