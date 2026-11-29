#!/bin/sh
# SPDX-License-Identifier: MIT
# Discovered by tests/host/run-all.sh (contract: exit 0 pass, 77 skip, other fail; write only under $AX_TMP; cwd = repo root).
# Socket layer host tests (T033, L10-W02). HOST-MODEL. Runs, in order: S0 (build_and_run.sh), then EVERY
# tests/host/net/s<N>_build.sh that exists, in natural order (s1, s2, ... s10). Each slice owns its script (it builds and runs
# its own test, honours CC and AX_TMP, exits 0 pass / 77 skip / other fail), so slices never edit this file.
# Result: 1 if any script failed (or timed out); else 77 if every script skipped; else 0. A skip never hides a failure.
# CC defaults to clang here; it also builds with CC=gcc.
cd "$(dirname "$0")/../../.." || exit 2
D=tests/host/net
SLICE_TIMEOUT=${NET_SLICE_TIMEOUT:-100}
n=0; npass=0; nskip=0; nfail=0
run_one() {
	n=$((n + 1))
	if command -v timeout >/dev/null 2>&1; then timeout "$SLICE_TIMEOUT" sh "$1"; else sh "$1"; fi
	rc=$?
	case $rc in
	0)  npass=$((npass + 1)); echo "AXV-TEST PASS net_run.$2" ;;
	77) nskip=$((nskip + 1)); echo "AXV-TEST SKIP net_run.$2" ;;
	124) nfail=$((nfail + 1)); echo "AXV-TEST FAIL net_run.$2 (timeout ${SLICE_TIMEOUT}s)" ;;
	*)  nfail=$((nfail + 1)); echo "AXV-TEST FAIL net_run.$2 (rc $rc)" ;;
	esac
}
run_one "$D/build_and_run.sh" s0
for f in $(ls "$D" 2>/dev/null | grep '^s[0-9][0-9]*_build\.sh$' | sort -V); do
	run_one "$D/$f" "${f%_build.sh}"
done
echo "AXV-TEST net_run: scripts=$n pass=$npass skip=$nskip fail=$nfail"
[ "$nfail" -gt 0 ] && exit 1
[ "$npass" -eq 0 ] && exit 77
exit 0
