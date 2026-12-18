#!/bin/bash
# Runs the probe against a real v4l2loopback device: an app that only looks at
# the camera must not count as use, one that streams must, and it must end.
# Needs the module loaded as linux.yml does it, and v4l2-ctl.
set -euo pipefail
probe="$1"
log="$(mktemp)"
trap 'rm -f "$log"' EXIT

"$probe" 14 > "$log" &
probe_pid=$!
sleep 2
device="$(sed -n 's/^device  *//p' "$log")"
[ -n "$device" ] || { cat "$log"; echo "FAIL: the probe found no device"; exit 1; }

echo "== listing"
v4l2-ctl -d "$device" --info | grep -E 'Card type|Video Capture' || true
v4l2-ctl -d "$device" --list-formats-ext
sleep 2
if grep -q "IN USE" "$log"; then cat "$log"; echo "FAIL: listing the camera counted as use"; exit 1; fi

echo "== streaming"
timeout 20 v4l2-ctl -d "$device" --stream-mmap --stream-count=90 --stream-to=/dev/null
wait "$probe_pid"
cat "$log"
grep -q "IN USE" "$log" || { echo "FAIL: streaming was not noticed"; exit 1; }
grep -q "AT REST" "$log" || { echo "FAIL: the end was not noticed"; exit 1; }
echo "passed"
