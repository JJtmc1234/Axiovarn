#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry (L05-W08): our host suites must never delete a directory they did not create. Each suite is run
# with a CALLER-OWNED $AX_TMP holding a sentinel file; afterwards the dir and the sentinel must still exist. AXV_HYGIENE_NEG=1
# is the negative control: it deletes the caller dir after the suite, so every case must FAIL (rc 1) by name.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
A=$(cd "$AX_TMP" && pwd -P)
fail=0
for s in sched sched_boot init qemu_runners; do
	[ -f "tests/host/$s/run.sh" ] || { echo "AXV-TEST SKIP hygiene.$s (no tests/host/$s/run.sh)"; continue; }
	d="$A/caller-$s"; mkdir -p "$d/sub"; : > "$d/SENTINEL"; : > "$d/sub/SENTINEL2"
	AX_TMP="$d" TMPDIR="$d" sh "tests/host/$s/run.sh" >"$A/$s.out" 2>&1; rc=$?
	[ "${AXV_HYGIENE_NEG:-0}" = 1 ] && rm -rf -- "$d"        # negative control: simulate a script deleting the caller's dir
	if [ "$rc" = 0 ] || [ "$rc" = 77 ]; then
		if [ -f "$d/SENTINEL" ] && [ -f "$d/sub/SENTINEL2" ]; then echo "AXV-TEST PASS hygiene.$s-caller-dir-survives"
		else echo "AXV-TEST FAIL hygiene.$s-caller-dir-survives (sentinel gone)"; fail=1; fi
	else
		echo "AXV-TEST FAIL hygiene.$s-suite-ran (rc=$rc, see $A/$s.out)"; fail=1
	fi
done
exit $fail
