#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Honest exit codes. GNU make cannot return a delegate's exact code: any delegate failure => make exits non-zero
# (2) and stderr says "make <t>: <script> exited with status N". A failing delegate must NEVER give make exit 0.
# Exception (contract amendment): run/debug map status 33 (isa-debug-exit guest pass) to success; test never does.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
script_of() { case $1 in iso) echo scripts/mkiso.sh;; run|debug) echo scripts/run-qemu.sh;; test) echo tests/boot/axv-test;; esac; }
var_of()    { case $1 in iso) echo STUB_RC_mkiso;; run|debug) echo STUB_RC_run_qemu;; test) echo STUB_RC_axv_test;; esac; }
for tgt in iso run debug test; do
  s=$(script_of $tgt); v=$(var_of $tgt)
  : > "$LOG"; mk_env "$v=0" -- $tgt;  assert_rc_zero "make $tgt exits 0 when delegate exits 0" $RC
  for n in 1 2 3 7 64 127 255; do
    mk_env "$v=$n" -- $tgt
    assert_rc_nonzero "make $tgt fails when delegate exits $n" $RC
    assert_contains "make $tgt reports 'make $tgt: $s exited with status $n'" "$OUT" "make $tgt: $s exited with status $n"
  done
done
# 33 = guest pass for run/debug only
for tgt in run debug; do
  mk_env STUB_RC_run_qemu=33 -- $tgt
  assert_rc_zero "make $tgt exits 0 when run-qemu.sh exits 33 (isa-debug-exit pass)" $RC
  assert_contains "make $tgt says guest reported pass" "$OUT" "guest reported pass (isa-debug-exit 33)"
done
mk_env STUB_RC_axv_test=33 -- test; assert_rc_nonzero "make test does NOT map 33 to success" $RC
mk_env STUB_RC_mkiso=33 -- iso;    assert_rc_nonzero "make iso does NOT map 33 to success" $RC
mk_env STUB_RC_mkiso=33 -- run;    assert_rc_nonzero "mkiso exit 33 does not pass make run" $RC
# a failing iso stops everything that depends on it
for tgt in run debug test; do
  : > "$LOG"; mk_env STUB_RC_mkiso=1 -- $tgt
  assert_rc_nonzero "make $tgt fails when mkiso fails" $RC
  assert_eq "make $tgt did not run its delegate after mkiso failed" 0 "$(( $(calls run-qemu) + $(calls axv-test) ))"
done
: > "$LOG"; mk_env STUB_RC_mkiso=1 -- iso test; assert_rc_nonzero "make iso test fails when iso fails" $RC
assert_eq "axv-test never ran after iso failure" 0 "$(calls axv-test)"
# a failing test harness must not be hidden by a later successful goal
mk_env STUB_RC_axv_test=1 -- test iso; assert_rc_nonzero "make test iso still fails when tests fail" $RC
# no kernel rule at all: must fail loudly, not "nothing to be done"
rm -f "$SB/kernel/Makefile.inc"; rm -rf "$SB/build"; : > "$LOG"; mk iso
assert_rc_nonzero "make iso with no kernel rule fails" $RC
assert_contains "missing-kernel error names the kernel file" "$OUT" "kernel.elf"
assert_eq "mkiso not run when kernel rule is missing" 0 "$(calls mkiso)"
finish
