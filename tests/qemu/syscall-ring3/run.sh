#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build and run the ring 3 syscall selftest in QEMU, from THIS checkout (main by default).
# Usage: run.sh [--negative | --negative-dispatch | --negative-random | --boot-exit-group | --negative-boot-exit-group] [logdir]
#   (no flag)             expect qemu rc=33 and 'AXV-TEST PASS syscall.ring3_dispatch'
#   --negative            guest reports verdict 1 through reboot(2): expect rc=35 (proves the exit-code path)
#   --negative-dispatch   guest built with a wrong getpid backend (returns 2): expect rc=35 and an 'AXV-TEST FAIL'
#                         printed by the guest check (proves the test can fail on a dispatcher/backend error)
#   --boot-exit-group     REAL boot ops table (-DAX_SYSCALL_BOOT): the ring 3 init ends with exit_group(0) -> boot-only exit slot -> rc 33
#   --negative-boot-exit-group  same, exit_group(7): rc 35 (the status reaches QEMU)
# How it works: `git archive HEAD` of kernel/, boot/, scripts/ is unpacked into the output dir, kernel/core/main.c
# is replaced by tests/qemu/syscall-ring3/main.c and the selftest is added; nothing is taken from other branches.
# Optional overrides (unset by default; set only to test a different base, unreachable ref = hard error):
#   W12_REF=<commit>  overlay kernel/, boot/, scripts/ from this commit (the usermode/fixup base)
#   L04_REF=<commit>  overlay the GDT files (kernel/arch/x86_64/gdt*.c, kernel/include/ax/gdt.h) from this commit
# Never touches a physical disk. Everything is built in a PRIVATE mktemp -d under $AX_TMP (default ~/.cache/axiovarn, never
# /tmp: RAM-backed) and ONLY that directory is removed on EXIT/INT/TERM (KEEP=1 keeps it). The optional [logdir] argument
# (caller-owned, never deleted, no per-agent default) just receives copies of build.log and serial.log.
# VERDICT: the script exits 0 only if QEMU's exit code is the expected one: 33 (guest passed), or 35 for every negative
# control (--negative*, or EXPECT_RC=35 for -D mutations passed through EXTRA_CFLAGS). Anything else (0 = QEMU reset/triple fault
# or the guest never reached isa-debug-exit, 124 = timeout, ...) prints "RESULT: UNEXPECTED" and exits 1: a crash is never a pass.
set -euo pipefail
NEG=""
while [ $# -gt 0 ]; do case "$1" in
  --negative) NEG="verdict"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_VERDICT"; shift ;;
  --negative-random) NEG="random"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_RANDOM"; shift ;;
  --negative-kill) NEG="kill"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_KILL"; shift ;;
  --negative-fixup) NEG="fixup"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_FIXUP"; shift ;;
  --boot-exit-group) EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_SYSCALL_BOOT -DAX_GUEST_EXIT_GROUP"; shift ;;   # T043: REAL boot table, ring 3 init ends with exit_group(0): rc 33
  --negative-boot-exit-group) NEG="boot-exit-group-7"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_SYSCALL_BOOT -DAX_GUEST_EXIT_GROUP -DAX_GUEST_EXIT_CODE=7"; shift ;;   # exit_group(7): rc 35
  --negative-dispatch) NEG="dispatch"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_DISPATCH"; shift ;;
  -*) echo "unknown option $1" >&2; exit 2 ;;
  *) break ;; esac; done
HERE=$(cd "$(dirname "$0")/../../.." && pwd)
LOGDIR=${1:-}
PARENT=${AX_TMP:-$HOME/.cache/axiovarn}
mkdir -p "$PARENT"
OUT=$(mktemp -d "$PARENT/syscall-ring3.XXXXXX")   # private: the only path this script ever deletes
cleanup() { [ "${KEEP:-0}" = 1 ] || rm -rf "${OUT:?}"; }
trap cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
cd "$HERE"
for r in ${W12_REF:-} ${L04_REF:-}; do git rev-parse --verify --quiet "$r^{commit}" >/dev/null || { echo "ERROR: ref '$r' is not reachable in $HERE" >&2; exit 2; }; done
git archive HEAD kernel boot scripts tests/boot/include | tar -x -C "$OUT"
[ -z "${W12_REF:-}" ] || git archive "$W12_REF" kernel boot scripts | tar -x -C "$OUT"
[ -z "${L04_REF:-}" ] || git archive "$L04_REF" kernel/arch/x86_64/gdt.c kernel/arch/x86_64/gdt_encode.c kernel/include/ax/gdt.h | tar -x -C "$OUT"
cp "$HERE/tests/qemu/syscall-ring3/main.c" "$OUT/kernel/core/main.c"
cp "$HERE/tests/qemu/syscall-ring3/selftest.c" "$OUT/kernel/core/syscall_ring3_selftest.c"
cd "$OUT"
make -f kernel/Makefile.inc BUILD="$OUT/build" CFLAGS="-DAX_TEST_BUILD${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}" kernel >"$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; exit 1; }
scripts/mkiso.sh BUILD="$OUT/build" >>"$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log" >&2; exit 1; }
timeout 60 scripts/run-qemu.sh --iso "$OUT/build/axiovarn.iso" --serial-file "$OUT/serial.log" --display none || rc=$?
[ -z "$NEG" ] || echo "NEGATIVE CONTROL ($NEG): expect rc=35 and AXV-TEST FAIL"
echo "qemu rc=${rc:-0} (33 = guest passed via isa-debug-exit 0x10, 35 = guest failed)"
echo "build.log warning lines: $(grep -c 'warning:' "$OUT/build.log" || true)"
if [ -n "$LOGDIR" ]; then mkdir -p "$LOGDIR"; cp "$OUT/build.log" "$OUT/serial.log" "$LOGDIR/" 2>/dev/null || true; fi
echo "---- AXV-TEST lines (full log: ${LOGDIR:-$OUT}/serial.log${LOGDIR:+; without a logdir argument it is deleted on exit, KEEP=1 keeps it}) ----"; grep -a 'AXV-TEST\|ring 3\|booted\|getrandom\|rng_seed\|boot ops' "$OUT/serial.log" | tr -d '\033' | sed 's/\[[0-9;?=]*[a-zA-Z]//g' || true   # no AXV-TEST/booted line (guest died before printing) must not stop the script before the RESULT line
want=${EXPECT_RC:-33}; [ -z "$NEG" ] || want=35
if [ "${rc:-0}" = "$want" ]; then echo "RESULT: OK (qemu rc $want as expected)"
else echo "RESULT: UNEXPECTED qemu rc ${rc:-0}, expected $want (0 = QEMU reset/triple fault or no isa-debug-exit, 124 = timeout)"; exit 1; fi
