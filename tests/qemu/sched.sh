#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: scheduler core (T008, L05-W08). Builds into build/sched/ only. Needs clang, ld.lld,
# xorriso, limine, qemu, OVMF (same as scripts/mkiso.sh, scripts/run-qemu.sh).
#   tests/qemu/sched.sh     pass = QEMU exit code 33 (isa-debug-exit 0x10) and no AXV-TEST FAIL
# Enabled via CFLAGS=-DAX_SCHED_SELFTEST LDFLAGS=--wrap=kmain, so kernel/core/main.c is untouched.
# NOTE: kernel/Makefile.inc globs kernel/**/*.c: no kernel/**/tests/*.c (they define main) may be in the tree, and
# preempt.c/waitq.c need L04 time.h (ax_ticks, ax_timer_hz). Negative controls: --negative=pending|suspended.
set -eu
cd "$(dirname "$0")/../.."
# AXV_MAKE / AXV_MKISO: test hooks (tests/host/qemu_runners) to replace make / scripts/mkiso.sh
die() { echo "$(basename "$0"): error: $*" >&2; exit 70; }   # 70 = harness error; never 33 (pass) or 35 (test fail)
if [ -n "${BUILD:-}" ]; then
  case "$BUILD" in /*) ;; *) die "BUILD must be an absolute path (got '$BUILD')" ;; esac
  [ -d "$(dirname "$BUILD")" ] || die "parent of BUILD does not exist: $(dirname "$BUILD")"
fi
NEG=${1:-}; DEFS=-DAX_SCHED_SELFTEST; B=${BUILD:-build/sched}; B0=$B
case "$NEG" in
  "") ;;
  --negative=pending)   DEFS="$DEFS -DAX_SCHED_TEST_NO_PENDING"; B=${B0}-neg-pending ;;
  --negative=suspended) DEFS="$DEFS -DAX_SCHED_TEST_QUEUE_ON_CREATE"; B=${B0}-neg-suspended ;;
  --negative=nofpu)     DEFS="$DEFS -DAX_SCHED_TEST_NO_FPU_SAVE"; B=${B0}-neg-nofpu ;;
  --negative=staleintr) DEFS="$DEFS -DAX_SCHED_TEST_STALE_INTR"; B=${B0}-neg-staleintr ;;
  --negative=badfpu)    DEFS="$DEFS -DAX_SCHED_TEST_BAD_FPU_DEFAULT"; B=${B0}-neg-badfpu ;;
  *) echo "usage: $0 [--negative=pending|suspended|nofpu|staleintr|badfpu]" >&2; exit 64 ;;
esac
mkdir -p "$B" || die "cannot create build dir $B"; rm -f "$B"/kobj/sched/sched_selftest.o "$B"/kobj/sched/sched.o
"${AXV_MAKE:-make}" -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf" || die "kernel build failed"
BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" "${AXV_MKISO:-scripts/mkiso.sh}" >"$B/mkiso.log" 2>&1 || { tail -5 "$B/mkiso.log" >&2; die "scripts/mkiso.sh failed (log: $B/mkiso.log)"; }
rc=0
ISO="$B/axiovarn.iso" timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST' "$B/serial.log" | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' || true
echo "qemu exit code: $rc (33 = pass)"
# A guest that faults or hangs before its END marker dies silently (triple fault = QEMU reset, or timeout).
# Make that legible: this FAIL line is printed by the runner, it is not in the serial log.
grep -aq 'AXV-TEST END sched ' "$B/serial.log" || { echo "AXV-TEST FAIL sched.no-end-marker (guest died, reset or hung before finishing; rc=$rc)"; exit 1; }
if [ -n "$NEG" ]; then   # negative control: must NOT pass, and must say which case failed
  [ "$rc" != 33 ] && grep -aq 'AXV-TEST FAIL sched\.' "$B/serial.log" && echo "NEGATIVE CONTROL OK ($NEG detected)"
  exit $?
fi
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
