#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry for the scheduler host tests (T008, L05-W08).
# Contract: cwd = repo root, writes ONLY under $AX_TMP, exit 0 pass / 77 skip / other fail.
# Runs run-host.sh (22+ cases incl. the real context-switch asm) and check-no-test-defines.sh.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
command -v "${CC:-cc}" >/dev/null 2>&1 || { echo "no host C compiler"; exit 77; }
fail=0
BUILD="$AX_TMP" sh tests/host/sched/run-host.sh || fail=1
sh tests/host/sched/check-no-test-defines.sh || fail=1
# tests/qemu/sched.sh must fail LOUDLY (rc 70 + message, no QEMU run) on a bad BUILD
A=$(cd "$AX_TMP" && pwd -P); : > "$A/afile"
for bad in "relative-leaf" "relative/path" "$A/no-such-parent/dir" "$A/afile/sub" "$A/afile"; do
	out=$(BUILD="$bad" sh tests/qemu/sched.sh 2>&1); rc=$?
	if [ "$rc" = 70 ] && echo "$out" | grep -q 'sched.sh: error:'; then echo "AXV-TEST PASS sched.runner-bad-build-rc70 ($bad)"
	else echo "AXV-TEST FAIL sched.runner-bad-build-rc70 ($bad): rc=$rc"; fail=1; fi
done
exit $fail
