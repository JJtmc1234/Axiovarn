#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Missing delegate => "make <t>: not yet available: <path> does not exist|is not executable (owner Lxx)", non-zero.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
rm -f "$SB/scripts/mkiso.sh" "$SB/scripts/run-qemu.sh" "$SB/tests/boot/axv-test"
for tgt in iso run debug test; do
  mk $tgt
  assert_rc_nonzero "make $tgt with missing delegate exits non-zero" $RC
  assert_contains "make $tgt says 'not yet available'" "$OUT" "not yet available"
  assert_contains "make $tgt names an owner (Lxx)" "$OUT" "owner L"
  assert_contains "make $tgt says 'does not exist'" "$OUT" "does not exist"
done
mk iso;  assert_contains "missing mkiso.sh names owner L06" "$OUT" "(owner L06)"
make_stub "$SB/scripts/mkiso.sh" mkiso mkiso
# axv-test missing => `make test` falls back to tests/boot/smoke.sh; with that missing too the error names L06
mk test; assert_rc_nonzero "missing axv-test AND smoke.sh: make test fails" $RC
assert_contains "missing smoke.sh fallback names its path" "$OUT" "tests/boot/smoke.sh does not exist"
assert_contains "missing smoke.sh names owner L06" "$OUT" "(owner L06)"
# with a smoke.sh present the fallback runs and says it is only a banner check
printf '#!/bin/sh\necho "smoke-stub $*"\nexit 0\n' > "$SB/tests/boot/smoke.sh"; chmod +x "$SB/tests/boot/smoke.sh"
mk test; assert_rc_zero "missing axv-test, smoke.sh present: make test runs the fallback" $RC
assert_contains "fallback says axv-test not available" "$OUT" "axv-test not available, using smoke.sh (banner check only)"
assert_contains "fallback ran smoke.sh with -i" "$OUT" "smoke-stub -i /"
printf '#!/bin/sh\nexit 1\n' > "$SB/tests/boot/smoke.sh"; chmod +x "$SB/tests/boot/smoke.sh"
mk test; assert_rc_nonzero "failing smoke.sh fallback fails make test" $RC
rm -f "$SB/tests/boot/smoke.sh"
# an axv-test that exists but is not executable is an error naming L08, never a silent fallback
make_stub "$SB/tests/boot/axv-test" axv-test axv_test; chmod -x "$SB/tests/boot/axv-test"
mk test; assert_rc_nonzero "non-executable axv-test: make test fails" $RC
assert_contains "non-executable axv-test says 'is not executable'" "$OUT" "is not executable"
assert_contains "non-executable axv-test names owner L08" "$OUT" "(owner L08)"
rm -f "$SB/tests/boot/axv-test" "$SB/scripts/mkiso.sh"
# present but not executable counts as not usable, not as a pass
make_stub "$SB/scripts/mkiso.sh" mkiso mkiso; chmod -x "$SB/scripts/mkiso.sh"
mk iso; assert_rc_nonzero "make iso with non-executable delegate exits non-zero" $RC
assert_contains "non-executable delegate says 'is not executable'" "$OUT" "is not executable"
# one missing delegate must not break the others
make_stub "$SB/scripts/mkiso.sh" mkiso mkiso
make_stub "$SB/scripts/run-qemu.sh" run-qemu run_qemu
mk run; assert_rc_zero "make run works when mkiso.sh and run-qemu.sh exist" $RC
finish
