#!/bin/bash
# Runs the probe against a real v4l2loopback device: an app that only looks at
# the camera must not count as use, one that streams must, and it must end.
# Needs the module loaded as load_loopback.sh does it, and v4l2-ctl. On a
# failure the probe's output becomes an annotation of the run, which can be
# read without signing in.
set -uo pipefail
probe="$1"
log="$(mktemp)"
reader="$(mktemp)"
frames="$(mktemp)"
trap 'rm -f "$log" "$reader" "$frames"' EXIT

fail() {
    cat "$log" "$reader"
    echo "::error title=$1::$(cat "$log" <(echo "READER:") "$reader" | tail -c 3000 | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}')"
    exit 1
}

# One that is killed outright, like a crash, and one that ends by itself must
# both leave the device usable for the next.
"$probe" 10 > "$log" &
sleep 1
kill -9 $! || fail "the first start failed"
wait $! 2> /dev/null
"$probe" 1 > "$log" || fail "the start after a crash failed"
"$probe" 1 > "$log" || fail "the start after an ordinary end failed"

"$probe" 15 > "$log" &
probe_pid=$!
sleep 2
device="$(sed -n 's/^device  *//p' "$log")"
[ -n "$device" ] || fail "the probe found no device"

v4l2-ctl -d "$device" --info --list-formats-ext > "$reader" 2>&1 || fail "the camera cannot be listed"
grep -q "Video Capture" "$reader" || fail "apps do not see it as a camera"
grep -q "NV12" "$reader" || fail "the format is not offered"
sleep 2
grep -q "IN USE" "$log" && fail "listing the camera counted as use"

"$(dirname "$probe")/held-frame-test" "$device" > "$reader" 2>&1 || fail "a picture changed while an app was reading it"
cat "$reader"

# The second reader asks for two buffers only, which changes how the driver
# numbers them (see Loopback::Write).
for buffers in 4 2; do
    timeout 8 v4l2-ctl -d "$device" --stream-mmap="$buffers" --stream-count=90 --stream-to="$frames" > "$reader" 2>&1 ||
        fail "the picture cannot be read"
    python3 "$(dirname "$0")/check_frames.py" "$frames" > "$reader" || fail "bad frames with $buffers buffers"
    cat "$reader"
done
wait "$probe_pid" || fail "the probe failed"
grep -q "IN USE" "$log" || fail "streaming was not noticed"
grep -q "AT REST" "$log" || fail "the end was not noticed"
cat "$log"
# Not a failure: the probe's own words, for anyone reading the run.
echo "::notice title=probe::$(tail -c 3000 "$log" | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}')"
