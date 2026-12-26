# vmmci-linux

A Linux kernel module for vmmci, the control device of OpenBSD's vmd.

Without it, `vmctl stop` ends a Linux VM at once, as if its power were cut.
The next start must recover the file systems' journals. With it, the guest
receives the request, runs its normal shutdown, and vmd ends the VM when
the shutdown is complete.

## Status

Tested on:

| Guest | Kernel | Host |
|---|---|---|
| Alpine Linux 3.25, x86_64 | 7.3.11 (`linux-virt`) | OpenBSD 8.0, stock vmd |
| Debian 13, x86_64 (cloud image) | 6.12.122 (`cloud-amd64`) | OpenBSD 8.0, stock vmd |
| Ubuntu 26.04 LTS, x86_64 (cloud image) | 7.0.0-48 (`generic`) | OpenBSD 8.0, stock vmd |

On Alpine, all the tests pass, including 50 stop cycles in a row
and a 4-hour run under disk and network load. A stop takes about 18
seconds. On Debian and Ubuntu, the module builds with no change, installs
with dkms, and 10 stop cycles in a row are clean; a stop takes about 28
seconds on Debian and 46 on Ubuntu. On Debian with Linux 7.4 built with
KASAN, lockdep and `DEBUG_SHIRQ`, the kernel reports no problem during
stops, loads and unloads.

The module also builds with no warnings against the kernels of older
releases: Debian 11 (5.10), Oracle Linux 9 and the RHEL family 9 (5.14),
Ubuntu 22.04 LTS (5.15), Debian 12 (6.1), Alpine 3.20 (`linux-lts`, 6.6)
and Ubuntu 24.04 LTS (6.8). It has not been run on those yet. Kernels
older than 5.10 are not supported. Other systems and vmd releases are not
tested yet.

The module is not part of Linux. You build it against the kernel that you
run.

## Requirements

- A Linux guest in vmd, on OpenBSD 8.0.
- A C compiler, `make`, and the headers of the running kernel. On Alpine:

  ```
  apk add build-base linux-virt-dev
  ```

  On Debian and Ubuntu:

  ```
  apt install build-essential linux-headers-$(uname -r) dkms
  ```

## Build

```
make -C src
```

The Makefile builds with `W=1` against `/lib/modules/$(uname -r)/build`.
To build for a different kernel, set `KDIR` to its build folder.

## Try it

```
insmod src/vmmci.ko
dmesg | grep vmmci
```

The module prints one line when it binds the device:

```
vmmci 0000:00:04.0: ready, irq 7, features 0x00000002: vmctl stop now shuts this system down
```

The PCI address and the IRQ can be different on your VM. `lspci -k`
shows `Kernel driver in use: vmmci`.

## Install

As root:

```
make -C /lib/modules/$(uname -r)/build M=$PWD/src modules_install
depmod -a
```

This puts the module in `/lib/modules/$(uname -r)/updates/`. The module
has an alias for the device's PCI IDs (vendor `0x0b5d`, device `0x0777`),
so the system loads it at each start with no setting. On Alpine, the `hwdrivers`
service does this.

After a kernel update, build and install the module again, or use dkms.

## Install with dkms (Debian, Ubuntu)

dkms builds the module again for each new kernel. As root:

```
mkdir /usr/src/vmmci-0.1
cp src/vmmci.c src/Makefile src/dkms.conf /usr/src/vmmci-0.1/
dkms install vmmci/0.1
```

dkms signs the module with its own key. On a VM without Secure Boot the
kernel loads it, and logs "module verification failed": this is expected.
With Secure Boot, enrol dkms's key (`/var/lib/dkms/mok.pub`) first.
An akms recipe for Alpine is not part of this repository yet.

## Stop a VM

On the OpenBSD host:

```
vmctl stop NAME
```

Add `-w` to wait until the VM has ended. Do not use `-f`: it ends the VM at
once, with or without the module.

## Check that a stop is clean

The service in `tests/` writes one line to `/var/lib/vmmci-canary/log`
when the guest's init system stops it, before the file systems are
unmounted. As root in the guest (systemd or OpenRC):

```
sh tests/canary-install.sh
cat /proc/sys/kernel/random/boot_id
```

Stop the VM with `vmctl stop -w NAME`, start it again, and read the log:

```
cat /var/lib/vmmci-canary/log
```

After a clean stop, the log has a line `stopped BOOT_ID TIME` with the
boot ID printed before the stop. Without the module, the line is not
there, because vmd ended the VM before its shutdown. To remove the
service, disable it (`systemctl disable vmmci-canary` or
`rc-update del vmmci-canary`) and delete its files.

## How it works

1. `vmctl stop` sends the guest a reboot request through vmmci, and marks
   the VM as stopping.
2. The module answers the request at once. vmd allows 3 seconds for this
   answer; after it, vmd waits up to 120 seconds for the guest.
3. The module calls the kernel's `orderly_reboot()`, which runs the init
   system's normal reboot: services stop, file systems are unmounted.
4. At the reset, vmd ends the VM, because it is marked as stopping. The VM
   does not start again.

`docs/device.md` describes the device's registers and vmd's side of a
stop, from OpenBSD's source.

The device also has a shutdown request. vmd 8.0 never sends it, but if
it comes, the module runs `orderly_poweroff()` in place of the reboot. The
module ignores unknown requests and logs them. `reboot` and `poweroff` inside the guest work as
before.

If you unload the module (`rmmod vmmci`), vmd goes back to the old
behaviour: `vmctl stop` ends the VM at once.

## Limits

- **120 seconds.** vmd ends the VM 120 seconds after the answer, even if
  the shutdown is not complete. A service that does not stop, or more
  unwritten data than the disk can flush in that time, gets the VM ended
  during its shutdown.
- **Stopping vmd or the host: 30 seconds for all VMs.** `rcctl stop vmd`
  and the host's shutdown run `vmctl stop -a -w`, which stops the VMs one
  after another, and OpenBSD's rc gives that 30 seconds in all. Then vmd
  is stopped, and it ends the VMs that still run at once. With more than
  one VM, or a guest that takes long to shut down, raise the limit above
  the sum of the VMs' shutdown times, then restart vmd (this stops the
  VMs) or the host, as the new limit applies from vmd's next start:

  ```
  rcctl set vmd timeout 180
  rcctl restart vmd
  ```
- **No clock.** The device can also give the host's time. The module does
  not use this yet.
- **The kernel is tainted.** Linux logs "loading out-of-tree module taints
  kernel" for each module that is not part of Linux. This is expected.

## Repository

| Path | Contents |
|---|---|
| `src/` | The module: `vmmci.c`, its Makefile, and `dkms.conf`. |
| `docs/device.md` | The device's registers and how vmd uses them. |
| `tests/build.sh` | Builds the module from clean and fails on any compiler warning. It runs in any guest. |
| `tests/kernels.sh` | Runs `build.sh` against the kernels of older releases, each in a container of its own system (podman or docker). |
| `tests/` (other files) | The service that shows a clean stop: see "Check that a stop is clean". |
| `probe/` | A read-only module that prints the device's registers. Used to check the device on a running VM. |

## Bugs

Report bugs in [GitHub Issues](https://github.com/p4rol/vmmci-linux/issues).
Report a vulnerability privately, as [SECURITY.md](SECURITY.md) describes.

## Licence

GPL-2.0. See `LICENSE`. The module uses `orderly_reboot()` and
`orderly_poweroff()`, which Linux exports to GPL modules only. The code is
new: it copies no OpenBSD code.
