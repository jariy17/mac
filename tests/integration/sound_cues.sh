#!/bin/bash
# Test sound cues end to end: a real audio stream in the MP4, cue offsets,
# sound-driven durations, and the resolution forms. The encode checks skip
# when ffmpeg/ffprobe are absent; the resolve-time checks always run.
set -euo pipefail

MAC="$1"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/mac-sound-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "  PASS  $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL  $1: $2"; }

# --- Test 1: a symlink out of the script dir is rejected (canonical guard) ---
# A bare '..' check would miss this - the resolved path has no '..' in it.
mkdir -p "$TMP/outside" "$TMP/script"
cp "$(dirname "$MAC")/assets/sounds/ding.wav" "$TMP/outside/secret.wav"
ln -s "$TMP/outside" "$TMP/script/link"
cat > "$TMP/script/escape.mac" <<'EOF'
gif { @dark 32x32 "a" : 200ms sound "link/secret.wav"  @blank 32x32 "b" : 200ms } => "escape.mp4";
EOF
escape_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/script/escape.mac" 2>&1 || true)"
if echo "$escape_err" | grep -qF "file not found" && [ ! -f "$TMP/escape.mp4" ]; then
    ok "symlink escaping the script dir is rejected"
else
    fail "symlink escaping the script dir is rejected" "$escape_err"
fi

# Everything below needs a real encoder.
if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
    echo "  SKIP  sound cue encode tests (ffmpeg/ffprobe not installed)"
    echo ""
    echo "  Sound cues: $PASS passed, $FAIL failed"
    [ "$FAIL" -eq 0 ]
    exit
fi

probe() { ffprobe -v error -show_entries "$2" -of default=nw=1 "$1"; }
duration() { ffprobe -v error -show_entries format=duration -of csv=p=0 "$1"; }

# --- Test 2: cues produce BOTH a video and an audio stream ---
cat > "$TMP/cues.mac" <<'EOF'
gif {
    @dark 96x96 "step one" : 1s  sound ding
    --- slideLeft 300ms easeOut sound whoosh ---
    @blank 96x96 "step two" : 1s
    --- zoom 400ms bounce ---
    @dark 96x96 "done" : 1s  sound chime
} => "steps.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/cues.mac" >/dev/null 2>&1; then
    streams="$(probe "$TMP/steps.mp4" stream=codec_type,codec_name)"
    if [ "$streams" = "codec_name=h264
codec_type=video
codec_name=aac
codec_type=audio" ]; then
        ok "sound cues produce a video AND an audio stream"
    else
        fail "sound cues produce a video AND an audio stream" "$streams"
    fi
else
    fail "sound cues produce a video AND an audio stream" "encode failed"
fi

# --- Test 3: a sound-driven frame hold sets the output length ---
# riser is 1.2s, so 'sound riser' + 500ms = 1.7s. An ignored cue duration
# would give the 2000ms default hold + 500ms = 2.5s instead.
riser_dur="$(duration "$(dirname "$MAC")/assets/sounds/riser.wav")"
cat > "$TMP/driven.mac" <<'EOF'
gif {
    @dark 64x64 "narrated" : sound riser
    @blank 64x64 "after" : 500ms
} => "driven.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/driven.mac" >/dev/null 2>&1; then
    got="$(duration "$TMP/driven.mp4")"
    if [ "$riser_dur" = "1.200000" ] && [ "$got" = "1.700000" ]; then
        ok "sound-driven hold sets the output length (1.2s bite + 0.5s = 1.7s)"
    else
        fail "sound-driven hold sets the output length" "bite=$riser_dur video=$got"
    fi
else
    fail "sound-driven hold sets the output length" "encode failed"
fi

# --- Test 4: a shorter bite gives a shorter video (the duration is really read) ---
cat > "$TMP/driven2.mac" <<'EOF'
gif {
    @dark 64x64 "tick" : sound click
    @blank 64x64 "after" : 500ms
} => "driven2.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/driven2.mac" >/dev/null 2>&1; then
    short="$(duration "$TMP/driven2.mp4")"
    if [ "$short" = "0.566667" ]; then
        ok "a shorter bite gives a shorter video (0.06s click)"
    else
        fail "a shorter bite gives a shorter video" "$short"
    fi
else
    fail "a shorter bite gives a shorter video" "encode failed"
fi

# --- Test 5: quoted script-relative and dotted custom bites both resolve ---
mkdir -p "$TMP/proj/audio" "$TMP/proj/assets/sounds/acme"
cp "$(dirname "$MAC")/assets/sounds/chime.wav" "$TMP/proj/audio/fanfare.wav"
cp "$(dirname "$MAC")/assets/sounds/ding.wav" "$TMP/proj/assets/sounds/acme/jingle.wav"
cat > "$TMP/proj/custom.mac" <<'EOF'
gif {
    @dark 64x64 "ours" : 500ms  sound "audio/fanfare.wav"
    @blank 64x64 "theirs" : 500ms  sound acme.jingle
} => "custom.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/proj/custom.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/custom.mp4" stream=codec_type)" = "codec_type=video
codec_type=audio" ]; then
    ok "quoted path and dotted custom bite both resolve"
else
    fail "quoted path and dotted custom bite both resolve" "resolve or encode failed"
fi

# --- Test 6: .gif with cues warns and still writes a real GIF ---
cat > "$TMP/warn.mac" <<'EOF'
gif { @dark 64x64 "a" : 300ms sound ding  @blank 64x64 "b" : 300ms sound chime } => "warn.gif";
EOF
warn_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/warn.mac" 2>&1)"
if echo "$warn_err" | grep -qF "2 sound cues ignored - GIF cannot carry audio. Save as .mp4 to keep them." \
   && head -c 6 "$TMP/warn.gif" | grep -q "GIF89a"; then
    ok "gif with cues warns and still succeeds"
else
    fail "gif with cues warns and still succeeds" "$warn_err"
fi

# --- Test 7: a long bite as a duration is clamped, with a warning ---
# 30s of silence is well past MAX_SOUND_DRIVEN_MS (10s).
ffmpeg -y -v error -f lavfi -i "anullsrc=r=22050:cl=mono" -t 30 -c:a pcm_s16le "$TMP/proj/audio/long.wav"
cat > "$TMP/proj/clamp.mac" <<'EOF'
gif {
    @dark 32x32 "long" : sound "audio/long.wav"
    @blank 32x32 "b" : 200ms
} => "clamp.mp4";
EOF
clamp_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/proj/clamp.mac" 2>&1)"
# The VIDEO stream is what the clamp bounds: 10s hold + 200ms = 10.2s. The
# container runs the full 30s because the cue itself is not clipped, which is
# the documented behavior.
clamped="$(ffprobe -v error -select_streams v:0 -show_entries stream=duration \
    -of csv=p=0 "$TMP/clamp.mp4" 2>/dev/null || echo none)"
if echo "$clamp_err" | grep -qF "clamped to 10s" && [ "$clamped" = "10.200000" ]; then
    ok "a 30s bite as a duration is clamped to 10s with a warning"
else
    fail "a 30s bite as a duration is clamped to 10s with a warning" "$clamp_err duration=$clamped"
fi

# --- Test 8: an undecodable bite errors rather than rendering silently ---
printf 'not audio at all' > "$TMP/proj/audio/broken.wav"
cat > "$TMP/proj/broken.mac" <<'EOF'
gif {
    @dark 32x32 "a" : sound "audio/broken.wav"
    @blank 32x32 "b" : 200ms
} => "broken.mp4";
EOF
broken_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/proj/broken.mac" 2>&1 || true)"
if echo "$broken_err" | grep -qF "could not read the duration of" && [ ! -f "$TMP/broken.mp4" ]; then
    ok "an undecodable bite errors instead of guessing a duration"
else
    fail "an undecodable bite errors instead of guessing a duration" "$broken_err"
fi

# --- Test 9: cue offsets follow the frames, not the declaration order ---
# Three 1s frames each cueing click: audio energy must appear near 0s, 1s, 2s
# and drop between them. Sampled as RMS over 0.5s windows. AAC never decodes to
# true silence, so the check is a level gap rather than -inf: the clicks land
# around -34 dB and the gaps around -78 dB.
cat > "$TMP/offsets.mac" <<'EOF'
gif {
    @dark 64x64 "1" : 1s  sound click
    @dark 64x64 "2" : 1s  sound click
    @dark 64x64 "3" : 1s  sound click
} => "offsets.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/offsets.mac" >/dev/null 2>&1; then
    # One RMS reading per 0.5s window; windows 0, 2, 4 hold the clicks.
    readarray -t rms < <(ffmpeg -v error -i "$TMP/offsets.mp4" \
        -af "aresample=8000,asetnsamples=4000,astats=metadata=1:reset=1,ametadata=print:key=lavfi.astats.Overall.RMS_level:file=-" \
        -f null - 2>/dev/null | grep -o '=-\?[0-9.]*\|=-inf' | tr -d '=')
    # Louder than -50 dB is a click; below it is a gap.
    loud() { awk -v v="${rms[$1]:--inf}" 'BEGIN{exit !(v != "-inf" && v+0 > -50)}'; }
    quiet() { awk -v v="${rms[$1]:-0}" 'BEGIN{exit !(v == "-inf" || v+0 < -50)}'; }
    if loud 0 && quiet 1 && loud 2 && quiet 3 && loud 4; then
        ok "cue offsets land at their frame starts (0s, 1s, 2s)"
    else
        fail "cue offsets land at their frame starts (0s, 1s, 2s)" "windows: ${rms[*]:-empty}"
    fi
else
    fail "cue offsets land at their frame starts (0s, 1s, 2s)" "encode failed"
fi

echo ""
echo "  Sound cues: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
