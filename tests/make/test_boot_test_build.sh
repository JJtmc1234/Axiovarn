#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# `make test` builds a separate boot-test kernel+ISO in $(TEST_BUILD) with TEST_CFLAGS via a sub-make,
# then runs axv-test on it. Owner: L02-W06. Uses lib.sh from L02-W07.
# Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_boot_test_build.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

KLOG=$SB/kernel.log
# Kernel rule records the BUILD/CFLAGS/ISO/KERNEL the (sub-)make sees.
printf '%s\n' '$(KERNEL):' \
  '	@mkdir -p $(dir $@) && echo "kernel BUILD=$(BUILD) CFLAGS=[$(CFLAGS)] ISO=$(ISO) KERNEL=$(KERNEL)" >> '"$KLOG"' && echo k > $@' \
  > "$SB/kernel/Makefile.inc"
# mkiso/axv-test stubs record their env, including BOOT_TIMEOUT, and honour STUB_RC_*.
cat > "$SB/scripts/mkiso.sh" <<EOF
#!/bin/sh
echo "mkiso ISO=\$ISO KERNEL=\$KERNEL BUILD=\$BUILD BOOT_TIMEOUT=\${BOOT_TIMEOUT-unset}" >> "$LOG"
[ -n "\$STUB_RC_mkiso" ] && exit \$STUB_RC_mkiso
mkdir -p "\$(dirname "\$ISO")" && echo iso > "\$ISO"
EOF
write_axv() {
cat > "$SB/tests/boot/axv-test" <<EOF
#!/bin/sh
cd / || exit 90
echo "axv-test AXV_ISO=\$AXV_ISO AXV_BUILD=\$AXV_BUILD AXV_CONFIG=\$AXV_CONFIG BOOT_TIMEOUT=\${BOOT_TIMEOUT-unset}" >> "$LOG"
[ -f "\$AXV_ISO" ] || exit 92
exit \${STUB_RC_axv_test:-0}
EOF
chmod +x "$SB/tests/boot/axv-test"
}
write_axv
chmod +x "$SB/scripts/mkiso.sh"

reset() { rm -rf "$SB/build" "$SB/out"; : > "$LOG"; : > "$KLOG"; }

# ---- default
reset; mk test
assert_rc_zero "make test succeeds with stubs" $RC
assert_contains "kernel built under build/test" "$(cat "$KLOG")" "BUILD=build/test "
assert_contains "kernel got TEST_CFLAGS (-DAX_BOOT_TEST=1)" "$(cat "$KLOG")" "-DAX_BOOT_TEST=1"
assert_eq "normal build/kernel.elf not built by make test" "no" "$([ -e "$SB/build/kernel.elf" ] && echo yes || echo no)"
assert_eq "test kernel exists in build/test" "yes" "$([ -f "$SB/build/test/kernel.elf" ] && echo yes || echo no)"
assert_contains "mkiso (sub-make) sees the TEST ISO, not the outer one" "$(grep '^mkiso ' "$LOG")" "ISO=$SB/build/test/axiovarn.iso"
assert_not_contains "mkiso never sees the outer build/axiovarn.iso" "$(grep '^mkiso ' "$LOG")" "ISO=$SB/build/axiovarn.iso"
assert_contains "kernel sub-make ISO override is the test ISO" "$(cat "$KLOG")" "ISO=build/test/axiovarn.iso"
assert_contains "axv-test gets AXV_ISO = abs build/test ISO" "$(grep '^axv-test ' "$LOG")" "AXV_ISO=$SB/build/test/axiovarn.iso"
assert_contains "axv-test gets AXV_BUILD = abs normal build" "$(grep '^axv-test ' "$LOG")" "AXV_BUILD=$SB/build "
assert_contains "axv-test gets AXV_CONFIG abs" "$(grep '^axv-test ' "$LOG")" "AXV_CONFIG=$SB/.config"
assert_eq "test-iso build defaults BOOT_TIMEOUT to 0 for mkiso" "BOOT_TIMEOUT=0" "$(grep '^mkiso ' "$LOG" | grep -o 'BOOT_TIMEOUT=.*')"
assert_eq "axv-test does NOT get the build-only BOOT_TIMEOUT default" "BOOT_TIMEOUT=unset" "$(grep '^axv-test ' "$LOG" | grep -o 'BOOT_TIMEOUT=.*')"

# ---- user CFLAGS kept, TEST_CFLAGS appended; TEST_CFLAGS overridable
reset; mk test CFLAGS=-DFOO=1
assert_contains "user CFLAGS kept" "$(cat "$KLOG")" "-DFOO=1"
assert_contains "TEST_CFLAGS still appended" "$(cat "$KLOG")" "-DAX_BOOT_TEST=1"
reset; mk test TEST_CFLAGS=-DOTHER=2
assert_contains "TEST_CFLAGS override used" "$(cat "$KLOG")" "-DOTHER=2"
assert_not_contains "default TEST_CFLAGS replaced" "$(cat "$KLOG")" "AX_BOOT_TEST"

# ---- BOOT_TIMEOUT passes through untouched (env and command line)
reset; mk_env BOOT_TIMEOUT=7 -- test
assert_contains "BOOT_TIMEOUT=7 reaches mkiso" "$(grep '^mkiso ' "$LOG")" "BOOT_TIMEOUT=7"
assert_contains "BOOT_TIMEOUT=7 reaches axv-test" "$(grep '^axv-test ' "$LOG")" "BOOT_TIMEOUT=7"
reset; mk test BOOT_TIMEOUT=0
assert_contains "BOOT_TIMEOUT=0 (command line) reaches mkiso" "$(grep '^mkiso ' "$LOG")" "BOOT_TIMEOUT=0"

# ---- make test-iso alone: builds the test ISO, runs nothing, needs no axv-test
reset; mk test-iso
assert_rc_zero "make test-iso succeeds" $RC
assert_eq "test-iso built build/test/axiovarn.iso" "yes" "$([ -f "$SB/build/test/axiovarn.iso" ] && echo yes || echo no)"
assert_eq "test-iso ran no axv-test" 0 "$(calls axv-test)"
assert_contains "test-iso kernel has TEST_CFLAGS" "$(cat "$KLOG")" "-DAX_BOOT_TEST=1"
assert_eq "test-iso did not build the normal kernel" "no" "$([ -e "$SB/build/kernel.elf" ] && echo yes || echo no)"
assert_eq "test-iso BOOT_TIMEOUT defaults to 0" "BOOT_TIMEOUT=0" "$(grep '^mkiso ' "$LOG" | grep -o 'BOOT_TIMEOUT=.*')"
reset; mk_env BOOT_TIMEOUT=5 -- test-iso
assert_eq "test-iso BOOT_TIMEOUT from env wins" "BOOT_TIMEOUT=5" "$(grep '^mkiso ' "$LOG" | grep -o 'BOOT_TIMEOUT=.*')"
reset; mk test-iso BOOT_TIMEOUT=9
assert_eq "test-iso BOOT_TIMEOUT from command line wins" "BOOT_TIMEOUT=9" "$(grep '^mkiso ' "$LOG" | grep -o 'BOOT_TIMEOUT=.*')"
reset; mk_env STUB_RC_mkiso=3 -- test-iso
assert_rc_nonzero "make test-iso fails when the sub-make fails" $RC
assert_contains "test-iso failure names the step" "$OUT" "building the boot-test ISO"
reset; chmod -x "$SB/tests/boot/axv-test"; mk test-iso
assert_rc_zero "test-iso does not need an executable axv-test" $RC
chmod +x "$SB/tests/boot/axv-test"
reset; rm -f "$SB/tests/boot/axv-test"; mk test-iso
assert_rc_zero "test-iso works even when axv-test is missing" $RC
write_axv
# normal `iso` is untouched by boot-test flags
reset; mk iso
assert_not_contains "normal iso kernel has no AX_BOOT_TEST" "$(cat "$KLOG")" "AX_BOOT_TEST"
assert_contains "normal iso builds in build/" "$(cat "$KLOG")" "BUILD=build "

# ---- BUILD / TEST_BUILD overrides
reset; mk test BUILD=out
assert_rc_zero "make test BUILD=out succeeds" $RC
assert_contains "BUILD=out puts test build in out/test" "$(cat "$KLOG")" "BUILD=out/test "
assert_contains "axv-test AXV_ISO under out/test" "$(grep '^axv-test ' "$LOG")" "AXV_ISO=$SB/out/test/axiovarn.iso"
reset; mk test TEST_BUILD=build/tb
assert_contains "TEST_BUILD override used" "$(cat "$KLOG")" "BUILD=build/tb "

# ---- failures
reset; mk_env STUB_RC_mkiso=3 -- test
assert_rc_nonzero "make test fails when the test-ISO sub-make fails" $RC
assert_contains "failure message names the sub-make step" "$OUT" "building the boot-test ISO"
assert_eq "axv-test not run after sub-make failure" 0 "$(calls axv-test)"
reset; mk_env STUB_RC_axv_test=1 -- test
assert_rc_nonzero "make test fails when axv-test exits 1" $RC
assert_contains "reports axv-test status" "$OUT" "tests/boot/axv-test exited with status 1"
reset; mk_env STUB_RC_axv_test=33 -- test
assert_rc_nonzero "make test does not map 33 to success" $RC
chmod -x "$SB/tests/boot/axv-test"; reset; mk test
assert_rc_nonzero "non-executable axv-test fails" $RC
assert_contains "non-executable axv-test says not yet available (owner L08)" "$OUT" "not yet available: tests/boot/axv-test is not executable (owner L08)"
assert_eq "non-executable axv-test: no test ISO built first" 0 "$(calls mkiso)"
chmod +x "$SB/tests/boot/axv-test"
# (A MISSING axv-test falls back to smoke.sh: see test_smoke_fallback.sh.)
reset; rm -f "$SB/kernel/Makefile.inc"; mk test
assert_rc_nonzero "no kernel rule: make test fails" $RC
assert_contains "no kernel rule: clear 'not yet available'" "$OUT" "not yet available"

# ---- the normal build tree is not mixed, and clean removes build/test too
cat > "$SB/tests/boot/axv-test" <<EOF
#!/bin/sh
exit 0
EOF
chmod +x "$SB/tests/boot/axv-test"
printf '%s\n' '$(KERNEL):' '	@mkdir -p $(dir $@) && echo k > $@' > "$SB/kernel/Makefile.inc"
reset; mk test; mk clean
assert_rc_zero "make clean after make test" $RC
assert_eq "clean removed build/ including build/test" "no" "$([ -e "$SB/build" ] && echo yes || echo no)"
finish
