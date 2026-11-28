#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test for ax/spinlock.h (T034, L04-W04): suite arch_x86_64_spinlock on the BSP.
#   tests/qemu/spinlock.sh [smp-debug-kvm|smp-debug-tcg|up-kvm ...]   (default: all three)
# smp-debug: -DAX_ARCH_ENABLE_SMP=1 -DAX_SPIN_DEBUG, small AX_SPIN_LIMIT, deliberate double lock caught
#            through ax_spin_test_hook (controlled exit, no panic).
# up:        default flags (UP, no debug): debug-only checks report SKIP, the rest must pass.
# Method: the suite is linked in by --wrap=ax_arch_selftest, so no foreign file is edited. Needs
# clang, ld.lld, xorriso, limine, qemu, OVMF (same as tests/qemu/dma.sh). QEMU always runs -display none.
# Pass = suite END with fail=0, the expected skip count, no AXV-TEST FAIL, no PANIC.
# QEMU is stopped by SIGTERM (timeout -s TERM -k 5), never a core-dumping signal. rc 124 is expected
# (the kernel idles after the selftests). Scratch: private mktemp dir under ~/.cache/axiovarn/spinlock-qemu.
set -eu
cd "$(dirname "$0")/../.."
BASE="${AX_TMP:-$HOME/.cache/axiovarn/spinlock-qemu}"
mkdir -p "$BASE"
used=$(du -sk "$BASE" | cut -f1)
[ "$used" -lt 5242880 ] || { echo "scratch $BASE over 5 GB, clean it first" >&2; exit 70; }
for t in kernel/arch/x86_64/test_spinlock.c kernel/arch/x86_64/spin_debug.c kernel/include/ax/spinlock.h scripts/mkiso.sh scripts/run-qemu.sh; do
  [ -f "$t" ] || { echo "AXV-TEST SKIP spinlock.prereq-missing ($t)"; exit 77; }
done
command -v qemu-system-x86_64 >/dev/null 2>&1 || { echo "AXV-TEST SKIP spinlock.no-qemu"; exit 77; }
modes="${*:-smp-debug-kvm smp-debug-tcg up-kvm}"
T=$(mktemp -d "$BASE/run.XXXXXX")
trap 'rm -rf "$T"' EXIT
fail=0
for mode in $modes; do
  case "$mode" in
    smp-debug-kvm) cf="-DAX_ARCH_ENABLE_SMP=1 -DAX_SPIN_DEBUG -DAX_SPIN_LIMIT=4194304"; qf=""; skips=0 ;;
    smp-debug-tcg) cf="-DAX_ARCH_ENABLE_SMP=1 -DAX_SPIN_DEBUG -DAX_SPIN_LIMIT=4194304"; qf="--no-kvm"; skips=0 ;;
    up-kvm)        cf=""; qf=""; skips=7 ;;
    *) echo "unknown mode $mode" >&2; exit 2 ;;
  esac
  B="$T/$mode"; mkdir -p "$B"
  # smp-debug-kvm and smp-debug-tcg share one build
  [ "$mode" = smp-debug-tcg ] && [ -f "$T/smp-debug-kvm/kernel.elf" ] && B="$T/smp-debug-kvm"
  if [ ! -f "$B/kernel.elf" ]; then
    make -s -f kernel/Makefile.inc BUILD="$B" \
      CFLAGS="-DAXV_SELFTEST=1 -DAXV_SPINLOCK_SELFTEST=1 -DAX_ARCH_ENABLE_INTERRUPTS=1 $cf" \
      LDFLAGS=--wrap=ax_arch_selftest "$B/kernel.elf" || { echo "AXV-TEST FAIL spinlock.build ($mode)"; fail=1; continue; }
    BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BOOT_TIMEOUT=0 scripts/mkiso.sh >"$B/mkiso.log" 2>&1 \
      || { echo "AXV-TEST FAIL spinlock.mkiso ($mode), see $B/mkiso.log"; fail=1; continue; }
  fi
  log="$T/$mode.serial.log"; rc=0
  # shellcheck disable=SC2086
  BUILD="$B" ISO="$B/axiovarn.iso" timeout -s TERM -k 5 150 scripts/run-qemu.sh $qf --headless --serial-file "$log" >"$T/$mode.q.out" 2>&1 || rc=$?
  clean="$T/$mode.clean"; sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' "$log" >"$clean" 2>/dev/null || : >"$clean"
  echo "== $mode: qemu rc=$rc (124 = timed out after the kernel idled, expected)"
  grep -a 'arch_x86_64_spinlock' "$clean" | sed 's/^/   /'
  if grep -aq 'AXV-TEST END arch_x86_64_spinlock pass=[0-9]* fail=0 skip='"$skips"'$' "$clean" \
     && ! grep -aq 'AXV-TEST FAIL' "$clean" && ! grep -aq 'PANIC' "$clean"; then
    echo "   $mode: PASS"
  else
    echo "   $mode: FAIL (kept log: $log copied to $BASE/fail-$mode.log)"
    cp "$clean" "$BASE/fail-$mode.log"; fail=1
  fi
done
exit $fail
