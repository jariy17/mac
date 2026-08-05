#!/bin/bash
# Test MP4 output: H.264 encode, odd-dimension padding, all save routes,
# and the ffmpeg-absent error. The encode checks skip when ffmpeg is not
# installed; the error-path checks always run.
set -euo pipefail

MAC="$1"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/mac-mp4-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "  PASS  $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL  $1: $2"; }

# --- Test 1: ffmpeg absent gives an actionable error, not a GIF ---
# An empty PATH dir guarantees execvp cannot find ffmpeg regardless of host.
mkdir -p "$TMP/nobin"
cat > "$TMP/absent.mac" <<'EOF'
gif { @dark 64x64 "a" : 100ms  @blank 64x64 "b" : 100ms } => "absent.mp4";
EOF
absent_err="$(env PATH="$TMP/nobin" MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/absent.mac" 2>&1 || true)"
if echo "$absent_err" | grep -qF "MP4 output requires ffmpeg. Install it, or save as .gif instead." \
   && [ ! -f "$TMP/absent.mp4" ]; then
    ok "ffmpeg absent errors and writes nothing"
else
    fail "ffmpeg absent errors and writes nothing" "$absent_err"
fi

# Everything below needs a real encoder.
if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
    echo "  SKIP  mp4 encode tests (ffmpeg/ffprobe not installed)"
    echo ""
    echo "  MP4 output: $PASS passed, $FAIL failed"
    [ "$FAIL" -eq 0 ]
    exit
fi

# probe <file> <entries> -> one key=value per line
probe() { ffprobe -v error -show_entries "$2" -of default=nw=1 "$1"; }

# --- Test 2: gif block to H.264 with the declared duration ---
cat > "$TMP/t2.mac" <<'EOF'
gif loop {
    @dark 480x480 "3" : 500ms
    @dark 480x480 "2" : 500ms
    @dark 480x480 "GO!" : 1s
} => "countdown.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t2.mac" >/dev/null 2>&1 && [ -f "$TMP/countdown.mp4" ]; then
    info="$(probe "$TMP/countdown.mp4" stream=codec_name,width,height,nb_frames)"
    # 500 + 500 + 1000 ms at 30fps = 60 frames
    if [ "$info" = "codec_name=h264
width=480
height=480
nb_frames=60" ]; then
        ok "gif block encodes to 480x480 h264, 60 frames"
    else
        fail "gif block encodes to 480x480 h264, 60 frames" "$info"
    fi
else
    fail "gif block encodes to 480x480 h264, 60 frames" "encode failed"
fi

# --- Test 3: odd dimensions padded to even (yuv420p requirement) ---
cat > "$TMP/t3.mac" <<'EOF'
gif { @dark 481x481 "odd" : 400ms  @blank 481x481 "sizes" : 400ms } => "odd.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t3.mac" >/dev/null 2>&1 && [ -f "$TMP/odd.mp4" ]; then
    dims="$(probe "$TMP/odd.mp4" stream=width,height)"
    if [ "$dims" = "width=482
height=482" ]; then
        ok "odd 481x481 padded to 482x482"
    else
        fail "odd 481x481 padded to 482x482" "$dims"
    fi
else
    fail "odd 481x481 padded to 482x482" "encode failed"
fi

# --- Test 4: transitions (MacTimeline path) also encode ---
cat > "$TMP/t4.mac" <<'EOF'
gif {
    @dark 200x200 "A" : 500ms
    --- crossfade 400ms easeInOut ---
    @blank 200x200 "B" : 500ms
} => "trans.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t4.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/trans.mp4" stream=codec_name)" = "codec_name=h264" ]; then
    ok "transition timeline encodes to h264"
else
    fail "transition timeline encodes to h264" "encode failed"
fi

# --- Test 5: .save() method and |> save() reach the encoder too ---
cat > "$TMP/t5.mac" <<'EOF'
val g = gif { @dark 100x100 "x" : 300ms  @blank 100x100 "y" : 300ms };
g.save("route_method.mp4");
g |> save("route_pipe.mp4");
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t5.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/route_method.mp4" stream=codec_name)" = "codec_name=h264" ] \
   && [ "$(probe "$TMP/route_pipe.mp4" stream=codec_name)" = "codec_name=h264" ]; then
    ok "Gif.save() and |> save() route to the encoder"
else
    fail "Gif.save() and |> save() route to the encoder" "one route did not produce h264"
fi

# --- Test 6: .gif still produces a GIF (no format drift) ---
cat > "$TMP/t6.mac" <<'EOF'
gif { @dark 64x64 "a" : 100ms  @blank 64x64 "b" : 100ms } => "still_gif.gif";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t6.mac" >/dev/null 2>&1 \
   && head -c 6 "$TMP/still_gif.gif" | grep -q "GIF89a"; then
    ok "gif output unchanged"
else
    fail "gif output unchanged" "not a GIF89a file"
fi

# --- Test 7: output path is never handed to a shell ---
cat > "$TMP/t7.mac" <<'EOF'
gif { @dark 64x64 "a" : 100ms  @blank 64x64 "b" : 100ms } => "pwn; touch INJECTED #.mp4";
EOF
( cd "$TMP" && MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t7.mac" >/dev/null 2>&1 || true )
if [ ! -f "$TMP/INJECTED" ]; then
    ok "shell metacharacters in output path not executed"
else
    fail "shell metacharacters in output path not executed" "command injection succeeded"
fi

echo ""
echo "  MP4 output: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
