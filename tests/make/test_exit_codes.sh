#!/usr/bin/env bash
# Honest exit codes: a failing delegate must make make fail; a passing one must make it pass.
# NOTE: GNU make itself returns 2 for any failed recipe, so "unchanged" is checked as
# (a) non-zero overall and (b) the delegate's real code appears in make's output.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
for tgt in iso run debug test; do
  mk_env STUB_RC=0 -- $tgt;  assert_rc_zero "make $tgt passes when delegate exits 0" $RC
  mk_env STUB_RC=1 -- $tgt;  assert_rc_nonzero "make $tgt fails when delegate exits 1" $RC
done
mk_env STUB_RC=2 -- test; assert_rc_nonzero "make test fails on delegate exit 2 (timeout)" $RC
assert_contains "make test output reports the delegate code 2 (Error 2 or exit 2)" "$OUT" "2"
mk_env STUB_RC=1 -- test; assert_contains "make test output mentions failing delegate" "$OUT" "axv-test"
: > "$LOG"; mk_env STUB_RC=1 -- iso test; assert_rc_nonzero "make iso test fails when iso fails" $RC
assert_eq "make iso test did not run the tests after iso failed" 0 "$(calls axv-test)"
finish
