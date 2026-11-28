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
NEG=${1:-}; DEFS=-DAX_SCHED_SELFTEST; B=build/sched
case "$NEG" in
  "") ;;
  --negative=pending)   DEFS="$DEFS -DAX_SCHED_TEST_NO_PENDING"; B=build/sched-neg-pending ;;
  --negative=suspended) DEFS="$DEFS -DAX_SCHED_TEST_QUEUE_ON_CREATE"; B=build/sched-neg-suspended ;;
  --negative=nofpu)     DEFS="$DEFS -DAX_SCHED_TEST_NO_FPU_SAVE"; B=build/sched-neg-nofpu ;;
  --negative=staleintr) DEFS="$DEFS -DAX_SCHED_TEST_STALE_INTR"; B=build/sched-neg-staleintr ;;
  --negative=badfpu)    DEFS="$DEFS -DAX_SCHED_TEST_BAD_FPU_DEFAULT"; B=build/sched-neg-badfpu ;;
  *) echo "usage: $0 [--negative=pending|suspended|nofpu|staleintr|badfpu]" >&2; exit 64 ;;
esac
mkdir -p "$B"; rm -f "$B"/kobj/sched/sched_selftest.o "$B"/kobj/sched/sched.o
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" scripts/mkiso.sh >/dev/null 2>&1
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
