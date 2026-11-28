#!/usr/bin/env bash
# Real make: each target calls its delegate with the env contract from T002-PLAN.md.
# iso/run/debug/test all depend on iso, so mkiso (and the stub kernel rule) run first.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
: > "$LOG"; mk iso;   assert_rc_zero "make iso exits 0" $RC; assert_eq "mkiso called once" 1 "$(calls mkiso)"
assert_eq "make iso did not call run-qemu/axv-test" 0 "$(( $(calls run-qemu) + $(calls axv-test) ))"
assert_contains "kernel stub rule ran, $SB/build/kernel.elf exists" "$([ -f "$SB/build/kernel.elf" ] && echo yes)" yes
: > "$LOG"; mk run;   assert_rc_zero "make run exits 0" $RC
assert_eq "run called mkiso once" 1 "$(calls mkiso)"; assert_eq "run called run-qemu once" 1 "$(calls run-qemu)"
assert_contains "run passes --iso" "$(grep '^run-qemu ' "$LOG")" "--iso build/axiovarn.iso"
: > "$LOG"; mk debug; assert_rc_zero "make debug exits 0" $RC
assert_eq "debug called run-qemu once" 1 "$(calls run-qemu)"
assert_contains "debug passes --debug" "$(grep '^run-qemu ' "$LOG")" "--debug"
: > "$LOG"; mk test; assert_rc_zero "make test exits 0" $RC
assert_eq "test called mkiso once" 1 "$(calls mkiso)"; assert_eq "axv-test called once" 1 "$(calls axv-test)"
line=$(grep '^axv-test ' "$LOG")
assert_contains "axv-test got AXV_ISO"    "$line" "AXV_ISO=build/axiovarn.iso"
assert_contains "axv-test got AXV_BUILD"  "$line" "AXV_BUILD=build"
assert_contains "axv-test got AXV_CONFIG" "$line" "AXV_CONFIG=.config"
assert_contains "axv-test got ISO/KERNEL/BUILD" "$line" "KERNEL=build/kernel.elf BUILD=build"
# overrides on the command line reach the delegate (BUILD=<other dir>)
cp "$SB/.config" "$SB/my.config"; : > "$LOG"; mk test BUILD=out CONFIG=my.config
assert_rc_zero "make test BUILD=out exits 0" $RC
line=$(grep '^axv-test ' "$LOG")
assert_contains "BUILD override reaches AXV_BUILD" "$line" "AXV_BUILD=out"
assert_contains "CONFIG override reaches AXV_CONFIG" "$line" "AXV_CONFIG=my.config"
assert_contains "ISO default follows BUILD override" "$line" "AXV_ISO=out/axiovarn.iso"
[ -f "$SB/out/kernel.elf" ] && pass "kernel built under BUILD=out" || fail "BUILD=out: out/kernel.elf missing"
: > "$LOG"; mk iso ISO=custom.iso; assert_contains "ISO override reaches mkiso env" "$(cat "$LOG")" "ISO=custom.iso"
finish
