#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for the virtio PCI transport (T032). Evidence label: host-tested (fake device), not QEMU.
# Scratch: private mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/t032}; only that dir is removed.
set -u
ulimit -c 0
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../../.." && pwd)
BASE=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$BASE" || { echo "AXV-TEST FAIL cannot create $BASE"; exit 1; }
T=$(mktemp -d -p "$BASE") || { echo "AXV-TEST FAIL mktemp"; exit 1; }
trap 'rm -rf -- "$T"' EXIT INT TERM
export TMPDIR="$T"   # compiler temp files stay in the private dir, never /tmp
CC=${CC:-cc}
CF="-std=gnu11 -Wall -Wextra -Werror -I$ROOT/kernel/include -I$HERE"
rc=0
echo "AXV-TEST BEGIN transport (host-tested, fake device)"
$CC $CF "$HERE/test_fakedev.c" "$HERE/fakedev.c" -o "$T/fakedev" || { echo "AXV-TEST FAIL build fakedev"; exit 1; }
"$T/fakedev" || rc=1
# test_transport.c: host-tested only once it builds and links against the real transport sources.
if [ -f "$HERE/test_transport.c" ]; then
	SRCS=$(sed -n 's/.*AXSRC:[[:space:]]*\(.*\)$/\1/p' "$HERE/test_transport.c" | head -1)
	missing=""
	for f in $SRCS; do [ -f "$ROOT/$f" ] || missing="$missing $f"; done
	if [ -n "$missing" ]; then
		echo "AXV-TEST INCOMPLETE test_transport.c UNRUN, sources missing:$missing"
		[ $rc -eq 0 ] && rc=2
	else
		SRCP=""; for f in $SRCS; do SRCP="$SRCP $ROOT/$f"; done
		if $CC $CF -I"$ROOT/tests/host/pci" $SRCP "$HERE/test_transport.c" "$HERE/fakedev.c" \
		     "$ROOT/tests/host/pci/fakebus.c" "$ROOT/tests/host/pci/fakebus_ports.c" -o "$T/transport" 2>"$T/build.log"; then
			"$T/transport" || rc=1
		else
			echo "AXV-TEST FAIL build test_transport"; sed 's/^/    /' "$T/build.log" | head -40; rc=1
		fi
	fi
else
	echo "AXV-TEST INCOMPLETE transport cases not written yet"; [ $rc -eq 0 ] && rc=2
fi
echo "AXV-TEST END rc=$rc"
exit $rc
