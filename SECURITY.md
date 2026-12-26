# Security

## Reporting a vulnerability

Please report a vulnerability privately: on GitHub, open the repository's
Security tab and choose "Report a vulnerability". Do not open a public
issue for it. Say which kernel you used (`uname -r`), which commit of this
repository, what you did, and what happened.

## Supported versions

Only the latest commit on `main` gets security fixes.

## What the module can do

vmmci is a Linux kernel module, so it runs with the kernel's full rights.
It binds one PCI device only: vendor `0x0b5d`, device `0x0777`, the
control device of OpenBSD's vmd.

- It reads and writes only the device's own I/O registers.
- On a reboot or shutdown request from the device, it runs the kernel's
  normal reboot or power-off. Anyone who can send that request controls
  the host's vmd already, and can end the VM without it.
- It ignores unknown requests, and logs them at a limited rate.
- It opens no file, no network connection and no interface to user
  space.

The scripts in `tests/` run as root in the guest only when you run them,
and install one service that writes one line to
`/var/lib/vmmci-canary/log` at each shutdown.
