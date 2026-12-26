#!/bin/sh
# tests/canary-install.sh: run as root in the guest. Installs the
# service vmmci-canary for the VM's init system (systemd or OpenRC),
# starts it, and enables it at each start. Prints "canary on" when done.
set -e
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p /usr/local/sbin
install -m 755 "$here/vmmci-canary-stop" /usr/local/sbin/vmmci-canary-stop
mkdir -p /var/lib/vmmci-canary
if [ -d /run/systemd/system ]; then
	install -m 644 "$here/vmmci-canary.service" /etc/systemd/system/vmmci-canary.service
	systemctl daemon-reload
	systemctl enable --now vmmci-canary
	systemctl is-active --quiet vmmci-canary
else
	install -m 755 "$here/vmmci-canary" /etc/init.d/vmmci-canary
	rc-update add vmmci-canary default
	rc-service vmmci-canary start
	rc-service vmmci-canary status >/dev/null
fi
echo canary on
