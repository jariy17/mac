#!/bin/bash
# Test video clip decoding: frame count at 30fps, a trim producing fewer
# frames, and a silent clip staying silent. Needs ffmpeg both to build the
# fixtures and to read the results back, so everything skips without it.
set -euo pipefail

MAC="$1"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/mac-clip-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "  PASS  $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL  $1: $2"; }

done_and_exit() {
    echo ""
    echo "  Video decode: $PASS passed, $FAIL failed"
    [ "$FAIL" -eq 0 ]
    exit
}

if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
    echo "  SKIP  video decode tests (ffmpeg/ffprobe not installed)"
    done_and_exit
fi

# probe <file> <entries> -> one key=value per line
probe() { ffprobe -v error -show_entries "$2" -of default=nw=1 "$1"; }

# Fixtures are generated, not committed: two seconds of testsrc with a sine
# track, and one second with no audio stream at all.
ffmpeg -y -loglevel error -f lavfi -i testsrc=size=64x48:rate=30:duration=2 \
    -f lavfi -i sine=frequency=440:duration=2 \
    -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest "$TMP/withaudio.mp4"
ffmpeg -y -loglevel error -f lavfi -i testsrc=size=64x48:rate=30:duration=1 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/silent.mp4"

# --- Test 1: a 2s clip samples to 60 frames at 30fps ---
cat > "$TMP/probe.mac" <<'EOF'
edit {
    clip "withaudio.mp4"
} => "probe.mp4";
EOF
probe_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/probe.mac" 2>&1 || true)"
if [ "$(probe "$TMP/probe.mp4" stream=nb_frames 2>/dev/null | head -1)" = "nb_frames=60" ]; then
    ok "2s clip samples to 60 frames at 30fps"
else
    fail "2s clip samples to 60 frames at 30fps" "$probe_err"
fi

# --- Test 2: a trim produces fewer frames ---
cat > "$TMP/trim.mac" <<'EOF'
edit {
    clip "withaudio.mp4" 500ms..1s
} => "trim.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/trim.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/trim.mp4" stream=nb_frames | head -1)" = "nb_frames=15" ]; then
    ok "500ms..1s trim samples to 15 frames"
else
    fail "500ms..1s trim samples to 15 frames" "$(probe "$TMP/trim.mp4" stream=nb_frames 2>&1 || echo "encode failed")"
fi

# --- Test 3: a clip with no audio track produces no audio track ---
cat > "$TMP/silent.mac" <<'EOF'
edit {
    clip "silent.mp4"
} => "quiet.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/silent.mac" >/dev/null 2>&1 \
   && ! probe "$TMP/quiet.mp4" stream=codec_type | grep -q "codec_type=audio"; then
    ok "silent clip stays silent"
else
    fail "silent clip stays silent" "an audio stream appeared"
fi

# --- Test 4a: --plan frame count and duration match the real encode on a
# fractional (non-frame-aligned) trim. Before the ceil + -frames:v fix, --plan
# used llround and disagreed with ffmpeg's ceil by a frame here (plan 30 / enc
# 31 for a 1016ms trim). ---
cat > "$TMP/frac.mac" <<'EOF'
edit {
    clip "withaudio.mp4" 0ms..1016ms
} => "frac.mp4";
EOF
plan_frames="$(MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/frac.mac" 2>/dev/null \
    | grep -oE '"frames":[0-9]+' | grep -oE '[0-9]+' | head -1)"
MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/frac.mac" >/dev/null 2>&1 || true
enc_frames="$(probe "$TMP/frac.mp4" stream=nb_frames | grep -oE '[0-9]+' | head -1)"
if [ -n "$plan_frames" ] && [ "$plan_frames" = "$enc_frames" ] && [ "$plan_frames" = "31" ]; then
    ok "--plan frame count matches the encode on a fractional trim (both 31)"
else
    fail "--plan frame count matches the encode on a fractional trim" \
        "plan=$plan_frames encode=$enc_frames (expected both 31)"
fi

# --- Test 4b: a clip larger than 4096 on a side is clamped, not decoded at
# native size. Before the scale-filter fix a 5000-wide clip produced a
# 5000-wide mp4 and unbounded resident memory. ---
ffmpeg -y -loglevel error -f lavfi -i color=c=red:s=5000x64:d=0.2:r=30 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/wide.mp4"
cat > "$TMP/wide.mac" <<'EOF'
edit {
    clip "wide.mp4"
} => "wide_out.mp4";
EOF
MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/wide.mac" >/dev/null 2>&1 || true
wide_w="$(probe "$TMP/wide_out.mp4" stream=width | grep -oE '[0-9]+' | head -1)"
if [ -n "$wide_w" ] && [ "$wide_w" -le 4096 ]; then
    ok "oversized clip clamped to <= 4096 wide (got $wide_w)"
else
    fail "oversized clip clamped to <= 4096 wide" "output width $wide_w exceeds 4096"
fi

# --- Test 4c: a clip within the frame cap but over the resident-memory cap is
# rejected with a clear error instead of OOM-crashing. A 4096x4096 3s clip is 90
# frames (under 9000) but ~5.7GB resident (over the 4GiB cap). ---
ffmpeg -y -loglevel error -f lavfi -i color=c=blue:s=4096x4096:d=3:r=30 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/huge.mp4"
cat > "$TMP/huge.mac" <<'EOF'
edit {
    clip "huge.mp4"
} => "huge_out.mp4";
EOF
huge_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/huge.mac" 2>&1 || true)"
if echo "$huge_err" | grep -q "of frames in memory" && [ ! -f "$TMP/huge_out.mp4" ]; then
    ok "clip over the resident-memory cap errors clearly instead of OOM"
else
    fail "clip over the resident-memory cap errors clearly instead of OOM" "$huge_err"
fi

# --- Test 4: a clip path is never handed to a shell ---
cat > "$TMP/inject.mac" <<'EOF'
edit {
    clip "pwn; touch INJECTED #.mp4"
} => "inject.mp4";
EOF
( cd "$TMP" && MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/inject.mac" >/dev/null 2>&1 || true )
if [ ! -f "$TMP/INJECTED" ]; then
    ok "shell metacharacters in a clip path not executed"
else
    fail "shell metacharacters in a clip path not executed" "command injection succeeded"
fi

done_and_exit
