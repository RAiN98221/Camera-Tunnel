#!/bin/bash
# Increment 1 only: adds the camera device the probe needs to an Ubuntu VM, the
# way the real package will. Run it with sudo; "remove" takes it all back.
#
#   sudo bash probe-setup.sh            install
#   sudo bash probe-setup.sh remove     undo
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "Please start it with sudo."; exit 1; }

name="NVIDIA Broadcast (Host)"
options=/etc/modprobe.d/camera-tunnel.conf
load=/etc/modules-load.d/camera-tunnel.conf
added=/var/lib/camera-tunnel-probe.packages  # what this script installed, and so may remove
kernel="$(uname -r)"
export DEBIAN_FRONTEND=noninteractive

if [ "${1:-}" = remove ]; then
    [ -e "$options" ] || { echo "Nothing to remove: this script has not set up a camera here."; exit 0; }
    if [ -e /sys/module/v4l2loopback ] && ! modprobe -r v4l2loopback; then
        echo "The camera is in use. Close the probe and Chrome, then try again."
        exit 1
    fi
    [ ! -s "$added" ] || xargs apt-get remove -q -y < "$added"
    rm -f "$options" "$load" "$added"
    echo "Removed."
    exit 0
fi

if [ ! -e "$options" ]; then
    if [ -e /sys/module/v4l2loopback ] ||
       grep -qsr v4l2loopback /etc/modprobe.d /etc/modules-load.d /etc/modules; then
        echo "Another program already uses v4l2loopback in this VM. Nothing was changed."
        exit 1
    fi
fi

apt-get update -q
depends_on_this_kernel() { apt-cache depends "$1" 2> /dev/null | grep -qF -- "-$kernel"; }
flavour="generic-hwe-$(. /etc/os-release && echo "$VERSION_ID")"

# The packages without a kernel version in their name, so that the next kernel
# gets its driver too: Ubuntu's ready-built one if it fits the running kernel,
# or else the one that is built here.
if depends_on_this_kernel "linux-modules-v4l2loopback-$flavour"; then
    packages=("linux-modules-v4l2loopback-$flavour")
else
    if mokutil --sb-state 2> /dev/null | grep -q enabled; then
        echo "This VM uses Secure Boot, and Ubuntu has no ready-built driver for kernel $kernel."
        echo "Nothing was changed."
        exit 1
    fi
    headers="linux-headers-$kernel"
    if depends_on_this_kernel "linux-headers-$flavour"; then headers="linux-headers-$flavour"; fi
    packages=("$headers" v4l2loopback-dkms)
fi
for package in "${packages[@]}"; do
    if ! dpkg-query -W -f '${Status}' "$package" 2> /dev/null | grep -q "install ok installed"; then
        echo "$package" >> "$added"
    fi
done
# max_buffers: the 0.12 driver has two unless told otherwise, and then writes the
# next picture into the one an app is still reading.
echo "options v4l2loopback devices=1 exclusive_caps=1 max_buffers=8 card_label=\"$name\"" > "$options"
echo v4l2loopback > "$load"
apt-get install -q -y "${packages[@]}"
modprobe v4l2loopback
udevadm settle

echo
echo "Packages: ${packages[*]}"
echo "Driver:   $(modinfo -F filename v4l2loopback)"
if ! grep -qxF "$name" /sys/class/video4linux/*/name; then
    echo "FAILED: the driver is loaded, but there is no camera named \"$name\"."
    exit 1
fi
echo "Done. Now start ./camera-tunnel-probe without sudo."
