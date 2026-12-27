#!/usr/bin/env bash
# Removes any installed YeetMouse and installs the LuJhOn67 fork (Arch / CachyOS).
# Run as your normal user:  bash install-yeetmouse.sh
set -euo pipefail

REPO=https://github.com/LuJhOn67/YeetMouse
DIR="$HOME/YeetMouse-mine"
KERNEL="$(uname -r)"

die() { echo "ERROR: $*" >&2; exit 1; }
step() { echo; echo "=== $*"; }

[[ ${EUID} -ne 0 ]] || die "run it without sudo, it asks for the password itself"
command -v pacman >/dev/null || die "this script is for Arch based systems"

# Everything that can fail for outside reasons happens before the old version is touched
step "Installing what the build needs"
pkgbase="/usr/lib/modules/$KERNEL/pkgbase"
[[ -r $pkgbase ]] || die "kernel $KERNEL is not installed any more: reboot, then run this again"
sudo pacman -S --needed git base-devel dkms glfw pkgconf zenity "$(<"$pkgbase")-headers"
[[ -d /lib/modules/$KERNEL/build ]] || die "headers don't match the running kernel: sudo pacman -Syu, reboot, run this again"

step "Downloading the new version to $DIR"
if [[ -d $DIR/.git ]]; then
    git -C "$DIR" pull --ff-only
else
    git clone "$REPO" "$DIR"
fi

step "Removing the old version (your settings are kept)"
if [[ -f /etc/yeetmouse.conf ]]; then
    sudo cp /etc/yeetmouse.conf "/etc/yeetmouse.conf.backup-$(date +%F-%H%M%S)"
fi
mapfile -t packages < <(pacman -Qq | grep -i '^yeetmouse' || true)
if ((${#packages[@]})); then
    sudo pacman -R "${packages[@]}"
fi
if [[ -x /usr/bin/yeetmouse-uninstall ]]; then
    sudo /usr/bin/yeetmouse-uninstall --keep-config
fi
# A half removed install would make install.sh stop with "already installed"
for version in $(dkms status | awk -F'[/:, ]+' '$1 == "yeetmouse-driver" {print $2}' | sort -u); do
    sudo dkms remove "yeetmouse-driver/$version" --all
    sudo rm -rf "/usr/src/yeetmouse-driver-$version"
done
sudo modprobe -r yeetmouse 2>/dev/null || true

step "Installing the new version"
cd "$DIR"
bash ./install.sh ||
    die "install failed, your mouse works normally without it. Send the output above and /var/lib/dkms/yeetmouse-driver/*/build/make.log"

step "Checking"
grep -qs MIN_NATURAL_ACCEL /usr/src/yeetmouse-driver-*/driver/accel_modes.c || die "the installed driver is not the new one"
[[ -d /sys/module/yeetmouse ]] || die "the driver is installed but not loaded: reboot and check 'lsmod | grep yeetmouse'"
[[ -x /usr/bin/yeetmouse ]] || die "the driver works but the window program did not build: send the output above"

step "Optional: soujis viper"
echo "Razer Viper V3 Pro curve (1.1x below 16 counts/ms, 2.2x above 20) and 6 degrees rotation."
echo "In Synapse, turn Dynamic Sensitivity and Rotation off first, or the mouse may do both twice."
read -r -p "Apply these settings? [y/N] " answer || answer=n
if [[ $answer == [yY]* ]]; then
    # /etc/yeetmouse.conf is what gets applied at every boot
    sudo cp "$DIR/presets/soujis-viper.conf" /etc/yeetmouse.conf
    sudo /usr/bin/yeetmousectl apply /etc/yeetmouse.conf
    [[ $(sudo cat /sys/module/yeetmouse/parameters/AccelerationMode) == 9 ]] || die "the settings did not reach the driver"
    echo "soujis viper applied."
fi

echo
echo "Done. Reboot, then open YeetMouse: it has a 'Measure by swiping' button."
