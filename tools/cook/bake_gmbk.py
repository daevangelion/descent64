#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pre-bake a compact GMBK v1 General MIDI B64A 4-bit ADPCM instrument bank from a SoundFont2 (.sf2).

Implements docs/formats/gmbk-wasm-patcher.md §1 using libn64midi's MIT sf2 + adpcm helpers.
Covers all 128 GM melodic programs (bank=0, prog=0..127) and GM percussion keys 35..81 (bank=128, prog=0),
keeping total bank size compact (~250-600 KiB) for client-side browser WASM ROM patching.
"""
import argparse
import os
import struct
import sys
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[2]
_N64MIDI_ENV = os.environ.get("N64MIDI_DIR")
N64MIDI_TOOLS = (Path(_N64MIDI_ENV) / "tools") if _N64MIDI_ENV else (_REPO_ROOT / ".." / "n64midi" / "tools").resolve()
sys.path.insert(0, str(N64MIDI_TOOLS))
from n64midi_cook import adpcm, cook, sf2  # noqa: E402

GMBK_HEADER = struct.Struct(">4s7I")
PROGRAM     = struct.Struct(">BBHHH")
REGION      = struct.Struct(">BBBBhBbHBB6H")
SAMPLE      = struct.Struct(">IIIIhhI")
NO_LOOP     = 0xFFFFFFFF


def _pad16(n):
    return (n + 15) & ~15


def _pick_melodic_region(font, prog, target_key=60):
    preset = (0, prog) if font.has(0, prog) else (0, 0)
    regs = [r for r in font.regions(*preset) if not (r.sample.kind & sf2.RIGHT)]
    if not regs:
        regs = font.regions(*preset)
    if not regs:
        return None
    # Prefer region containing target_key (middle C = 60) with highest velocity range
    best = None
    for r in regs:
        in_key = 0 if (r.keys[0] <= target_key <= r.keys[1]) else min(abs(target_key - r.keys[0]), abs(target_key - r.keys[1]))
        vel_pen = 0 if r.vels[1] >= 100 else (127 - r.vels[1])
        score = (in_key, vel_pen, abs((r.keys[0] + r.keys[1]) // 2 - target_key))
        if best is None or score < best[0]:
            best = (score, r)
    return best[1]


def _pick_drum_region(font, key):
    if not font.has(128, 0):
        return None
    regs = [r for r in font.regions(128, 0) if not (r.sample.kind & sf2.RIGHT)]
    for r in regs:
        if r.keys[0] <= key <= r.keys[1] and r.vels[1] >= 100:
            return r
    for r in regs:
        if r.keys[0] <= key <= r.keys[1]:
            return r
    return None


def bake_gmbk(sf2_path, out_path, rate_hz=11025, attack_max=0.10, unlooped_max=0.22):
    font = sf2.SoundFont(sf2_path.read_bytes(), str(sf2_path))
    level = (rate_hz, attack_max, unlooped_max, 1)

    sample_map = {}   # span_key -> sample_idx
    sample_recs = []  # (adpcm_off, nsamples, loop, h1, h2, q8)
    adpcm_blob = bytearray()

    def intern_region_sample(reg, play_key=None):
        span = font.span(reg)
        mode = reg.value(sf2.SAMPLE_MODES) & 3
        root = reg.value(sf2.ROOT_KEY)
        root = reg.sample.pitch if root < 0 else root
        fc_c = reg.value(sf2.FILTER_FC)
        mod_fc = reg.value(sf2.MOD_ENV_FC)
        mod_p = reg.value(sf2.MOD_ENV_PITCH)
        dec_m = reg.value(sf2.DECAY_MOD) if abs(mod_p) >= 100 else 0
        eff_rate = min(float(reg.sample.rate), float(rate_hz))
        if play_key is not None:
            tune = reg.value(sf2.COARSE_TUNE) * 100 + reg.value(sf2.FINE_TUNE) + reg.sample.correction
            cents = (play_key - root) * reg.value(sf2.SCALE_TUNING) + tune
            if cents < 0:
                eff_rate = min(float(reg.sample.rate), float(rate_hz) * 2.0,
                               float(rate_hz) / (2.0 ** (cents / 1200.0)))
        skey = (span, mode, root, fc_c, mod_fc, mod_p, dec_m, round(eff_rate, 1))
        if skey in sample_map:
            return sample_map[skey]
        if len(sample_recs) >= 255:
            # Cap at 255 unique samples so region[2] stays uint8_t (exact n64midi MIDS layout)
            return 0
        pcm, loop, q8 = cook._build_sf2_sample(font, reg, level, eff_rate)
        enc = adpcm.encode(pcm, 4)
        h1 = h2 = 0
        if loop is not None and loop >= 2:
            dec = adpcm.decode(enc, 4)
            h1, h2 = int(dec[loop - 1]), int(dec[loop - 2])
        idx = len(sample_recs)
        off = len(adpcm_blob)
        adpcm_blob.extend(enc.blob())
        sample_recs.append((off, enc.samples, NO_LOOP if loop is None else loop, h1, h2, q8))
        sample_map[skey] = idx
        return idx

    def pack_region(lo, hi, sidx, reg):
        v = reg.value
        root = v(sf2.ROOT_KEY)
        root = reg.sample.pitch if root < 0 else root
        tune = max(-32768, min(32767, v(sf2.COARSE_TUNE) * 100 + v(sf2.FINE_TUNE) + reg.sample.correction))
        pan = max(-64, min(63, int(round(v(sf2.PAN) * 64 / 500))))
        att_cb = max(0, min(1440, int(round(v(sf2.ATTENUATION) * 0.4))))
        sus_cb = max(0, min(1440, v(sf2.SUSTAIN_VOL)))
        excl = max(0, min(255, v(sf2.EXCLUSIVE_CLASS)))
        flags = 1 if sample_recs[sidx][2] != NO_LOOP else 0
        return REGION.pack(
            lo, hi, sidx, max(0, min(127, root)), tune,
            max(0, min(255, v(sf2.SCALE_TUNING))), pan, att_cb, excl, flags,
            cook._tc_ms(v(sf2.DELAY_VOL)), cook._tc_ms(v(sf2.ATTACK_VOL)),
            cook._tc_ms(v(sf2.HOLD_VOL)), cook._tc_ms(v(sf2.DECAY_VOL)),
            sus_cb, cook._tc_ms(v(sf2.RELEASE_VOL)),
        )

    programs = []
    regions = []

    # 1. All 128 GM melodic programs (bank=0, prog=0..127)
    for prog in range(128):
        reg = _pick_melodic_region(font, prog, target_key=60)
        if reg is None:
            continue
        sidx = intern_region_sample(reg)
        programs.append(PROGRAM.pack(0, prog, len(regions), 1, 0))
        regions.append(pack_region(0, 127, sidx, reg))

    # 2. GM Standard Drum Kit (bank=128, prog=0, keys 35..81)
    drum_first = len(regions)
    drum_count = 0
    for key in range(35, 82):
        reg = _pick_drum_region(font, key)
        if reg is None:
            continue
        sidx = intern_region_sample(reg, play_key=key)
        regions.append(pack_region(key, key, sidx, reg))
        drum_count += 1
    if drum_count > 0:
        programs.append(PROGRAM.pack(128, 0, drum_first, drum_count, 0))

    # Assemble big-endian 16-byte-aligned GMBK v1 binary
    out = bytearray()
    out += GMBK_HEADER.pack(b"GMBK", 1, len(programs), len(regions), len(sample_recs), len(adpcm_blob), 0, 0)
    for pb in programs:
        out += pb
    for rb in regions:
        out += rb
    for off, nsamples, loop, h1, h2, q8 in sample_recs:
        out += SAMPLE.pack(off, 0, nsamples, loop, h1, h2, q8)
    pad = _pad16(len(out)) - len(out)
    out += bytes(pad)
    out += adpcm_blob

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    print(f"bake_gmbk PASS: {out_path} ({len(programs)} progs, {len(regions)} regions, "
          f"{len(sample_recs)} samples, adpcm={len(adpcm_blob)}B, total={len(out)}B = {len(out)/1024:.1f} KiB)")


def main():
    ap = argparse.ArgumentParser(description="Bake compact GMBK v1 bank from SoundFont2 (.sf2).")
    ap.add_argument("--sf2", required=True, type=Path, help="Input .sf2 SoundFont path")
    ap.add_argument("--out", required=True, type=Path, help="Output GMBK v1 binary path")
    ap.add_argument("--rate", type=int, default=11025, help="Max sample rate Hz (default 11025)")
    ap.add_argument("--attack-max", type=float, default=0.10, help="Max looped attack seconds (default 0.10)")
    ap.add_argument("--unlooped-max", type=float, default=0.22, help="Max unlooped sample seconds (default 0.22)")
    args = ap.parse_args()
    bake_gmbk(args.sf2, args.out, rate_hz=args.rate, attack_max=args.attack_max, unlooped_max=args.unlooped_max)


if __name__ == "__main__":
    main()
