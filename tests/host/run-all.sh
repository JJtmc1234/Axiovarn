#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run every host test and print one PASS/FAIL/SKIP line each, then a total.
#
# TEST CONTRACT
#   A test is tests/host/<name>/run.sh (name = directory name). It is
#   discovered automatically; no list to edit. Rules for a test:
#     exit 0   -> PASS
#     exit 77  -> SKIP (automake convention; print the reason as its last line)
#     other    -> FAIL (the last lines of its output are shown)
#     > $TEST_TIMEOUT seconds (default 120) -> FAIL (timeout)
#   It runs with the repo root as cwd and MUST write only under $AX_TMP
#   (a fresh empty dir made for it; TMPDIR and AX_CACHE point there too).
#   Never write to /tmp or into the source tree. Leftovers are removed.
#   A missing tool should be reported as exit 77, not a failure.
#   Also run, without a run.sh: printk (tests/host/printk) and serial
#   (tests/serial/run.sh). Add new tests as a run.sh, not by editing this file.
#
# Scratch: a fresh mktemp -d under ~/.cache/axiovarn (override the parent with
# AX_CACHE; it must resolve under ~/.cache/axiovarn or <repo>/build). It is
# removed on exit, including on INT/TERM/HUP.
# Exit status: 0 if nothing failed (skips are fine), 1 if any failed, 2 on setup error.
#
# Env: AX_NODUMP_OBJ is exported to every run.sh (when the build succeeded): link it into the test binary.
#      CC (host compiler, default clang), TEST_TIMEOUT (seconds, default 120),
#      AX_HOST_TESTS_DIR (test root to scan, default tests/host; built-in
#      printk/serial are only run when this is unset).
#
# Machine-wide lock: many agents share Mother, and one run-all (spinlock SMP stress, builds) can use
# several cores, so only ONE run-all runs at a time. It takes flock on ~/.cache/axiovarn/run-all.lock
# (override the path with AX_RUNALL_LOCK_FILE, for tests), waits up to 7200 s printing
# "run-all: waiting for lock held by <pid>", and writes its own pid into the lock file while it holds it.
# AX_NO_RUNALL_LOCK=1 skips the lock (single suite, or a run-all nested in a locked run-all).
# The lock holder exports AX_NO_RUNALL_LOCK=1 so nested callers never deadlock on their parent's lock.

cd "$(dirname "$0")/../.." || exit 2
ROOT=$(pwd -P)
CC=${CC:-clang}; export CC
TEST_TIMEOUT=${TEST_TIMEOUT:-120}

printk_test() {
  command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
  $CC -std=gnu11 -Wall -Wextra -Ikernel/include \
    tests/host/printk/test_printk.c kernel/core/printk.c -o "$AX_TMP/printk" && "$AX_TMP/printk"
}

# internal: re-exec entry so the built-in printk test runs under timeout
if [ "$1" = "--printk" ]; then printk_test; exit $?; fi

if [ -z "$AX_NO_RUNALL_LOCK" ]; then
  LOCK=${AX_RUNALL_LOCK_FILE:-$HOME/.cache/axiovarn/run-all.lock}
  mkdir -p "$(dirname "$LOCK")" || { echo "run-all: cannot create lock dir for $LOCK" >&2; exit 2; }
  exec 9>>"$LOCK" || { echo "run-all: cannot open $LOCK" >&2; exit 2; }
  if ! flock -n 9; then
    echo "run-all: waiting for lock held by $(cat "$LOCK" 2>/dev/null | head -n 1)"
    flock -w 7200 9 || { echo "run-all: gave up waiting for $LOCK after 7200 s" >&2; exit 2; }
  fi
  printf '%s\n' "$$" >"$LOCK"
  AX_NO_RUNALL_LOCK=1; export AX_NO_RUNALL_LOCK
fi

PARENT=${AX_CACHE:-$HOME/.cache/axiovarn}
mkdir -p "$PARENT" || { echo "run-all: cannot create $PARENT" >&2; exit 2; }
PARENT=$(cd "$PARENT" && pwd -P) || exit 2
case "$PARENT" in
  "$HOME/.cache/axiovarn"|"$HOME/.cache/axiovarn"/*|"$ROOT/build"|"$ROOT/build"/*) ;;
  *) echo "run-all: AX_CACHE must be under ~/.cache/axiovarn or $ROOT/build (got $PARENT)" >&2; exit 2 ;;
esac
T=$(mktemp -d "$PARENT/run-all.XXXXXX") || exit 2

child=
cleanup() { rm -rf "$T"; }
on_signal() {
  [ -n "$child" ] && kill -TERM "$child" 2>/dev/null && wait "$child" 2>/dev/null
  cleanup; exit "$1"
}
trap cleanup EXIT
trap 'on_signal 130' INT
trap 'on_signal 143' TERM
trap 'on_signal 129' HUP

# Shared non-dumpable constructor (tests/common/ax_nodump.c): built ONCE per run into the run's private scratch
# dir and handed to every run.sh as $AX_NODUMP_OBJ (add it to the test's link line). A failed build only warns.
if [ -f "$ROOT/tests/common/ax_nodump.c" ] && $CC -O2 -c -o "$T/ax_nodump.o" "$ROOT/tests/common/ax_nodump.c" 2>"$T/ax_nodump.err"; then
  AX_NODUMP_OBJ=$T/ax_nodump.o; export AX_NODUMP_OBJ
else
  unset AX_NODUMP_OBJ
  echo "run-all: warning: could not build tests/common/ax_nodump.o with $CC; AX_NODUMP_OBJ is not set" >&2
  [ -s "$T/ax_nodump.err" ] && sed 's/^/  /' "$T/ax_nodump.err" >&2
fi

pass=0; fail=0; skip=0

# run_one <name> <command...>
run_one() {
  name=$1; shift
  AX_TMP=$T/$name; mkdir -p "$AX_TMP"; log=$T/$name.log
  AX_TMP=$AX_TMP TMPDIR=$AX_TMP AX_CACHE=$AX_TMP \
    timeout -k 5 "$TEST_TIMEOUT" "$@" >"$log" 2>&1 9>&- &
  child=$!
  wait "$child"; rc=$?
  child=
  case $rc in
    0)   pass=$((pass+1)); echo "PASS  $name" ;;
    77)  skip=$((skip+1)); echo "SKIP  $name ($(tail -n 1 "$log" 2>/dev/null))" ;;
    124|137) fail=$((fail+1)); echo "FAIL  $name (timeout after ${TEST_TIMEOUT}s)"; tail -n 20 "$log" | sed 's/^/      /' ;;
    *)   fail=$((fail+1)); echo "FAIL  $name (exit $rc)"; tail -n 20 "$log" | sed 's/^/      /' ;;
  esac
  rm -rf "$AX_TMP" "$log"
}

DIR=${AX_HOST_TESTS_DIR:-tests/host}
for r in $(ls -d "$DIR"/*/run.sh 2>/dev/null | sort); do
  d=$(dirname "$r"); run_one "$(basename "$d")" sh "$r"
done
if [ -z "$AX_HOST_TESTS_DIR" ]; then
  run_one printk sh "$ROOT/tests/host/run-all.sh" --printk
  [ -f tests/serial/run.sh ] && run_one serial sh tests/serial/run.sh
fi

echo "host tests: $pass passed, $fail failed, $skip skipped"
[ "$fail" -eq 0 ]
