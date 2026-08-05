#!/bin/bash
# Test the edit block end to end: a clip's audio survives to the output, the
# output duration matches the footage rather than drifting, a trim shortens it,
# a caption actually changes pixels, the source-frame cap refuses rather than
# truncates, and --plan agrees with the encode.
#
# The drift check is the point of the exact durations below. A clip frame lasts
# 33.333ms, and a flat integer hold per frame loses time on every one - planSteps
# quantizes to centiseconds, so 33ms becomes 30ms and a 3s clip plans as 2.7s.
# Tests 4 and 5 assert that to the millisecond; loosening either hides the bug
# they exist to catch.
set -euo pipefail

MAC="$1"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/mac-edit-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "  PASS  $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL  $1: $2"; }

done_and_exit() {
    echo ""
    echo "  Edit blocks: $PASS passed, $FAIL failed"
    [ "$FAIL" -eq 0 ]
    exit
}

# Everything here needs a real encoder and decoder - including the
# ffmpeg-absent check, whose fixture ffmpeg has to generate first.
if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
    echo "  SKIP  edit block tests (ffmpeg/ffprobe not installed)"
    done_and_exit
fi

# probe <file> <entries> -> one key=value per line
probe() { ffprobe -v error -show_entries "$2" -of default=nw=1 "$1"; }
# frames <file> -> the video stream's frame count, bare
frames() { ffprobe -v error -select_streams v -show_entries stream=nb_frames \
    -of csv=p=0 "$1"; }
# planned <script> -> the frame count --plan reports for the single output
planned() { "$MAC" --plan "$1" | tr ',' '\n' | sed -n 's/.*"frames":\([0-9]*\).*/\1/p'; }
# plannedMs <script> -> the duration --plan reports for the single output
plannedMs() { "$MAC" --plan "$1" | tr ',' '\n' | sed -n 's/.*"durationMs":\([0-9]*\).*/\1/p'; }

# Fixtures are generated, not committed: three seconds of 30fps testsrc with a
# sine track, and two seconds with no audio stream at all.
ffmpeg -y -loglevel error -f lavfi -i testsrc=size=320x240:rate=30:duration=3 \
    -f lavfi -i sine=frequency=440:duration=3 \
    -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest "$TMP/audio.mp4"
ffmpeg -y -loglevel error -f lavfi -i testsrc=size=320x240:rate=30:duration=2 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/silent.mp4"

# --- Test 1: ffmpeg absent gives an actionable error, not a broken file ---
# An empty PATH dir guarantees execvp cannot find ffmpeg regardless of host.
mkdir -p "$TMP/nobin"
cat > "$TMP/absent.mac" <<'EOF'
edit { clip "audio.mp4" } => "absent.mp4";
EOF
absent_err="$(env PATH="$TMP/nobin" MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/absent.mac" 2>&1 || true)"
if echo "$absent_err" | grep -q "requires ffmpeg" && [ ! -f "$TMP/absent.mp4" ]; then
    ok "ffmpeg absent errors and writes nothing"
else
    fail "ffmpeg absent errors and writes nothing" "$absent_err"
fi

# --- Test 2: a clip's video AND audio both reach the output, at full length ---
cat > "$TMP/full.mac" <<'EOF'
edit { clip "audio.mp4" } => "full.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/full.mac" >/dev/null 2>&1 && [ -f "$TMP/full.mp4" ]; then
    codecs="$(probe "$TMP/full.mp4" stream=codec_name | sort | tr '\n' ' ')"
    # 3s of 30fps footage is 90 frames, one per sampled frame.
    if [ "$codecs" = "codec_name=aac codec_name=h264 " ] && [ "$(frames "$TMP/full.mp4")" = "90" ]; then
        ok "3s clip keeps h264 video and aac audio over exactly 90 frames"
    else
        fail "3s clip keeps h264 video and aac audio over exactly 90 frames" \
            "codecs=[$codecs] frames=$(frames "$TMP/full.mp4")"
    fi
else
    fail "3s clip keeps h264 video and aac audio over exactly 90 frames" "encode failed"
fi

# --- Test 3: the encoded duration matches the footage ---
if [ -f "$TMP/full.mp4" ]; then
    vdur="$(ffprobe -v error -select_streams v -show_entries stream=duration \
        -of csv=p=0 "$TMP/full.mp4")"
    if awk -v d="$vdur" 'BEGIN { exit !(d > 2.99 && d < 3.01) }'; then
        ok "encoded video stream is 3.000s +/- 10ms"
    else
        fail "encoded video stream is 3.000s +/- 10ms" \
            "video stream duration=$vdur, expected ~3.000"
    fi
else
    fail "encoded video stream is 3.000s +/- 10ms" "no output"
fi

# --- Test 4: the timeline itself does not drift short ---
# This is the per-frame rounding check, and it is asserted on the TIMELINE
# duration rather than the mp4's, because VideoEncoder::repeatFor's one-frame
# minimum papers over the drift on the way out: a short timeline still fills 90
# slots at 30fps, so the mp4 frame count looks right while the timeline is not.
# --plan reports the raw planSteps total, so this is where a naive 1000/fps
# hold shows up. Measured: it plans 2700ms, because planSteps quantizes a hold
# to centiseconds and 33ms truncates to 3cs, losing 3.3ms on every frame.
planms="$(plannedMs "$TMP/full.mac")"
if [ "$planms" = "3000" ]; then
    ok "90 clip frames plan to exactly 3000ms (no per-frame rounding drift)"
else
    fail "90 clip frames plan to exactly 3000ms (no per-frame rounding drift)" \
        "planned $planms ms, expected 3000 (a flat 1000/fps hold plans 2700)"
fi

# --- Test 5: the same holds drive GIF frame delays ---
# A GIF carries its delay per frame, so the drift is directly readable in the
# output file rather than inferred: the delays must total 200 centiseconds over
# 60 frames. A flat 1000/fps hold gives 180.
cat > "$TMP/asgif.mac" <<'EOF'
edit { clip "silent.mp4" } => "asgif.gif";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/asgif.mac" >/dev/null 2>&1 \
   && [ -f "$TMP/asgif.gif" ]; then
    # Graphic Control Extension blocks are 21 F9 04 <flags> <delay lo> <delay hi>
    total_cs="$(python3 -c "
import sys
d = open(sys.argv[1], 'rb').read()
delays = [d[i+4] | (d[i+5] << 8) for i in range(len(d) - 6)
          if d[i] == 0x21 and d[i+1] == 0xF9 and d[i+2] == 4]
print(len(delays), sum(delays))
" "$TMP/asgif.gif")"
    # 2s of 30fps footage: 60 frames totalling 200cs.
    if [ "$total_cs" = "60 200" ]; then
        ok "60 clip frames give GIF delays totalling exactly 2.00s"
    else
        fail "60 clip frames give GIF delays totalling exactly 2.00s" \
            "got '<frames> <centiseconds>' = '$total_cs', expected '60 200'"
    fi
else
    fail "60 clip frames give GIF delays totalling exactly 2.00s" "gif encode failed"
fi

# --- Test 6: a trim yields exactly the shorter length ---
cat > "$TMP/trim.mac" <<'EOF'
edit { clip "audio.mp4" trim 500ms..2s } => "trim.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/trim.mac" >/dev/null 2>&1; then
    tdur="$(ffprobe -v error -select_streams v -show_entries stream=duration \
        -of csv=p=0 "$TMP/trim.mp4")"
    # 500ms..2s is 1.5s = 45 frames.
    if [ "$(frames "$TMP/trim.mp4")" = "45" ] \
       && awk -v d="$tdur" 'BEGIN { exit !(d > 1.49 && d < 1.51) }'; then
        ok "500ms..2s trim is 45 frames and 1.500s"
    else
        fail "500ms..2s trim is 45 frames and 1.500s" \
            "frames=$(frames "$TMP/trim.mp4") duration=$tdur"
    fi
else
    fail "500ms..2s trim is 45 frames and 1.500s" "encode failed"
fi

# --- Test 7: 'trim' is optional, both spellings agree ---
cat > "$TMP/bare.mac" <<'EOF'
edit { clip "audio.mp4" 500ms..2s } => "bare.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/bare.mac" >/dev/null 2>&1 \
   && [ "$(frames "$TMP/bare.mp4")" = "45" ]; then
    ok "the bare range form matches 'trim <range>'"
else
    fail "the bare range form matches 'trim <range>'" "$(frames "$TMP/bare.mp4" 2>&1 || echo none)"
fi

# --- Test 8: a clip with no audio track produces no audio track ---
cat > "$TMP/quiet.mac" <<'EOF'
edit { clip "silent.mp4" } => "quiet.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/quiet.mac" >/dev/null 2>&1 \
   && [ "$(frames "$TMP/quiet.mp4")" = "60" ] \
   && ! probe "$TMP/quiet.mp4" stream=codec_type | grep -q "codec_type=audio"; then
    ok "silent clip renders 60 frames with no audio stream"
else
    fail "silent clip renders 60 frames with no audio stream" \
        "frames=$(frames "$TMP/quiet.mp4" 2>&1 || echo none)"
fi

# --- Test 9: a caption changes the pixels ---
# Not pixel-exact, just proof the text was drawn: the same render with and
# without a caption must differ. Identical bytes would mean a silent no-op.
cat > "$TMP/cap.mac" <<'EOF'
edit { clip "silent.mp4" 0ms..500ms caption "burned in" } => "cap.mp4";
EOF
cat > "$TMP/nocap.mac" <<'EOF'
edit { clip "silent.mp4" 0ms..500ms } => "nocap.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/cap.mac" >/dev/null 2>&1 \
   && MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/nocap.mac" >/dev/null 2>&1 \
   && ! cmp -s "$TMP/cap.mp4" "$TMP/nocap.mp4" \
   && [ "$(frames "$TMP/cap.mp4")" = "$(frames "$TMP/nocap.mp4")" ]; then
    ok "caption alters the frames without changing the frame count"
else
    fail "caption alters the frames without changing the frame count" \
        "captioned and uncaptioned renders are byte-identical or differently sized"
fi

# --- Test 10: a standalone caption card renders, sized to the footage ---
cat > "$TMP/card.mac" <<'EOF'
edit {
    caption "the setup" : 1s
    clip "silent.mp4" 0ms..500ms
} => "card.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/card.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/card.mp4" stream=width,height | tr '\n' ' ')" = "width=320 height=240 " ] \
   && [ "$(frames "$TMP/card.mp4")" = "45" ]; then
    ok "caption card is sized to the clip and holds its declared 1s"
else
    fail "caption card is sized to the clip and holds its declared 1s" \
        "$(probe "$TMP/card.mp4" stream=width,height,nb_frames 2>&1 | tr '\n' ' ')"
fi

# --- Test 11: over the source-frame cap errors, never truncates ---
# 305 seconds at 30fps is 9150 frames against a 9000 ceiling. A tiny 32x32
# canvas keeps the fixture small and fast.
ffmpeg -y -loglevel error -f lavfi -i "color=c=black:s=32x32:r=1" -t 305 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/long.mp4"
cat > "$TMP/over.mac" <<'EOF'
edit { clip "long.mp4" } => "over.mp4";
EOF
over_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/over.mac" 2>&1 || true)"
if echo "$over_err" | grep -q "9150 frames" \
   && echo "$over_err" | grep -q "9000 frame limit" \
   && [ ! -f "$TMP/over.mp4" ]; then
    ok "over the 9000 frame cap errors with the real counts and writes nothing"
else
    fail "over the 9000 frame cap errors with the real counts and writes nothing" "$over_err"
fi

# --- Test 11b: the cap is per block, not per clip ---
# Two clips that each fit but together do not. The message must name the block
# total against the real 9000 ceiling, not the leftover budget.
ffmpeg -y -loglevel error -f lavfi -i "color=c=black:s=32x32:r=1" -t 250 \
    -c:v libx264 -pix_fmt yuv420p "$TMP/mid.mp4"
cat > "$TMP/two.mac" <<'EOF'
edit { clip "mid.mp4"  clip "mid.mp4" } => "two.mp4";
EOF
two_err="$(MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/two.mac" 2>&1 || true)"
if echo "$two_err" | grep -q "at 15000 of a 9000 frame limit" && [ ! -f "$TMP/two.mp4" ]; then
    ok "the frame cap is enforced per block, naming the block total"
else
    fail "the frame cap is enforced per block, naming the block total" "$two_err"
fi

# --- Test 12: --plan agrees with every encode above, frame for frame ---
# The shared planSteps walk is the whole reason this can be asserted exactly.
plan_ok=1
plan_detail=""
for pair in "full.mac:full.mp4" "trim.mac:trim.mp4" "quiet.mac:quiet.mp4" "card.mac:card.mp4"; do
    script="${pair%%:*}"
    out="${pair##*:}"
    want="$(frames "$TMP/$out")"
    got="$(planned "$TMP/$script")"
    if [ "$want" != "$got" ]; then
        plan_ok=0
        plan_detail="$plan_detail $script: planned $got, encoded $want;"
    fi
done
if [ "$plan_ok" = "1" ]; then
    ok "--plan frame counts match the encodes exactly"
else
    fail "--plan frame counts match the encodes exactly" "$plan_detail"
fi

# --- Test 13: --plan renders nothing ---
# It must report on an edit block without decoding a frame or writing a file.
rm -f "$TMP/planonly.mp4"
cat > "$TMP/planonly.mac" <<'EOF'
edit { clip "audio.mp4" caption "not rendered" } => "planonly.mp4";
EOF
"$MAC" --plan "$TMP/planonly.mac" >/dev/null 2>&1
if [ ! -f "$TMP/planonly.mp4" ]; then
    ok "--plan on an edit block writes no output"
else
    fail "--plan on an edit block writes no output" "planonly.mp4 was created"
fi

# --- Test 14: a missing clip is a missing asset in --plan, not a crash ---
cat > "$TMP/missing.mac" <<'EOF'
edit { clip "nope.mp4" } => "missing.mp4";
EOF
if "$MAC" --plan "$TMP/missing.mac" 2>&1 | grep -q "clip nope.mp4"; then
    ok "--plan reports a missing clip as a missing asset"
else
    fail "--plan reports a missing clip as a missing asset" \
        "$("$MAC" --plan "$TMP/missing.mac" 2>&1)"
fi

# --- Test 15: a clip path is never handed to a shell ---
cat > "$TMP/inject.mac" <<'EOF'
edit { clip "pwn; touch INJECTED #.mp4" } => "inject.mp4";
EOF
( cd "$TMP" && MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/inject.mac" >/dev/null 2>&1 || true )
if [ ! -f "$TMP/INJECTED" ]; then
    ok "shell metacharacters in a clip path not executed"
else
    fail "shell metacharacters in a clip path not executed" "command injection succeeded"
fi

# --- Test 16: clips, stills and transitions coexist in one block ---
cat > "$TMP/mixed.mac" <<'EOF'
edit loop {
    clip "silent.mp4" 0ms..500ms
    --- crossfade 300ms easeInOut ---
    @dark 320x240 "a still frame" : 500ms
} => "mixed.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/mixed.mac" >/dev/null 2>&1 \
   && [ "$(probe "$TMP/mixed.mp4" stream=codec_name | head -1)" = "codec_name=h264" ] \
   && [ "$(frames "$TMP/mixed.mp4")" = "$(planned "$TMP/mixed.mac")" ]; then
    ok "clips, stills and a transition in one block, plan still agrees"
else
    fail "clips, stills and a transition in one block, plan still agrees" \
        "frames=$(frames "$TMP/mixed.mp4" 2>&1 || echo none) planned=$(planned "$TMP/mixed.mac")"
fi

done_and_exit
