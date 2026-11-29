#!/bin/sh
# SPDX-License-Identifier: MIT
# Run every translation test runner and aggregate: aarch64/run.sh and stage1/run.sh.
# Prints one PASS/FAIL/SKIP line per runner (with the runner's output on FAIL), then a total.
# Exit status: 0 if nothing failed (skips are fine), 1 if any runner failed, 2 on setup error.
# Runner contract is the same as tests/host/run-all.sh: exit 0 PASS, 77 SKIP, other FAIL, timeout FAIL.
# Scratch: one fresh mktemp -d under ~/.cache/axiovarn (override the parent with AX_CACHE; it must not
# resolve under /tmp or /var/tmp; the refusal happens before
# anything is created). Each runner gets its own private subdirectory of it (AX_SCRATCH for aarch64,
# AX_CACHE for stage1). Only that mktemp dir is removed, on exit and on INT/TERM/HUP.
# Env: TEST_TIMEOUT (seconds per runner, default 120), plus the runners' own AX_QEMU_USER / AX_TEST_TIMEOUT.
here=$(cd "$(dirname "$0")" && pwd -P) || exit 2
TEST_TIMEOUT=${TEST_TIMEOUT:-120}
PARENT=${AX_CACHE:-$HOME/.cache/axiovarn}
PARENT=$(realpath -m "$PARENT") || exit 2   # resolve //tmp and symlinks before the check, and before any mkdir
case $PARENT in /tmp|/tmp/*|/var/tmp|/var/tmp/*) echo "run-all: refusing a scratch dir under /tmp or /var/tmp: $PARENT" >&2; exit 2;; esac
mkdir -p "$PARENT" || { echo "run-all: cannot create $PARENT" >&2; exit 2; }
PARENT=$(cd "$PARENT" && pwd -P) || exit 2
T=$(mktemp -d "$PARENT/translation-all.XXXXXX") || exit 2
child=
trap 'rm -rf "${T:?}"' EXIT
on_signal() { [ -n "$child" ] && kill -TERM "$child" 2>/dev/null && wait "$child" 2>/dev/null; exit "$1"; }
trap 'on_signal 130' INT; trap 'on_signal 143' TERM; trap 'on_signal 129' HUP
pass=0; fail=0; skip=0

# run_one <name> <command...>   (caller sets the scratch variables through env before the call)
run_one() {
  name=$1; shift; log=$T/$name.log
  timeout -k 5 "$TEST_TIMEOUT" "$@" >"$log" 2>&1 &
  child=$!; wait "$child"; rc=$?; child=
  case $rc in
    0)  pass=$((pass+1)); echo "PASS  $name" ;;
    77) skip=$((skip+1)); echo "SKIP  $name ($(tail -n 1 "$log"))" ;;
    124|137) fail=$((fail+1)); echo "FAIL  $name (timeout after ${TEST_TIMEOUT}s)"; tail -n 20 "$log" | sed 's/^/      /' ;;
    *)  fail=$((fail+1)); echo "FAIL  $name (exit $rc)"; tail -n 20 "$log" | sed 's/^/      /' ;;
  esac
}

mkdir -p "$T/aarch64" "$T/stage1" || exit 2
# aarch64 prints its own "TR ..." lines; they are kept in the log and shown on FAIL.
AX_SCRATCH=$T/aarch64 run_one aarch64 "$here/aarch64/run.sh"
AX_CACHE=$T/stage1 run_one stage1 "$here/stage1/run.sh"

echo "translation tests: $pass passed, $fail failed, $skip skipped"
[ "$fail" -eq 0 ]
