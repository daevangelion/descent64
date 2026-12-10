#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run Descent N64 ROM under patched ares (stock 4 MiB or optional 8 MiB Expansion Pak).
set -euo pipefail

if [[ $# -lt 3 ]]; then
  echo "usage: ares.sh <out-dir> <rom.z64> <4mb|8mb> [timeout-sec]" >&2
  exit 2
fi

OUT_DIR="$1"
ROM="$2"
MODE="$3"
TIMEOUT="${4:-90}"
ARES_BIN="${ARES_BIN:-ares}"

command -v "$ARES_BIN" >/dev/null 2>&1 || { echo "ares.sh: missing ares binary ($ARES_BIN)" >&2; exit 2; }
[[ -f "$ROM" ]] || { echo "ares.sh: missing ROM $ROM" >&2; exit 2; }

case "$MODE" in
  4mb) EXP_PAK="false" ;;
  8mb) EXP_PAK="true"  ;;
  *) echo "ares.sh: mode must be 4mb or 8mb" >&2; exit 2 ;;
esac

mkdir -p "$OUT_DIR"
rm -f "$OUT_DIR"/ares-test-*.ppm "$OUT_DIR"/ares-test-*.png "$OUT_DIR"/ares.log

XVFB_PID=""
cleanup() {
  if [[ -n "$XVFB_PID" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
}
trap cleanup EXIT

# Start isolated headless Xvfb display.
DISP_NUM=$(( 60 + ($$ % 40) ))
Xvfb ":$DISP_NUM" -screen 0 640x480x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
sleep 0.5

LOG="$OUT_DIR/ares.log"
set +e
(
  cd "$OUT_DIR"
  DISPLAY=":$DISP_NUM" \
  ARES_TEST_HARNESS=1 \
  LIBGL_ALWAYS_SOFTWARE=1 \
  timeout --kill-after=5 "$TIMEOUT" \
    "$ARES_BIN" --fullscreen=false \
    --system "Nintendo 64" \
    --setting "Video/Driver=OpenGL 3.2" \
    --setting "Audio/Driver=None" \
    --setting "Input/Driver=SDL" \
    --setting "General/HomebrewMode=true" \
    --setting "Boot/AwaitGDBClient=false" \
    --setting "Boot/Debugger=false" \
    --setting "Nintendo64/ExpansionPak=$EXP_PAK" \
    "$(realpath "$ROM")"
) >"$LOG" 2>&1
RC=$?
set -e

echo "=== ares ($MODE) exit=$RC ==="
tail -n 60 "$LOG"

# Verify mandatory gates from log and screenshots.
grep -q "SELFTEST PASS" "$LOG" || { echo "ares.sh FAIL: missing SELFTEST PASS" >&2; exit 1; }
grep -q "post_boot_allocations=0" "$LOG" || { echo "ares.sh FAIL: post-boot heap allocations detected" >&2; exit 1; }
if [[ "$MODE" == "4mb" ]]; then
  grep -q "hardware_rdram=4194304" "$LOG" || { echo "ares.sh FAIL: expected 4MB RDRAM" >&2; exit 1; }
  grep -q "placement: fb0=.*bank=2" "$LOG" || { echo "ares.sh FAIL: expected fb0 in Bank 2" >&2; exit 1; }
  grep -q "placement: z=.*bank=3" "$LOG" || { echo "ares.sh FAIL: expected zbuf in Bank 3" >&2; exit 1; }
else
  grep -q "hardware_rdram=8388608" "$LOG" || { echo "ares.sh FAIL: expected 8MB Expansion Pak RDRAM" >&2; exit 1; }
  grep -q "placement: z=80700000.*bank=7" "$LOG" || { echo "ares.sh FAIL: expected Pak Z in Bank 7" >&2; exit 1; }
  grep -q "selftest-pak-hires: mode=640x400" "$LOG" || { echo "ares.sh FAIL: expected 640x400 Pak pass" >&2; exit 1; }
  grep -q "selftest-pak-split: mode=640x400" "$LOG" || { echo "ares.sh FAIL: expected 640x400 2P split pass" >&2; exit 1; }
fi

# Verify screenshots exist and are non-blank (unique colors > 4).
python3 - "$OUT_DIR" <<'PY'
import glob, os, sys
out_dir = sys.argv[1]
shots = sorted(glob.glob(os.path.join(out_dir, "ares-test-*.ppm")))
if len(shots) < 3:
    raise SystemExit(f"ares.sh FAIL: expected >=3 screenshots, got {len(shots)}")
for path in shots:
    raw = open(path, "rb").read()
    # Skip P6 header (3 whitespace tokens after P6)
    idx = 0
    tokens = 0
    while tokens < 4 and idx < len(raw):
        while idx < len(raw) and raw[idx] in b" \t\r\n":
            idx += 1
        if raw[idx:idx+1] == b"#":
            idx = raw.index(b"\n", idx) + 1
            continue
        while idx < len(raw) and raw[idx] not in b" \t\r\n":
            idx += 1
        tokens += 1
    pix = raw[idx+1:]
    step = max(3, (len(pix) // 10000) * 3)
    uniq = len({pix[i:i+3] for i in range(0, len(pix) - 2, step)})
    print(f"  shot {os.path.basename(path)}: {len(pix)} bytes, sampled_colors={uniq}")
    if uniq < 4:
        raise SystemExit(f"ares.sh FAIL: blank/flat screenshot {path} (colors={uniq})")
print(f"ares.sh PASS: {len(shots)} non-blank screenshots verified")
PY
