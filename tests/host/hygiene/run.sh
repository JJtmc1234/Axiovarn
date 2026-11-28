#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry (L05-W08): our host suites must never delete a directory they did not create. Each suite is run
# with a CALLER-OWNED $AX_TMP holding a sentinel file; afterwards the dir and the sentinel must still exist. AXV_HYGIENE_NEG=1
# is the negative control: it deletes the caller dir after the suite, so every case must FAIL (rc 1) by name.
# The gate must not go quiet: a MISSING suite is a FAIL, and rc 77 (skip) is a FAIL unless the suite is in ALLOW_SKIP (empty).
# AXV_HYGIENE_ROOT (test hook) points at a fake tree with tests/host/<suite>/run.sh; the last part of this script uses it to
# prove the missing-suite and rc-77 failures (AXV_HYGIENE_NESTED=1 stops that part from recursing).
set -u
ROOT=${AXV_HYGIENE_ROOT:-$(cd "$(dirname "$0")/../../.." && pwd -P)}
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
A=$(cd "$AX_TMP" && pwd -P)
SUITES="sched sched_boot init qemu_runners"
ALLOW_SKIP=""          # suites whose rc 77 is accepted; documented empty on purpose
fail=0
for s in $SUITES; do
	r="$ROOT/tests/host/$s/run.sh"
	if [ ! -f "$r" ]; then echo "AXV-TEST FAIL hygiene.$s-suite-present (no tests/host/$s/run.sh)"; fail=1; continue; fi
	d="$A/caller-$s"; mkdir -p "$d/sub"; : > "$d/SENTINEL"; : > "$d/sub/SENTINEL2"
	(cd "$ROOT" && AX_TMP="$d" TMPDIR="$d" sh "$r" >"$A/$s.out" 2>&1); rc=$?
	[ "${AXV_HYGIENE_NEG:-0}" = 1 ] && rm -rf -- "$d"        # negative control: simulate a script deleting the caller's dir
	skipok=0; case " $ALLOW_SKIP " in *" $s "*) skipok=1 ;; esac
	if [ "$rc" = 77 ] && [ "$skipok" = 0 ]; then
		echo "AXV-TEST FAIL hygiene.$s-not-skipped (rc=77: a skipped suite proves nothing; allow-skip list is empty)"; fail=1
	elif [ "$rc" = 0 ] || [ "$rc" = 77 ]; then
		if [ -f "$d/SENTINEL" ] && [ -f "$d/sub/SENTINEL2" ]; then echo "AXV-TEST PASS hygiene.$s-caller-dir-survives"
		else echo "AXV-TEST FAIL hygiene.$s-caller-dir-survives (sentinel gone)"; fail=1; fi
	else
		echo "AXV-TEST FAIL hygiene.$s-suite-ran (rc=$rc, see $A/$s.out)"; fail=1
	fi
done
# self-test of the gate on a fake tree (not in the nested run, not in the negative-control run)
if [ -z "${AXV_HYGIENE_NESTED:-}" ] && [ "${AXV_HYGIENE_NEG:-0}" != 1 ]; then
	F=$(mktemp -d "$A/fakeroot.XXXXXX") || exit 2
	mk() { for s in $SUITES; do mkdir -p "$F/tests/host/$s"; printf '#!/bin/sh\nexit 0\n' > "$F/tests/host/$s/run.sh"; done; }
	nested() { AXV_HYGIENE_NESTED=1 AXV_HYGIENE_ROOT="$F" AX_TMP="$(mktemp -d "$A/n.XXXXXX")" sh "$0" 2>&1; }
	chk() { # chk <name> <expected rc: 0|nz> <must-contain or ->, uses $out/$rc
		if { [ "$2" = 0 ] && [ "$rc" = 0 ]; } || { [ "$2" = nz ] && [ "$rc" != 0 ]; }; then
			if [ "$3" = - ] || echo "$out" | grep -qF -- "$3"; then echo "AXV-TEST PASS hygiene.gate-$1"; return; fi
		fi
		echo "AXV-TEST FAIL hygiene.gate-$1 (rc=$rc)"; fail=1; }
	mk;                                                   out=$(nested); rc=$?; chk fake-tree-all-pass 0 -
	rm -f "$F/tests/host/init/run.sh";                    out=$(nested); rc=$?; chk missing-suite-fails nz "hygiene.init-suite-present"
	out=$(AXV_HYGIENE_NEG=1 AXV_HYGIENE_NESTED=1 AXV_HYGIENE_ROOT="$F" AX_TMP="$(mktemp -d "$A/n.XXXXXX")" sh "$0" 2>&1); rc=$?; chk missing-suite-fails-neg nz "hygiene.init-suite-present"
	mk; mv "$F/tests/host/sched_boot" "$F/tests/host/sched_boot.renamed"; out=$(nested); rc=$?; chk renamed-suite-fails nz "hygiene.sched_boot-suite-present"
	mk; printf '#!/bin/sh\nexit 77\n' > "$F/tests/host/qemu_runners/run.sh"; out=$(nested); rc=$?; chk rc77-fails nz "hygiene.qemu_runners-not-skipped"
	out=$(AXV_HYGIENE_NEG=1 AXV_HYGIENE_NESTED=1 AXV_HYGIENE_ROOT="$F" AX_TMP="$(mktemp -d "$A/n.XXXXXX")" sh "$0" 2>&1); rc=$?; chk rc77-fails-neg nz "hygiene.qemu_runners-not-skipped"
	rm -rf -- "$F"        # our own mktemp dir
fi
exit $fail
