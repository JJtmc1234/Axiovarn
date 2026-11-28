#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: ax_sched_boot_init() (T008, L05-W08). Builds the sched-user selftest with -DAX_SCHED_BOOT so the
# selftest calls ax_sched_boot_init() instead of doing the init steps by hand, then runs the ring 3 programs.
# Pass = QEMU exit 33 and no FAIL. --negative=nousermode skips ax_usermode_init inside ax_sched_boot_init:
# the selftest must FAIL (rc 35). Output goes under $BUILD (default build/sched-boot), never /tmp.
set -eu
cd "$(dirname "$0")/../.."
# AXV_MAKE / AXV_MKISO: test hooks (tests/host/qemu_runners) to replace make / scripts/mkiso.sh
die() { echo "$(basename "$0"): error: $*" >&2; exit 70; }   # 70 = harness error; never 33 (pass) or 35 (test fail)
if [ -n "${BUILD:-}" ]; then
  case "$BUILD" in /*) ;; *) die "BUILD must be an absolute path (got '$BUILD')" ;; esac
  [ -d "$(dirname "$BUILD")" ] || die "parent of BUILD does not exist: $(dirname "$BUILD")"
fi
NEG=${1:-}; DEFS="-DAX_SCHED_USER_SELFTEST -DAX_SCHED_BOOT"; B=${BUILD:-build/sched-boot}
case "$NEG" in
  "") ;;
  --negative=nousermode) DEFS="$DEFS -DAX_SCHED_TEST_BOOT_NO_USERMODE_INIT"; B=${B}-neg-nousermode ;;
  *) echo "usage: $0 [--negative=nousermode]" >&2; exit 64 ;;
esac
mkdir -p "$B" || die "cannot create build dir $B"; rm -f "$B"/kobj/arch/x86_64/sched_user_selftest.o "$B"/kobj/sched/sched_boot.o
"${AXV_MAKE:-make}" -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf" || die "kernel build failed"
BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" "${AXV_MKISO:-scripts/mkiso.sh}" >"$B/mkiso.log" 2>&1 || { tail -5 "$B/mkiso.log" >&2; die "scripts/mkiso.sh failed (log: $B/mkiso.log)"; }
rc=0
ISO="$B/axiovarn.iso" timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST' "$B/serial.log" | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' || true
echo "qemu exit code: $rc (33 = pass)"
grep -aq 'AXV-TEST END sched_user ' "$B/serial.log" || { echo "AXV-TEST FAIL sched_user.no-end-marker (guest died, reset or hung before finishing; rc=$rc)"; exit 1; }
if [ -n "$NEG" ]; then
  [ "$rc" != 33 ] && grep -aq 'AXV-TEST FAIL sched_user\.' "$B/serial.log" && echo "NEGATIVE CONTROL OK ($NEG detected)"
  exit $?
fi
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
