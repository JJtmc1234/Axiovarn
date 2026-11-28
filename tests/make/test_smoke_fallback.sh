#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# `make test` without tests/boot/axv-test falls back to normal iso + tests/boot/smoke.sh (banner check only).
# With axv-test present it keeps the boot-test-ISO flow. Owner: L02-W06. Uses lib.sh from L02-W07.
# Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_smoke_fallback.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

cat > "$SB/scripts/mkiso.sh" <<EOF
#!/bin/sh
echo "mkiso ISO=\$ISO BUILD=\$BUILD" >> "$LOG"
mkdir -p "\$(dirname "\$ISO")" && echo iso > "\$ISO"
EOF
cat > "$SB/tests/boot/smoke.sh" <<EOF
#!/bin/sh
cd / || exit 90
echo "smoke args=[\$*] SMOKE_ENV_ISO=\$ISO BOOT_TIMEOUT=\${BOOT_TIMEOUT-unset}" >> "$LOG"
exit \${STUB_RC_smoke:-0}
EOF
chmod +x "$SB/scripts/mkiso.sh" "$SB/tests/boot/smoke.sh"
rm -f "$SB/tests/boot/axv-test"
reset() { rm -rf "$SB/build" "$SB/out"; : > "$LOG"; }

# ---- fallback path
reset; mk test
assert_rc_zero "fallback: make test passes when smoke.sh exits 0" $RC
assert_contains "fallback: says axv-test not available" "$OUT" "axv-test not available, using smoke.sh (banner check only)"
s=$(grep '^smoke ' "$LOG")
assert_contains "smoke gets absolute normal ISO" "$s" "-i $SB/build/axiovarn.iso"
assert_contains "smoke gets default timeout 60" "$s" "-t 60"
assert_contains "smoke gets absolute log under build/test-run" "$s" "-l $SB/build/test-run/smoke.log"
assert_contains "smoke env ISO is the normal absolute ISO" "$s" "SMOKE_ENV_ISO=$SB/build/axiovarn.iso"
assert_eq "fallback built only the normal ISO (one mkiso, BUILD=normal)" "1" "$(calls mkiso)"
assert_eq "no boot-test ISO in build/test" "no" "$([ -e "$SB/build/test/axiovarn.iso" ] && echo yes || echo no)"
assert_eq "test-run dir created" "yes" "$([ -d "$SB/build/test-run" ] && echo yes || echo no)"
reset; mk test SMOKE_TIMEOUT=5 BUILD=out
assert_contains "SMOKE_TIMEOUT override" "$(grep '^smoke ' "$LOG")" "-t 5"
assert_contains "BUILD=out: log under out/test-run" "$(grep '^smoke ' "$LOG")" "-l $SB/out/test-run/smoke.log"
reset; mk_env BOOT_TIMEOUT=4 -- test
assert_contains "BOOT_TIMEOUT passes through to smoke" "$(grep '^smoke ' "$LOG")" "BOOT_TIMEOUT=4"

# ---- exit codes: 0 pass, 1 fail, 2 timeout; non-zero => make non-zero + "exited with status N"
for n in 1 2 3 124; do
  reset; mk_env STUB_RC_smoke=$n -- test
  assert_rc_nonzero "fallback: smoke exit $n fails make test" $RC
  assert_contains "fallback: reports 'tests/boot/smoke.sh exited with status $n'" "$OUT" "make test: tests/boot/smoke.sh exited with status $n"
done
reset; mk_env STUB_RC_smoke=33 -- test
assert_rc_nonzero "fallback: 33 is not success for test" $RC

# ---- iso failure stops the fallback; smoke missing => not yet available
reset; printf '#!/bin/sh\nexit 3\n' > "$SB/scripts/mkiso.sh"; mk test
assert_rc_nonzero "fallback: mkiso failure fails make test" $RC
assert_eq "fallback: smoke not run after mkiso failure" 0 "$(calls smoke)"
cat > "$SB/scripts/mkiso.sh" <<EOF
#!/bin/sh
mkdir -p "\$(dirname "\$ISO")" && echo iso > "\$ISO"
EOF
chmod +x "$SB/scripts/mkiso.sh"
reset; rm -f "$SB/tests/boot/smoke.sh"; mk test
assert_rc_nonzero "neither axv-test nor smoke.sh: make test fails" $RC
assert_contains "neither: 'not yet available' naming smoke.sh (owner L06)" "$OUT" "not yet available: tests/boot/smoke.sh does not exist (owner L06)"

# ---- axv-test present: full flow, no smoke
make_stub "$SB/tests/boot/axv-test" axv-test axv_test
make_stub "$SB/tests/boot/smoke.sh" smoke smoke
reset; mk test
assert_rc_zero "axv-test present: make test passes" $RC
assert_eq "axv-test present: axv-test ran" 1 "$(calls axv-test)"
assert_eq "axv-test present: smoke.sh not used" 0 "$(calls smoke)"
assert_not_contains "axv-test present: no fallback notice" "$OUT" "using smoke.sh"
assert_eq "axv-test present: boot-test ISO built in build/test" "yes" "$([ -f "$SB/build/test/axiovarn.iso" ] && echo yes || echo no)"
# non-executable axv-test is an error, not a silent fallback
chmod -x "$SB/tests/boot/axv-test"; reset; mk test
assert_rc_nonzero "non-executable axv-test fails (no silent fallback)" $RC
assert_contains "non-executable axv-test says not executable" "$OUT" "is not executable"
assert_eq "non-executable axv-test: smoke.sh not used" 0 "$(calls smoke)"
finish
