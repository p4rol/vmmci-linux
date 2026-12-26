# The vmmci device

vmmci is the control device of OpenBSD's vmd. This file describes it as
the module uses it. All values come from the source of OpenBSD 8.0
(`src.tar.gz` and `sys.tar.gz` from `cdn.openbsd.org/pub/OpenBSD/8.0/`);
the line numbers below are in that tree, and a file named with no folder
is in `usr.sbin/vmd/`. The probe module (`probe/`)
prints the same values from a running VM. No OpenBSD code is copied.

## The device

| Item | Value |
|---|---|
| PCI vendor, device | `0x0b5d` (OpenBSD), `0x0777` (VMM Control) |
| PCI subsystem vendor, device | `0x0b5d`, `0xffff` (the virtio "private id") |
| PCI class | `0x07` communications, subclass `0x80` other |
| Registers | One I/O BAR of `0x1000` bytes, the legacy virtio 0.9 layout |
| Interrupt | INTx only: no MSI or MSI-X capability |
| Queues | None |
| Features offered | bit 0 `TIMESYNC`, bit 1 `ACK`, bit 2 `SYNCRTC` |

Its vendor is not virtio's (`0x1af4`), so `virtio_pci` does not take it,
and the module is a plain PCI driver.

vmd gives each PCI device its own PIC IRQ, but the guest can share that
line with another device: on Debian 13 and Ubuntu 26.04 the module's IRQ 9
is shared with ACPI. So the interrupt handler first checks the interrupt
status, and returns `IRQ_NONE` when the request is not for vmmci.

## The registers

As offsets in the I/O BAR:

| Offset | Bits | Use |
|---|---|---|
| 0 | 32 | Features the device offers (read) |
| 4 | 32 | Features the driver takes (write) |
| 18 | 8 | Device status: `ACKNOWLEDGE` 1, `DRIVER` 2, `DRIVER_OK` 4. A write of 0 resets. |
| 19 | 8 | Interrupt status: bit 1 is "configuration changed". A read clears it and lowers the interrupt. |
| 20 | 32 | Command: 0 none, 1 shutdown, 2 reboot, 3 set the RTC. The driver writes the command back to acknowledge it. |
| 24, 28 | 32 + 32 | The host's time, seconds. A read of 24 takes a new time. 28 always reads 0. |
| 32, 36 | 32 + 32 | The host's time, microseconds. 36 always reads 0. |

The module takes only the `ACK` feature, and does not use the time
registers.

## How a stop works

With a driver that has set `DRIVER_OK`, `vmctl stop` (with no `-f`) works
like this:

1. vmd marks the VM as shutting down, and puts 2 (reboot) in the command
   register. It sets bit 1 of the interrupt status and raises the
   interrupt.
2. vmd starts a short timer, 3 seconds.
3. If the driver writes the same value back, vmd starts a long timer in
   its place, 120 seconds. vmd does not check that the driver took the
   `ACK` feature.
4. The guest reboots or powers off. Because the VM is marked as shutting
   down, vmd ends it at the reset, and does not start it again.
5. If the VM has not ended when the timer expires, vmd ends it.

With no driver, or a driver that has not set `DRIVER_OK`, vmd ends the VM
at once.

## Details from the source

| Fact | Where (OpenBSD 8.0) |
|---|---|
| The timers: `VMMCI_TIMEOUT_SHORT` is 3 seconds, `VMMCI_TIMEOUT_LONG` 120 seconds. | `virtio.h:91-92` |
| `vmctl stop` sets `VM_STATE_SHUTDOWN` and sends `IMSG_VMDOP_VM_REBOOT` to the VM's process. Nothing in 8.0 sends `IMSG_VMDOP_VM_SHUTDOWN`, so command 1 is never sent. | `vmm.c:172-196`, `vm.c:381-388` |
| The command register holds 2 (reboot) during a stop. | `virtio.c:882-902`, `virtio.c:1043` |
| With no `DRIVER_OK` in the status, the VM's process exits at once. | `virtio.c:873-876`, `vm.c:382` |
| A write to offset 20 of the same value as the command starts the long timer. A different value does not. | `virtio.c:943-972`, `virtio.c:1036-1037` |
| When a timer expires, vmd ends the VM; it does not start it again. | `virtio.c:985-996`, `vm.c:428-447` |
| A guest reset during a stop (triple fault, keyboard controller, or port `0xcf9`) ends the VM. | `x86_vm.c:512-528`, `x86_vm.c:651-664`, `vmm.c:355-357` |
| A reboot outside a stop starts the VM again, unless it was started with a boot device (`-B`). | `vmd.c:398-416` |
| ACPI S5 from the guest ends the VM. There is no ACPI reset register, so Linux resets by the keyboard controller. | `acpi.c:187-193`, `acpi.c:417-418` |
| All of vmd's I/O BARs are `0x1000` bytes. vmmci has no MSI or MSI-X capability. A read of the interrupt status clears it and lowers the line. | `vmd.h:69-71`, `pci.c:137-145`, `pci.c:227-256`, `virtio.c:1366-1388`, `virtio.c:1080-1084` |
| The time registers 28 and 36 always read 0: vmd writes a 64-bit value shifted by 32 into a 32-bit word. | `virtio.c:1050-1058` |
| vmd sends command 3 only when the guest took `SYNCRTC`, after the RTC moves by more than 5 seconds. | `mc146818.c:124-131`, `virtio.c:904-915` |
| A second `vmctl stop` during a stop is refused (`EALREADY`). `vmctl stop -f` ends the VM with no request to the guest. | `vmd.c:187-191`, `vmm.c:172-174` |
| `vmctl stop -a -w` stops the VMs one after another. `/etc/rc.d/vmd` runs it at `rcctl stop vmd` and at the host's shutdown, within rc's time-out (30 seconds by default); then vmd ends the VMs that still run. | `usr.sbin/vmctl/vmctl.c:490`, `etc/rc.d/rc.subr:376`, `vmd.c:950` |

On the Linux side, `orderly_reboot()` and `orderly_poweroff()` are
exported to GPL modules only (`kernel/reboot.c`).

OpenBSD's own guest driver, `sys/dev/pv/vmmci.c`, takes all three
features, reboots on 2, shuts down on 1, and writes the command back.
