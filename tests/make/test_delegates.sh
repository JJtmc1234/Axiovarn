#!/usr/bin/env bash
# Real make: each target calls its delegate once, with the env contract from T002-PLAN.md.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
mk iso;   assert_rc_zero "make iso exits 0" $RC; assert_eq "mkiso called once" 1 "$(calls mkiso)"
mk run;   assert_rc_zero "make run exits 0" $RC;  assert_eq "run-qemu called" 1 "$(calls run-qemu)"
: > "$LOG"; mk debug; assert_rc_zero "make debug exits 0" $RC
assert_eq "debug called run-qemu once" 1 "$(calls run-qemu)"
assert_eq "debug passes something that differs from run" 1 "$(grep -c -e 'debug' -e 'DEBUG' -e '-s' -e 'gdb' "$LOG")"
: > "$LOG"; mk test; assert_rc_zero "make test exits 0" $RC; assert_eq "axv-test called once" 1 "$(calls axv-test)"
line=$(grep '^axv-test ' "$LOG")
assert_contains "axv-test got AXV_ISO"    "$line" "AXV_ISO=build/axiovarn.iso"
assert_contains "axv-test got AXV_BUILD"  "$line" "AXV_BUILD=build"
assert_contains "axv-test got AXV_CONFIG" "$line" "AXV_CONFIG=.config"
# overrides on the command line reach the delegate
: > "$LOG"; mk test BUILD=out CONFIG=my.config
line=$(grep '^axv-test ' "$LOG")
assert_contains "BUILD override reaches AXV_BUILD" "$line" "AXV_BUILD=out"
assert_contains "CONFIG override reaches AXV_CONFIG" "$line" "AXV_CONFIG=my.config"
assert_contains "ISO default follows BUILD override" "$line" "AXV_ISO=out/axiovarn.iso"
finish
