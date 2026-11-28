#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# make -j: every goal runs exactly once, none lost, failures still propagate.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
mk_env STUB_SLEEP=0.3 -- -j8 iso run test
assert_rc_zero "make -j8 iso run test exits 0" $RC
# iso is a dependency of run; `make test` builds its own ISO in build/test (W06), so two mkiso runs, one each.
assert_eq "mkiso ran twice (normal ISO and test ISO)" 2 "$(calls mkiso)"
assert_eq "normal ISO built exactly once" 1 "$(grep -c "^mkiso .*BUILD=$(realpath "$SB")/build LIMINE" "$LOG")"
assert_eq "test ISO built exactly once" 1 "$(grep -c "^mkiso .*BUILD=$(realpath "$SB")/build/test LIMINE" "$LOG")"
assert_eq "run-qemu ran once" 1 "$(calls run-qemu)"
assert_eq "axv-test ran once" 1 "$(calls axv-test)"
: > "$LOG"; mk_env STUB_SLEEP=0.2 -- -j"$(nproc)" iso iso iso
assert_eq "repeated goal iso under -j runs mkiso once" 1 "$(calls mkiso)"
: > "$LOG"; mk_env STUB_RC=1 STUB_SLEEP=0.1 -- -j8 -k iso test
assert_rc_nonzero "make -j8 -k fails if delegates fail" $RC
assert_eq "tests never ran when mkiso failed (-j8 -k)" 0 "$(calls axv-test)"
: > "$LOG"; mk_env STUB_RC_axv_test=1 STUB_SLEEP=0.1 -- -j8 run test
assert_rc_nonzero "make -j8 run test fails when axv-test fails" $RC
finish
