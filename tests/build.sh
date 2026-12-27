#!/bin/sh
# tests/build.sh [DIR]: run in the guest. Builds the module in DIR (default:
# the src folder next to this tests folder) from clean, with W=1, and fails
# if make fails or the compiler gives any warning. Two notes of kbuild are
# not about the code, and are not counted: "pahole version differs"
# (Alpine, Ubuntu) and "the compiler differs from the one used to build the
# kernel" (Ubuntu names its compiler x86_64-linux-gnu-gcc, the same gcc).
# modinfo is in /sbin or /usr/sbin, which an ordinary user's PATH may lack
PATH=$PATH:/sbin:/usr/sbin
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$here/../src}
cd "$dir" || exit 1
log=$(mktemp) || exit 1
make clean >/dev/null 2>&1
make >"$log" 2>&1
rc=$?
warnings=$(grep -E 'warning:|error:' "$log" |
    grep -v -e 'pahole version differs' \
	-e 'the compiler differs from the one used to build the kernel')
if [ $rc -ne 0 ] || [ -n "$warnings" ]; then
	cat "$log"
	rm -f "$log"
	echo "FAIL: build in $dir (make exit $rc)"
	exit 1
fi
rm -f "$log"
ko=$(ls *.ko)
echo "PASS: build in $dir, no warnings: $ko"
modinfo "./$ko" | grep -E '^(name|alias|vermagic):'
