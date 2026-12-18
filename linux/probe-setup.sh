#!/bin/bash
# Increment 1 only: adds the camera device the probe needs to an Ubuntu VM, the
# way the real package will. Run it with sudo; "remove" takes it all back.
#
#   sudo bash probe-setup.sh            install
#   sudo bash probe-setup.sh remove     undo
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "Please start it with sudo."; exit 1; }

options=/etc/modprobe.d/camera-tunnel.conf
load=/etc/modules-load.d/camera-tunnel.conf
kernel="$(uname -r)"
export DEBIAN_FRONTEND=noninteractive

if [ "${1:-}" = remove ]; then
    modprobe -r v4l2loopback || { echo "The camera is in use. Close the probe and Chrome, then try again."; exit 1; }
    rm -f "$options" "$load"
    apt-get remove -y v4l2loopback-dkms "linux-modules-v4l2loopback-$kernel" 2> /dev/null ||
        apt-get remove -y v4l2loopback-dkms
    echo "Removed."
    exit 0
fi

if grep -qsr v4l2loopback /etc/modprobe.d /etc/modules-load.d --exclude=camera-tunnel.conf; then
    echo "Another program has already set up v4l2loopback here; nothing was changed:"
    grep -sr v4l2loopback /etc/modprobe.d /etc/modules-load.d --exclude=camera-tunnel.conf
    exit 1
fi

apt-get update -q
# Ubuntu's ready-built driver if there is one for exactly this kernel, or else
# the package that builds it here.
if apt-cache show "linux-modules-v4l2loopback-$kernel" > /dev/null 2>&1; then
    apt-get install -q -y "linux-modules-v4l2loopback-$kernel"
else
    apt-get install -q -y "linux-headers-$kernel" v4l2loopback-dkms
fi

echo 'options v4l2loopback devices=1 exclusive_caps=1 card_label="NVIDIA Broadcast (Host)"' > "$options"
echo v4l2loopback > "$load"
modprobe v4l2loopback
udevadm settle
echo
echo "Driver: $(modinfo -F filename v4l2loopback)"
ls -l /dev/video*
echo "Done. Now start ./camera-tunnel-probe without sudo."
