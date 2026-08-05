#!/bin/bash
# Test --plan: no output written, and its numbers match what a real encode makes.
set -euo pipefail

MAC="$1"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/mac-plan-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "  PASS  $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL  $1: $2"; }

# --- Test 1: --plan writes nothing, even for a script that would save ---
cat > "$TMP/t1.mac" <<'EOF'
gif {
    @blank 480x480 "one" : 500ms
    --- crossfade 300ms ---
    @blank 480x480 "two" : 800ms
} => "planned.gif";
@blank "still" => "planned.png";
EOF
MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/t1.mac" > "$TMP/t1.json" 2>/dev/null
if [ -f "$TMP/planned.gif" ] || [ -f "$TMP/planned.png" ]; then
    fail "--plan writes no files" "an output file was created"
else
    ok "--plan writes no files"
fi

# --- Test 2: planned frames and duration match the real GIF encode ---
# Read the GIF's own Graphic Control Extension delays rather than trusting the
# planner twice. Drift between the plan and the encode is the failure that
# matters, and it is invisible from --plan alone.
MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t1.mac" >/dev/null 2>&1
if python3 - "$TMP/t1.json" "$TMP/planned.gif" <<'PY'
import json, sys
plan = json.load(open(sys.argv[1]))
out = next(o for o in plan["outputs"] if o["path"] == "planned.gif")
data = open(sys.argv[2], "rb").read()
delays, i = [], 0
while True:
    i = data.find(b"\x21\xf9\x04", i)
    if i < 0:
        break
    delays.append(data[i + 4] | (data[i + 5] << 8))
    i += 1
actual_frames, actual_ms = len(delays), sum(delays) * 10
if out["frames"] != actual_frames:
    sys.exit(f"planned {out['frames']} frames, encoded {actual_frames}")
if out["durationMs"] != actual_ms:
    sys.exit(f"planned {out['durationMs']}ms, encoded {actual_ms}ms")
PY
then
    ok "planned GIF frames and duration match the encode"
else
    fail "planned GIF frames and duration match the encode" "see above"
fi

# --- Test 3: planned MP4 frame count matches the real encode ---
# Needs ffmpeg. Skipped rather than failed where it is absent, since CI runners
# do not install it and this file must stay green there.
if command -v ffmpeg >/dev/null 2>&1 && command -v ffprobe >/dev/null 2>&1; then
    cat > "$TMP/t3.mac" <<'EOF'
gif {
    @blank 480x480 "one" : 500ms
    --- wipe 300ms ---
    @blank 480x480 "two" : 800ms
} => "planned.mp4";
EOF
    MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/t3.mac" > "$TMP/t3.json" 2>/dev/null
    MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t3.mac" >/dev/null 2>&1
    ACTUAL="$(ffprobe -v error -count_frames -select_streams v \
        -show_entries stream=nb_read_frames -of csv=p=0 "$TMP/planned.mp4")"
    PLANNED="$(python3 -c "
import json, sys
plan = json.load(open('$TMP/t3.json'))
print(next(o for o in plan['outputs'] if o['path'] == 'planned.mp4')['frames'])
")"
    if [ "$PLANNED" = "$ACTUAL" ]; then
        ok "planned MP4 frame count matches the encode ($ACTUAL frames)"
    else
        fail "planned MP4 frame count matches the encode" "planned $PLANNED, encoded $ACTUAL"
    fi

    # --- Test 3b: same check on timing where the closed form disagrees ---
    # durationMs * fps / 1000 truncates and ignores the one-frame minimum, so it
    # matched test 3 by luck. This step stream plans 105 that way and encodes
    # 106, which is why --plan counts repeats with VideoEncoder::repeatFor.
    cat > "$TMP/t3b.mac" <<'EOF'
gif {
    @blank 480x480 "three" : 600ms
    --- crossfade 300ms easeOut ---
    @blank 480x480 "two" : 600ms
    --- crossfade 300ms easeOut ---
    @blank 480x480 "one" : 600ms
    --- zoom 400ms bounce ---
    @blank 480x480 "go" : 1s
} => "drifty.mp4";
EOF
    MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/t3b.mac" > "$TMP/t3b.json" 2>/dev/null
    MAC_OUTPUT_DIR="$TMP" "$MAC" "$TMP/t3b.mac" >/dev/null 2>&1
    ACTUAL="$(ffprobe -v error -count_frames -select_streams v \
        -show_entries stream=nb_read_frames -of csv=p=0 "$TMP/drifty.mp4")"
    PLANNED="$(python3 -c "
import json
plan = json.load(open('$TMP/t3b.json'))
print(next(o for o in plan['outputs'] if o['path'] == 'drifty.mp4')['frames'])
")"
    if [ "$PLANNED" = "$ACTUAL" ]; then
        ok "planned MP4 frames match on drift-prone timing ($ACTUAL frames)"
    else
        fail "planned MP4 frames match on drift-prone timing" "planned $PLANNED, encoded $ACTUAL"
    fi
else
    echo "  SKIP  planned MP4 frame count (ffmpeg not installed)"
fi

# --- Test 4: a missing asset next to the script is reported ---
cat > "$TMP/t4.mac" <<'EOF'
gif {
    @"missing_here.png" "one" : 500ms sound not_a_real_bite
    @blank "two" : 500ms sound ding
} => "never.mp4";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/t4.mac" 2>/dev/null | python3 -c "
import json, sys
missing = json.load(sys.stdin)['assets']['missing']
assert 'missing_here.png' in missing, missing
assert 'sound not_a_real_bite' in missing, missing
assert 'sound ding' not in missing, missing
" && [ ! -f "$TMP/never.mp4" ]; then
    ok "missing image and sound assets reported, nothing written"
else
    fail "missing image and sound assets reported" "wrong missing set or a file was written"
fi

# --- Test 5: a resolvable script-relative asset is NOT reported missing ---
# planned.png was written by test 2's real run, so it is a genuine image sitting
# next to the script - exactly the case a false "missing" would break.
cp "$TMP/planned.png" "$TMP/present.png"
cat > "$TMP/t5.mac" <<'EOF'
@"present.png" "hi" => "t5.png";
EOF
if MAC_OUTPUT_DIR="$TMP" "$MAC" --plan "$TMP/t5.mac" 2>/dev/null | python3 -c "
import json, sys
missing = json.load(sys.stdin)['assets']['missing']
assert missing == [], missing
"; then
    ok "resolvable script-relative asset is not reported missing"
else
    fail "resolvable script-relative asset is not reported missing" "reported as missing"
fi

echo ""
echo "  Plan: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
