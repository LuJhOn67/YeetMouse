# Driver test in a VM

`run.sh` builds `yeetmouse.ko`, boots it in QEMU (needs KVM) and sends reports from a uinput mouse:
a rotated report must stay one frame, the first report after a 3 s or 4.3 s pause must be scaled
normally, and a parameter set that used to divide by too little must not oops the kernel.

On Ubuntu:

```sh
sudo apt install qemu-system-x86 busybox-static cpio zstd gcc make \
    linux-headers-7.0.0-56-generic linux-image-7.0.0-56-generic linux-modules-7.0.0-56-generic
sudo tests/vm/run.sh
```

`K=<version>` picks another kernel. The last three packages' image and modules can also be unpacked with
`dpkg-deb -x` into a folder instead of installed; pass it as `ROOT=<folder>`.
