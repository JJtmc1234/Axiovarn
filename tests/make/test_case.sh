#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# `make test CASE=<name>[,<name>...]` runs only those axv-test cases; `make test-list` lists them. Owner: L02-W06.
# Uses lib.sh from L02-W07. Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_case.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

mkdir -p "$SB/tests/boot/cases"
for n in boot-smoke kernel-smp kernel-smoke-bios; do echo "# case $n" > "$SB/tests/boot/cases/$n.case"; done
CD=$SB/tests/boot/cases
reset() { rm -rf "$SB/build" "$SB/pwn"; : > "$LOG"; }

# ---- CASE unset: no case arguments at all (axv-test runs everything by default)
reset; mk test
assert_rc_zero "CASE unset: make test passes" $RC
assert_contains "CASE unset: axv-test gets no case args" "$(grep '^axv-test ' "$LOG")" "axv-test args=[]"
reset; mk test CASE=
assert_contains "CASE empty: same as unset" "$(grep '^axv-test ' "$LOG")" "axv-test args=[]"

# ---- one and several cases
reset; mk test CASE=kernel-smp
assert_rc_zero "CASE=kernel-smp passes" $RC
assert_contains "axv-test gets exactly that case (absolute path)" "$(grep '^axv-test ' "$LOG")" "axv-test args=[$CD/kernel-smp.case]"
assert_contains "same flow: test ISO built via test-iso (mkiso ISO under build/test)" "$(grep '^mkiso ' "$LOG")" "ISO=$SB/build/test/axiovarn.iso"
assert_contains "same absolute AXV_ISO env" "$(grep '^axv-test ' "$LOG")" "AXV_ISO=$SB/build/test/axiovarn.iso"
assert_contains "same AXV_BUILD env" "$(grep '^axv-test ' "$LOG")" "AXV_BUILD=$SB/build "
reset; mk test CASE=boot-smoke,kernel-smp
assert_contains "comma separated: both cases in order" "$(grep '^axv-test ' "$LOG")" "args=[$CD/boot-smoke.case $CD/kernel-smp.case]"
reset; mk test CASE="kernel-smp boot-smoke"
assert_contains "space separated: both cases in order" "$(grep '^axv-test ' "$LOG")" "args=[$CD/kernel-smp.case $CD/boot-smoke.case]"
reset; mk test CASE="boot-smoke, kernel-smp"
assert_contains "comma plus space accepted" "$(grep '^axv-test ' "$LOG")" "args=[$CD/boot-smoke.case $CD/kernel-smp.case]"

# ---- exit codes still go through the same handling
reset; mk_env STUB_RC_axv_test=1 -- test CASE=kernel-smp
assert_rc_nonzero "case run: axv-test failure fails make test" $RC
assert_contains "case run: status reported" "$OUT" "tests/boot/axv-test exited with status 1"
reset; mk_env STUB_RC_axv_test=33 -- test CASE=kernel-smp
assert_rc_nonzero "case run: 33 is still not success for test" $RC

# ---- unknown name: clear error listing the cases, nothing built, nothing run
reset; mk test CASE=nonexistent
assert_rc_nonzero "unknown case fails" $RC
assert_contains "unknown case named" "$OUT" "unknown case 'nonexistent'"
assert_contains "available cases listed" "$OUT" "available cases: boot-smoke kernel-smoke-bios kernel-smp"
assert_eq "unknown case: nothing built (mkiso)" 0 "$(calls mkiso)"
assert_eq "unknown case: axv-test not run" 0 "$(calls axv-test)"
assert_eq "unknown case: no kernel or ISO built" "no" "$([ -e "$SB/build/kernel.elf" ] || [ -e "$SB/build/test/kernel.elf" ] && echo yes || echo no)"
reset; mk test CASE=boot-smoke,nonexistent
assert_rc_nonzero "one unknown name among valid ones fails" $RC
assert_eq "partially valid list: still nothing run" 0 "$(calls axv-test)"

# ---- strict names: no paths, no shell injection
for bad in "../x" "a/b" "/etc/passwd" "kernel-smp.case" 'a;touch pwn' 'a$(touch pwn)' 'a`touch pwn`' "a&touch pwn" "a|b" "x'y" 'a"b' "*" "a*" "-rf" ","; do
  reset; mk test CASE="$bad"
  assert_rc_nonzero "bad CASE '$bad' fails" $RC
  assert_eq "bad CASE '$bad': nothing built" 0 "$(calls mkiso)"
  assert_eq "bad CASE '$bad': axv-test not run" 0 "$(calls axv-test)"
  assert_eq "bad CASE '$bad': no injected file" "no" "$([ -e "$SB/pwn" ] || [ -e "$SB/tests/pwn" ] && echo yes || echo no)"
done
reset; mk test CASE="a;touch pwn"
assert_contains "bad name message" "$OUT" "bad case name"
assert_eq "injection attempt created nothing in the sandbox root" "no" "$([ -e "$SB/pwn" ] && echo yes || echo no)"

# ---- test-list
reset; mk test-list
assert_rc_zero "make test-list succeeds" $RC
# (the top Makefile may print a "  GEN build/config.mk" line first when .config exists; ignore those)
assert_eq "test-list prints only the sorted case names" "boot-smoke
kernel-smoke-bios
kernel-smp" "$(printf '%s\n' "$OUT" | grep -v '^  GEN ')"
assert_eq "test-list builds nothing" 0 "$(calls mkiso)"
assert_eq "test-list runs nothing" 0 "$(calls axv-test)"
assert_eq "test-list builds no kernel" "no" "$([ -e "$SB/build/kernel.elf" ] && echo yes || echo no)"
mv "$SB/tests/boot/cases" "$SB/tests/boot/cases.gone"; mk test-list
assert_rc_nonzero "test-list without a cases dir fails clearly" $RC
assert_contains "test-list missing dir says not yet available" "$OUT" "not yet available"
mv "$SB/tests/boot/cases.gone" "$SB/tests/boot/cases"

# ---- fallback (no axv-test): CASE cannot work, fail before building
rm -f "$SB/tests/boot/axv-test"
printf '#!/bin/sh\necho "smoke args=[$*]" >> "%s"\n' "$LOG" > "$SB/tests/boot/smoke.sh"; chmod +x "$SB/tests/boot/smoke.sh"
reset; mk test CASE=kernel-smp
assert_rc_nonzero "fallback: CASE fails" $RC
assert_contains "fallback: explains axv-test is needed" "$OUT" "needs tests/boot/axv-test"
assert_eq "fallback: nothing built" 0 "$(calls mkiso)"
assert_eq "fallback: smoke.sh not run" 0 "$(calls smoke)"
reset; mk test
assert_rc_zero "fallback without CASE still works" $RC
finish
