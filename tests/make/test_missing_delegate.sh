#!/usr/bin/env bash
# Missing delegate => clear 'not yet available (owner Lxx)' error and non-zero exit. Never a silent pass.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
rm -f "$SB/scripts/mkiso.sh" "$SB/scripts/run-qemu.sh" "$SB/tests/boot/axv-test"
for tgt in iso run debug test; do
  mk $tgt
  assert_rc_nonzero "make $tgt with missing delegate exits non-zero" $RC
  assert_contains "make $tgt says 'not yet available'" "$OUT" "not yet available"
  assert_contains "make $tgt names an owner (Lxx)" "$OUT" "owner L"
done
# present but not executable counts as not usable, not as a pass
make_stub "$SB/scripts/mkiso.sh" mkiso; chmod -x "$SB/scripts/mkiso.sh"
mk iso; assert_rc_nonzero "make iso with non-executable delegate exits non-zero" $RC
# one missing delegate must not break the others
make_stub "$SB/scripts/run-qemu.sh" run-qemu
mk run; assert_rc_zero "make run works when only run-qemu.sh exists" $RC
finish
