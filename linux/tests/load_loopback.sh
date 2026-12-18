#!/bin/bash
# For linux.yml only: puts v4l2loopback on GitHub's machine, with the options
# the VM gets. On a failure the reason becomes an annotation of the run, which
# can be read without signing in.
set -uo pipefail
log="$(mktemp)"

fail() {
    echo "::error title=$1::$(uname -r): $(tail -n 12 "$log" | tr '\r\n' '  ' | cut -c1-900)"
    cat "$log"
    exit 1
}

kernel="$(uname -r)"
sudo apt-get update -q > "$log" 2>&1 || fail "apt-get update"
# videodev itself is in the extra modules on cloud kernels, where they exist.
sudo apt-get install -q -y "linux-modules-extra-$kernel" > "$log" 2>&1 || echo "no extra modules for $kernel"
sudo apt-get install -q -y v4l-utils "linux-headers-$kernel" > "$log" 2>&1 || fail "v4l-utils and headers"
sudo apt-get install -q -y v4l2loopback-dkms > "$log" 2>&1 || fail "v4l2loopback-dkms"
sudo modprobe v4l2loopback devices=1 exclusive_caps=1 card_label="NVIDIA Broadcast (Host)" > "$log" 2>&1 || {
    sudo dmesg | tail -n 5 >> "$log"; dkms status >> "$log" 2>&1; fail "modprobe"; }
sudo udevadm settle  # or it puts its own access rights back after the chmod below
ls -l /dev/video* > "$log" 2>&1 || fail "no device"
sudo chmod a+rw /dev/video*
echo "::notice title=driver::kernel $kernel, package $(dpkg-query -W -f '${Version}' v4l2loopback-dkms), module $(modinfo -F version v4l2loopback), $(modinfo -F filename v4l2loopback)"
