#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Timeout validation, SMOKE ONLY last line, ISO overrides outside BUILD, flags stamps. Owner: L02-W06.
# Uses lib.sh from L02-W07. Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_robustness.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

KLOG=$SB/kernel.log
printf '%s\n' '$(KERNEL):' \
  '	@mkdir -p $(dir $@) && echo "kernel BUILD=$(BUILD) CFLAGS=[$(CFLAGS)]" >> '"$KLOG"' && echo k > $@' \
  > "$SB/kernel/Makefile.inc"
cat > "$SB/scripts/mkiso.sh" <<EOF
#!/bin/sh
echo "mkiso ISO=\$ISO BOOT_TIMEOUT=\${BOOT_TIMEOUT-unset}" >> "$LOG"
mkdir -p "\$(dirname "\$ISO")" && echo iso > "\$ISO"
EOF
cat > "$SB/tests/boot/smoke.sh" <<EOF
#!/bin/sh
echo "smoke args=[\$*]" >> "$LOG"
exit \${STUB_RC_smoke:-0}
EOF
cat > "$SB/scripts/run-qemu.sh" <<EOF
#!/bin/sh
echo "run-qemu args=[\$*]" >> "$LOG"
exit \${STUB_RC_run_qemu:-33}
EOF
chmod +x "$SB/scripts/mkiso.sh" "$SB/tests/boot/smoke.sh" "$SB/scripts/run-qemu.sh"
rm -f "$SB/tests/boot/axv-test"      # smoke fallback path
reset() { rm -rf "$SB/build" "$SB/out"; : > "$LOG"; : > "$KLOG"; }
kcount() { grep -c '^kernel ' "$KLOG"; }

# ---- (1) SMOKE_TIMEOUT validation
for bad in abc "" 1.5 "1 2" -5 12345; do
  reset; mk test SMOKE_TIMEOUT="$bad"
  assert_rc_nonzero "SMOKE_TIMEOUT='$bad' is rejected" $RC
  assert_contains "SMOKE_TIMEOUT='$bad' gives a clear message" "$OUT" "SMOKE_TIMEOUT must be a non-negative integer of at most 4 digits"
  assert_eq "SMOKE_TIMEOUT='$bad': smoke.sh not run" 0 "$(calls smoke)"
  assert_eq "SMOKE_TIMEOUT='$bad': rejected before building anything" 0 "$(calls mkiso)"
done
for ok in 0 1 60 9999; do
  reset; mk test SMOKE_TIMEOUT=$ok
  assert_rc_zero "SMOKE_TIMEOUT=$ok accepted" $RC
  assert_contains "SMOKE_TIMEOUT=$ok reaches smoke.sh" "$(grep '^smoke ' "$LOG")" "-t $ok"
done

# ---- (1b) BOOT_TIMEOUT validation (iso, test-iso, test fallback)
for bad in abc 1.5 -1 12345 "1 2"; do
  for tgt in iso test-iso test; do
    reset; mk_env BOOT_TIMEOUT="$bad" -- $tgt
    assert_rc_nonzero "BOOT_TIMEOUT='$bad' rejected by make $tgt" $RC
    assert_contains "BOOT_TIMEOUT='$bad' message for $tgt" "$OUT" "BOOT_TIMEOUT must be digits only (at most 4)"
    assert_eq "BOOT_TIMEOUT='$bad' $tgt: mkiso not run" 0 "$(calls mkiso)"
  done
done
for ok in 0 7 9999; do
  reset; mk_env BOOT_TIMEOUT=$ok -- iso
  assert_rc_zero "BOOT_TIMEOUT=$ok accepted by make iso" $RC
  assert_contains "BOOT_TIMEOUT=$ok reaches mkiso" "$(grep '^mkiso ' "$LOG")" "BOOT_TIMEOUT=$ok"
done
reset; mk_env BOOT_TIMEOUT= -- iso
assert_rc_zero "empty BOOT_TIMEOUT means 'keep config' and is accepted" $RC

# ---- (2) fallback: SMOKE ONLY is the LAST line, on pass and on failure
reset; mk test
assert_rc_zero "fallback passes" $RC
assert_eq "last line on pass" "make test: SMOKE ONLY (banner check, axv-test missing)" "$(printf '%s\n' "$OUT" | tail -n 1)"
assert_contains "old notice still printed" "$OUT" "axv-test not available, using smoke.sh (banner check only)"
reset; mk_env STUB_RC_smoke=2 -- test
assert_rc_nonzero "fallback fails when smoke times out (2)" $RC
# (on failure GNU make itself appends its own "*** Error" trailer; ours is the line right before it)
assert_eq "last line of our output on failure" "make test: SMOKE ONLY (banner check, axv-test missing)" "$(printf '%s\n' "$OUT" | grep -v '^make: \*\*\*' | tail -n 1)"
assert_contains "failure still reports status" "$OUT" "tests/boot/smoke.sh exited with status 2"

# ---- (3) ISO outside BUILD that exists is used as-is, never rebuilt
ax_mktemp_into EXT axmaketest-ext   # removed by lib.sh at exit (its EXIT trap stays installed)
echo "precious" > "$EXT/other.iso"; touch -d '2000-01-01' "$EXT/other.iso"
reset; mk run ISO="$EXT/other.iso"
assert_rc_zero "make run ISO=<external existing> passes (33 = pass)" $RC
assert_eq "external ISO not overwritten by make run" "precious" "$(cat "$EXT/other.iso")"
assert_eq "make run on external ISO ran no mkiso" 0 "$(calls mkiso)"
assert_eq "make run on external ISO built no kernel" 0 "$(kcount)"
assert_contains "run-qemu got the external ISO" "$(grep '^run-qemu ' "$LOG")" "--iso $EXT/other.iso"
assert_contains "as-is note printed" "$OUT" "using existing ISO $EXT/other.iso as-is (outside BUILD=build, not rebuilt)"
reset; mk debug ISO="$EXT/other.iso"
assert_eq "external ISO not overwritten by make debug" "precious" "$(cat "$EXT/other.iso")"
assert_eq "make debug on external ISO ran no mkiso" 0 "$(calls mkiso)"
reset; mk test ISO="$EXT/other.iso"
assert_eq "external ISO not overwritten by make test (smoke)" "precious" "$(cat "$EXT/other.iso")"
assert_contains "smoke fallback uses the external ISO" "$(grep '^smoke ' "$LOG")" "-i $EXT/other.iso"
reset; mk iso ISO="$EXT/other.iso"
assert_rc_nonzero "make iso ISO=<external existing> refuses to rebuild" $RC
assert_contains "refusal message" "$OUT" "refusing to rebuild existing ISO $EXT/other.iso"
assert_eq "refused: file untouched" "precious" "$(cat "$EXT/other.iso")"
assert_eq "refused: mkiso not run" 0 "$(calls mkiso)"
# an ISO INSIDE BUILD is still rebuilt as usual; a non-existent external path is not 'as-is'
reset; mk run
assert_eq "normal make run builds the ISO" 1 "$(calls mkiso)"
assert_not_contains "no as-is note for the normal ISO" "$OUT" "as-is"
reset; mk iso ISO="$EXT/new.iso"
assert_eq "non-existent external ISO is handed to mkiso (mkiso decides)" 1 "$(calls mkiso)"

# ---- (4) flags stamps
reset; mk iso
assert_eq "first build: 1 kernel" 1 "$(kcount)"; assert_eq "first build: 1 mkiso" 1 "$(calls mkiso)"
mk iso
assert_eq "no-op rebuild: kernel not rebuilt" 1 "$(kcount)"; assert_eq "no-op rebuild: mkiso not rerun" 1 "$(calls mkiso)"
mk iso CFLAGS=-DFOO=1
assert_eq "CFLAGS change rebuilds the kernel" 2 "$(kcount)"; assert_eq "CFLAGS change rebuilds the ISO" 2 "$(calls mkiso)"
assert_contains "new CFLAGS seen by the kernel rule" "$(tail -n 1 "$KLOG")" "-DFOO=1"
mk iso CFLAGS=-DFOO=1
assert_eq "same CFLAGS again: no rebuild" 2 "$(kcount)"
mk_env BOOT_TIMEOUT=7 -- iso CFLAGS=-DFOO=1
assert_eq "BOOT_TIMEOUT change rebuilds the ISO" 3 "$(calls mkiso)"; assert_eq "BOOT_TIMEOUT change does not rebuild the kernel" 2 "$(kcount)"
assert_contains "mkiso saw BOOT_TIMEOUT=7" "$(grep '^mkiso ' "$LOG" | tail -n 1)" "BOOT_TIMEOUT=7"
mk_env BOOT_TIMEOUT=7 -- iso CFLAGS=-DFOO=1
assert_eq "same BOOT_TIMEOUT: no rebuild" 3 "$(calls mkiso)"
mk iso CFLAGS=-DFOO=1
assert_eq "BOOT_TIMEOUT back to unset rebuilds the ISO" 4 "$(calls mkiso)"
# test-iso: TEST_CFLAGS / BOOT_TIMEOUT changes rebuild; same values do not
reset; mk test-iso
assert_eq "test-iso first build" 1 "$(calls mkiso)"
mk test-iso
assert_eq "test-iso no-op" 1 "$(calls mkiso)"
mk test-iso TEST_CFLAGS=-DAX_BOOT_TEST=1\ -DX=2
assert_eq "TEST_CFLAGS change rebuilds the test ISO" 2 "$(calls mkiso)"; assert_eq "TEST_CFLAGS change rebuilds the test kernel" 2 "$(kcount)"
mk_env BOOT_TIMEOUT=5 -- test-iso TEST_CFLAGS=-DAX_BOOT_TEST=1\ -DX=2
assert_eq "BOOT_TIMEOUT change rebuilds the test ISO" 3 "$(calls mkiso)"; assert_eq "BOOT_TIMEOUT change leaves the test kernel" 2 "$(kcount)"
# stamps are deterministic and sit in BUILD (removed by clean); -j does not break them
assert_eq "cflags stamp exists in build/test" "yes" "$([ -f "$SB/build/test/.cflags.stamp" ] && echo yes || echo no)"
reset; mk -j8 iso test-iso; assert_rc_zero "make -j8 iso test-iso" $RC
a=$(cat "$SB/build/.cflags.stamp" "$SB/build/.isoflags.stamp"); k=$(kcount); m=$(calls mkiso)
mk -j8 iso test-iso
assert_eq "second -j8 run rebuilds nothing (kernels)" "$k" "$(kcount)"; assert_eq "second -j8 run rebuilds nothing (mkiso)" "$m" "$(calls mkiso)"
assert_eq "stamp content unchanged across runs" "$a" "$(cat "$SB/build/.cflags.stamp" "$SB/build/.isoflags.stamp")"
# ---- empty BOOT_TIMEOUT is NOT handed to mkiso (the real mkiso.sh rejects a set-but-empty value)
cat > "$SB/scripts/mkiso.sh" <<EOF
#!/bin/sh
echo "mkiso ISO=\$ISO BOOT_TIMEOUT=\${BOOT_TIMEOUT-unset}" >> "$LOG"
[ -n "\${BOOT_TIMEOUT+set}" ] && [ -z "\$BOOT_TIMEOUT" ] && { echo "mkiso: BOOT_TIMEOUT must be 1 to 4 digits, got ''" >&2; exit 64; }
mkdir -p "\$(dirname "\$ISO")" && echo iso > "\$ISO"
EOF
for tgt in iso test-iso test; do
  reset; mk_env BOOT_TIMEOUT= -- $tgt
  assert_rc_zero "BOOT_TIMEOUT= (empty) make $tgt works with a strict mkiso" $RC
  assert_not_contains "empty BOOT_TIMEOUT: mkiso never sees a set-empty var ($tgt)" "$OUT" "must be 1 to 4 digits"
done
reset; mk_env BOOT_TIMEOUT= -- test-iso
assert_contains "empty BOOT_TIMEOUT keeps the config value (mkiso sees it unset) for test-iso" "$(grep '^mkiso ' "$LOG")" "BOOT_TIMEOUT=unset"
reset; mk_env BOOT_TIMEOUT= -- iso
assert_contains "empty BOOT_TIMEOUT: mkiso sees it unset for iso" "$(grep '^mkiso ' "$LOG")" "BOOT_TIMEOUT=unset"
reset; mk iso BOOT_TIMEOUT=
assert_rc_zero "BOOT_TIMEOUT= on the make command line works too" $RC
# empty and unset are the same value for the stamp (no pointless rebuild)
reset; mk iso; n=$(calls mkiso); mk_env BOOT_TIMEOUT= -- iso
assert_eq "empty vs unset BOOT_TIMEOUT does not rebuild the ISO" "$n" "$(calls mkiso)"
mk clean; assert_rc_zero "make clean after stamps" $RC
assert_eq "clean removed stamps with build/" "no" "$([ -e "$SB/build" ] && echo yes || echo no)"
finish
