#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# .DELETE_ON_ERROR: a recipe that fails after writing its target must not leave the half-written file behind
# (otherwise the next make would believe the target is up to date).
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
printf '%s\n' '$(KERNEL):' '	@mkdir -p $(dir $@) && echo partial > $@ && exit 1' > "$SB/kernel/Makefile.inc"
mk iso; assert_rc_nonzero "failing kernel recipe makes make iso fail" $RC
[ ! -e "$SB/build/kernel.elf" ] && pass "half-written kernel.elf removed" || fail "half-written build/kernel.elf left behind (no .DELETE_ON_ERROR?)"
: > "$LOG"; mk iso; assert_rc_nonzero "next make iso retries and fails again (no stale target)" $RC
assert_eq "mkiso never ran on the broken kernel" 0 "$(calls mkiso)"
# the ISO: a delegate that wrote the iso and then failed must not leave it
new_sandbox >/dev/null
rm -f "$SB/build/axiovarn.iso"; : > "$LOG"
mk_env STUB_MAKE_ISO=1 STUB_RC_mkiso=1 -- iso
assert_rc_nonzero "mkiso failing after writing the iso: make iso fails" $RC
[ ! -e "$SB/build/axiovarn.iso" ] && pass "half-written axiovarn.iso removed" || fail "half-written axiovarn.iso left behind"
: > "$LOG"; mk iso; assert_rc_zero "next make iso with a good mkiso works" $RC; assert_eq "mkiso ran again" 1 "$(calls mkiso)"
finish
