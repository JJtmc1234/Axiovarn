#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: scheduler + ring 3 (T008, L05-W08). Pass = QEMU exit 33 and no AXV-TEST FAIL.
# Needs W12 (usermode), L04 (gdt, time), W10 (syscall_dispatch), L06 (boot, limine) in the tree, and
# no kernel/**/tests/*.c (they define main). Output goes to build/sched-user/ (or $TMPDIR-independent
# BUILD=...). Never write under /tmp: use BUILD=~/.cache/axiovarn/<id>/build if the repo is on tmpfs.
set -eu
cd "$(dirname "$0")/../.."
NEG=${1:-}; DEFS=-DAX_SCHED_USER_SELFTEST; B=${BUILD:-build/sched-user}
case "$NEG" in
  "") ;;
  --negative=forkregs) DEFS="$DEFS -DAX_SCHED_USER_NEG_FORKREGS"; B=${B}-neg-forkregs ;;
  *) echo "usage: $0 [--negative=forkregs]" >&2; exit 64 ;;
esac
mkdir -p "$B"; rm -f "$B"/kobj/arch/x86_64/sched_user_selftest.o
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" scripts/mkiso.sh >/dev/null 2>&1
rc=0
ISO="$B/axiovarn.iso" timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST' "$B/serial.log" | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' || true
echo "qemu exit code: $rc (33 = pass)"
# A guest that faults or hangs before its END marker dies silently (triple fault = QEMU reset, or timeout).
# Make that legible: this FAIL line is printed by the runner, it is not in the serial log.
grep -aq 'AXV-TEST END sched_user ' "$B/serial.log" || { echo "AXV-TEST FAIL sched_user.no-end-marker (guest died, reset or hung before finishing; rc=$rc)"; exit 1; }
if [ -n "$NEG" ]; then
  [ "$rc" != 33 ] && grep -aq 'AXV-TEST FAIL sched_user\.' "$B/serial.log" && echo "NEGATIVE CONTROL OK ($NEG detected)"
  exit $?
fi
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
