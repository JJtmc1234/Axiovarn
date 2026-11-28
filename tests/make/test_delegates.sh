#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Real make: each target calls its delegate with the env contract from T002-PLAN.md.
# iso/run/debug/test all depend on iso, so mkiso (and the stub kernel rule) run first.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
SBR=$(realpath "$SB")   # delegates receive ABSOLUTE paths (W06: axv-test chdirs, a relative ISO would not resolve)
: > "$LOG"; mk iso;   assert_rc_zero "make iso exits 0" $RC; assert_eq "mkiso called once" 1 "$(calls mkiso)"
assert_eq "make iso did not call run-qemu/axv-test" 0 "$(( $(calls run-qemu) + $(calls axv-test) ))"
assert_contains "kernel stub rule ran, $SB/build/kernel.elf exists" "$([ -f "$SB/build/kernel.elf" ] && echo yes)" yes
: > "$LOG"; mk run;   assert_rc_zero "make run exits 0" $RC
assert_eq "run called mkiso once" 1 "$(calls mkiso)"; assert_eq "run called run-qemu once" 1 "$(calls run-qemu)"
l=$(grep '^run-qemu ' "$LOG")
assert_contains "run passes absolute --iso" "$l" "--iso $SBR/build/axiovarn.iso"
assert_contains "run always passes --headless" "$l" "--headless"
assert_not_contains "run does not pass --debug" "$l" "--debug"
: > "$LOG"; mk debug; assert_rc_zero "make debug exits 0" $RC
assert_eq "debug called run-qemu once" 1 "$(calls run-qemu)"
l=$(grep '^run-qemu ' "$LOG")
assert_contains "debug passes --debug" "$l" "--debug"
assert_contains "debug passes absolute --iso" "$l" "--iso $SBR/build/axiovarn.iso"
assert_contains "debug always passes --headless" "$l" "--headless"
: > "$LOG"; mk test; assert_rc_zero "make test exits 0" $RC
assert_eq "test called mkiso once" 1 "$(calls mkiso)"; assert_eq "axv-test called once" 1 "$(calls axv-test)"
line=$(grep '^axv-test ' "$LOG")
# `make test` boots a SEPARATE test ISO built in $(TEST_BUILD)=$(BUILD)/test; AXV_BUILD stays the normal build dir
assert_contains "axv-test got AXV_ISO (test ISO under build/test)"    "$line" "AXV_ISO=$SBR/build/test/axiovarn.iso "
assert_contains "axv-test got AXV_BUILD"  "$line" "AXV_BUILD=$SBR/build "
assert_contains "axv-test got AXV_CONFIG" "$line" "AXV_CONFIG=$SBR/.config "
assert_contains "axv-test got ISO/KERNEL/BUILD" "$line" "KERNEL=$SBR/build/test/kernel.elf BUILD=$SBR/build "
# overrides on the command line reach the delegate (BUILD=<other dir>)
cp "$SB/.config" "$SB/my.config"; : > "$LOG"; mk test BUILD=out CONFIG=my.config
assert_rc_zero "make test BUILD=out exits 0" $RC
line=$(grep '^axv-test ' "$LOG")
assert_contains "BUILD override reaches AXV_BUILD" "$line" "AXV_BUILD=$SBR/out "
assert_contains "CONFIG override reaches AXV_CONFIG" "$line" "AXV_CONFIG=$SBR/my.config "
assert_contains "test ISO follows BUILD override (out/test)" "$line" "AXV_ISO=$SBR/out/test/axiovarn.iso "
[ -f "$SB/out/test/kernel.elf" ] && pass "test kernel built under BUILD=out (out/test)" || fail "BUILD=out: out/test/kernel.elf missing"
rm -rf "$SB/build"; : > "$LOG"; mk test
[ ! -e "$SB/build/kernel.elf" ] && [ -f "$SB/build/test/kernel.elf" ] && pass "make test builds only the test kernel, not the normal one" || fail "make test mixed test and normal kernels in build/"
: > "$LOG"; mk iso ISO=custom.iso; assert_contains "ISO override reaches mkiso env" "$(cat "$LOG")" " ISO=$SBR/custom.iso "
# --headless cannot be switched off from the command line or the environment
for opt in HEADLESS=0 HEADLESS= GUI=1 DISPLAY=:0; do
  : > "$LOG"; mk run $opt; l=$(grep '^run-qemu ' "$LOG")
  assert_contains "make run $opt still passes --headless" "$l" "--headless"
  : > "$LOG"; mk debug $opt; assert_contains "make debug $opt still passes --headless" "$(grep '^run-qemu ' "$LOG")" "--headless"
done
: > "$LOG"; mk_env HEADLESS=0 GUI=1 -- run; assert_contains "env HEADLESS=0 GUI=1 does not remove --headless" "$(grep '^run-qemu ' "$LOG")" "--headless"
# every path the delegate receives is absolute
for v in AXV_ISO AXV_BUILD AXV_CONFIG ISO KERNEL BUILD; do
  val=$(printf '%s\n' "$line" | tr ' ' '\n' | sed -n "s/^$v=//p" | head -1)
  case $val in /*) pass "$v is absolute ($val)";; *) fail "$v is not absolute: '$val'";; esac
done
finish
