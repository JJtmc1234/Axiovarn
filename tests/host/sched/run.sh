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
exit $fail
