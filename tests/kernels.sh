#!/bin/sh
# tests/kernels.sh [IMAGE...]: builds the module against the kernel headers
# of other Linux releases, each in a container of its own system with its
# own compiler, as a user of that system would. Each build is
# tests/build.sh: it fails on any compiler warning. Needs podman or docker
# (set CONTAINER to choose). With no IMAGE, builds for all the systems
# below. Prints PASS or FAIL for each, and exits 1 if any build fails.
here=$(cd "$(dirname "$0")/.." && pwd)
images=${*:-"debian:11 ubuntu:22.04 oraclelinux:9 debian:12 alpine:3.20 ubuntu:24.04"}
run=${CONTAINER:-$(command -v podman || command -v docker)}
[ -n "$run" ] || { echo "kernels.sh: no podman or docker" >&2; exit 1; }

# setup IMAGE: the commands that install a compiler and the kernel headers
setup() {
	case $1 in
	debian:11)
		# Debian 11's support has ended: its packages are on the archive
		echo 'printf "deb http://archive.debian.org/debian bullseye main\ndeb http://archive.debian.org/debian-security bullseye-security main\n" >/etc/apt/sources.list && rm -f /etc/apt/sources.list.d/* && apt-get -qq update && DEBIAN_FRONTEND=noninteractive apt-get -qq install -y --no-install-recommends build-essential linux-headers-amd64 kmod' ;;
	debian:*)
		echo 'apt-get -qq update && DEBIAN_FRONTEND=noninteractive apt-get -qq install -y --no-install-recommends build-essential linux-headers-amd64 kmod' ;;
	ubuntu:*)
		echo 'apt-get -qq update && DEBIAN_FRONTEND=noninteractive apt-get -qq install -y --no-install-recommends build-essential linux-headers-generic kmod' ;;
	alpine:*)
		echo 'apk add -q build-base linux-lts-dev kmod' ;;
	oraclelinux:*)
		echo 'dnf -q -y install gcc make kernel-devel kmod elfutils-libelf-devel' ;;
	*)
		return 1 ;;
	esac
}

# The build inside the container: the headers it finds, then build.sh
# on a copy of the repository, as the build writes into src.
inside='kdir=$(ls -d /lib/modules/*/build /usr/src/kernels/* 2>/dev/null | tail -n 1)
[ -n "$kdir" ] || { echo "no kernel headers"; exit 1; }
echo "kernel $(cat "$kdir/include/config/kernel.release"), $(gcc --version | head -n 1)"
mkdir /tmp/b && cp -r /repo/src /repo/tests /tmp/b/ &&
KDIR=$kdir sh /tmp/b/tests/build.sh /tmp/b/src'

failed=0
summary=
for image in $images; do
	cmd=$(setup "$image") || { echo "kernels.sh: no set-up for $image" >&2; exit 1; }
	echo "== $image"
	out=$("$run" run --rm -v "$here:/repo:ro" "$image" sh -c "$cmd >/dev/null && $inside" 2>&1)
	rc=$?
	printf '%s\n' "$out"
	kernel=$(printf '%s\n' "$out" | sed -n 's/^kernel \([^,]*\),.*/\1/p')
	if [ $rc -eq 0 ]; then
		summary="$summary
PASS $image ${kernel:-?}"
	else
		failed=1
		summary="$summary
FAIL $image ${kernel:-?} (exit $rc)"
	fi
done
echo "== summary$summary"
exit $failed
