#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# make -n must show what would run, must not run delegates, must not create build output.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
for t in iso run debug test clean; do
  mkdir -p "$SB/build"
  : > "$LOG"; mk -n $t
  assert_rc_zero "make -n $t exits 0" $RC
  assert_eq "make -n $t ran no stub" 0 "$(wc -l < "$LOG")"
done
mk -n iso;  assert_contains "make -n iso mentions mkiso.sh" "$OUT" "mkiso.sh"
mk -n run;  assert_contains "make -n run mentions run-qemu.sh" "$OUT" "run-qemu.sh"
mk -n debug; assert_contains "make -n debug mentions run-qemu.sh" "$OUT" "run-qemu.sh"
mk -n test; assert_contains "make -n test mentions axv-test" "$OUT" "axv-test"
mk -n clean; assert_eq "make -n clean removed nothing" yes "$([ -f "$SB/.config" ] && echo yes)"
mk -n iso; [ ! -e "$SB/build/axiovarn.iso" ] && pass "make -n iso created no iso" || fail "make -n created iso"
finish
