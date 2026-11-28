#!/usr/bin/env bash
# make -j: every goal runs exactly once, none lost, failures still propagate.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
mk_env STUB_SLEEP=0.3 -- -j8 iso run test
assert_rc_zero "make -j8 iso run test exits 0" $RC
assert_eq "mkiso ran once"    1 "$(calls mkiso)"
assert_eq "run-qemu ran once" 1 "$(calls run-qemu)"
assert_eq "axv-test ran once" 1 "$(calls axv-test)"
: > "$LOG"; mk_env STUB_SLEEP=0.2 -- -j"$(nproc)" iso iso iso
assert_eq "repeated goal iso under -j runs once" 1 "$(calls mkiso)"
: > "$LOG"; mk_env STUB_RC=1 STUB_SLEEP=0.1 -- -j8 -k iso test
assert_rc_nonzero "make -j8 -k fails if delegates fail" $RC
: > "$LOG"; mk_env STUB_SLEEP=0.1 -- -j8 clean iso
# clean and iso racing is the caller's problem; just require that make terminates and reports honestly
[ "$RC" -eq 0 ] || [ "$RC" -eq 2 ] && pass "make -j8 clean iso terminates cleanly (rc=$RC)" || fail "unexpected rc $RC"
finish
