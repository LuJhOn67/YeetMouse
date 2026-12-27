#!/bin/sh
# Loads the driver into a real kernel under QEMU and checks what a fake mouse's reports turn into.
# Run as root: tests/vm/run.sh [repo to build, default this one]. Exit status 0 = every check passed.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=${1:-$here/../..}
K=${K:-7.0.0-56-generic}
ROOT=${ROOT:-} # set it if the kernel packages were only unpacked (dpkg-deb -x) somewhere
work=$(mktemp -d)

mkdir -p "$work/src" "$work/root/bin" "$work/root/proc" "$work/root/sys" "$work/root/dev"
cp -r "$repo/driver" "$repo/shared_definitions.h" "$repo/version.mk" "$work/src/"
make -C "/usr/src/linux-headers-$K" M="$work/src/driver" modules >"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
cp "$work/src/driver/yeetmouse.ko" "$work/root/"
zstd -dq "$ROOT/lib/modules/$K/kernel/drivers/hid/hid.ko.zst" -o "$work/root/hid.ko"
cp "$(command -v busybox)" "$work/root/bin/"
gcc -O2 -static -Wall "$here/mouse.c" -o "$work/root/bin/mouse"
tr -d '\r' <"$here/init" >"$work/root/init"
chmod +x "$work/root/init"
(cd "$work/root" && find . | cpio -o -H newc --quiet | gzip) >"$work/initrd.gz"

timeout 120 qemu-system-x86_64 -enable-kvm -cpu host -m 512 -nographic -no-reboot -kernel "$ROOT/boot/vmlinuz-$K" \
    -initrd "$work/initrd.gz" -append "console=ttyS0 quiet panic=-1 oops=panic" >"$work/console.log" 2>&1 || true
grep -aE "RESULT|divide error|Oops|BUG:|RIP: 0010|Kernel panic" "$work/console.log" | head -30
grep -aq "RESULT done, 0 failed" "$work/console.log" || { echo "FAILED, console log: $work/console.log"; exit 1; }
rm -rf "$work"
