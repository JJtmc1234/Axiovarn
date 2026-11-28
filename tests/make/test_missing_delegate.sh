#!/usr/bin/env bash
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
mk test; assert_contains "missing axv-test (mkiso present) names owner L08" "$OUT" "(owner L08)"
rm -f "$SB/scripts/mkiso.sh"
# present but not executable counts as not usable, not as a pass
make_stub "$SB/scripts/mkiso.sh" mkiso mkiso; chmod -x "$SB/scripts/mkiso.sh"
mk iso; assert_rc_nonzero "make iso with non-executable delegate exits non-zero" $RC
assert_contains "non-executable delegate says 'is not executable'" "$OUT" "is not executable"
# one missing delegate must not break the others
make_stub "$SB/scripts/mkiso.sh" mkiso mkiso
make_stub "$SB/scripts/run-qemu.sh" run-qemu run_qemu
mk run; assert_rc_zero "make run works when mkiso.sh and run-qemu.sh exist" $RC
finish
