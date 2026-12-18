#!/bin/bash
# For linux.yml only: sets up the camera device on GitHub's machine with the
# same script as in the VM. On a failure the reason becomes an annotation of
# the run, which can be read without signing in.
set -uo pipefail
log="$(mktemp)"

fail() {
    echo "::error title=$1::$(uname -r): $(tail -n 15 "$log" | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}')"
    cat "$log"
    exit 1
}

kernel="$(uname -r)"
sudo apt-get update -q > "$log" 2>&1 || fail "apt-get update"
# Only cloud kernels keep videodev, which the driver needs, in a package of its own.
sudo apt-get install -q -y "linux-modules-extra-$kernel" > "$log" 2>&1 || echo "no extra modules for $kernel"
sudo apt-get install -q -y v4l-utils > "$log" 2>&1 || fail "v4l-utils"

# The whole way once: install, remove, install.
sudo bash linux/probe-setup.sh > "$log" 2>&1 || fail "setup"
sudo bash linux/probe-setup.sh remove > "$log" 2>&1 || fail "remove"
[ ! -e /dev/video0 ] && [ ! -e /etc/modprobe.d/camera-tunnel.conf ] || fail "something was left behind"
sudo bash linux/probe-setup.sh > "$log" 2>&1 || fail "setup again"
cat "$log"

sudo chmod a+rw /dev/video*  # in the VM the signed-in user has these rights already
echo "::notice title=driver::kernel $kernel, $(modinfo -F filename v4l2loopback)"
