#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Framework self-test. Evidence: HOST-TOOL (tests the framework itself on the host; not an oracle for
# Linux behaviour, not QEMU).
# 1) selftest/pass.c: all ok, exit 0.  2) selftest/neg.c: failures MUST be detected
# (fail=8 pass=2 skip=1, exit 1), and neither run may be killed by a signal / dump core.
set -u
. "$(dirname "$0")/common.sh"
W=$(mktemp -d -p "$AXT_CACHE" selftest.XXXXXX 2>/dev/null || { mkdir -p "$AXT_CACHE" && mktemp -d -p "$AXT_CACHE" selftest.XXXXXX; }) || exit 70
case $W in "$AXT_CACHE"/*) trap 'rm -rf "$W"' EXIT ;; *) echo "refusing: $W is not a private mktemp dir under $AXT_CACHE" >&2; exit 70 ;; esac
ulimit -c 0
bad=0
chk() { if eval "$2"; then echo "PASS selftest: $1"; else echo "FAIL selftest: $1"; bad=1; fi; }
for g in pass neg; do
  $AXT_CC $AXT_CFLAGS -Werror "$FW_DIR/selftest/$g.c" -o "$W/$g" || { echo "FAIL selftest: build $g"; exit 1; }
  mkdir "$W/s-$g"; "$W/$g" "$W/s-$g/root" >"$W/$g.out" 2>&1; echo $? >"$W/$g.rc"
done
chk "pass: exit 0" '[ "$(cat $W/pass.rc)" = 0 ]'
chk "pass: SUMMARY pass=8 fail=0 skip=1" 'grep -qx "SUMMARY pass=8 fail=0 skip=1" $W/pass.out'
chk "pass: scratch removed" '[ -z "$(ls -A $W/s-pass)" ]'
# default group discovery: finds sibling dirs, skips framework/
mkdir -p "$W/groups/good" "$W/groups/framework"; cp "$FW_DIR/selftest/pass.c" "$W/groups/good/g.c"; cp "$FW_DIR/selftest/neg.c" "$W/groups/framework/n.c"
AXT_CACHE=$W AXT_GROUPS_DIR=$W/groups bash "$FW_DIR/run-host.sh" >"$W/disc.out" 2>&1; echo $? >"$W/disc.rc"
chk "discovery: finds good/g.c, skips framework/, rc 0" '[ "$(cat $W/disc.rc)" = 0 ] && grep -q "^ok   good-g:" $W/disc.out && ! grep -q "framework-n" $W/disc.out'
# all-skipped group fails unless AXT_ALLOW_ALL_SKIP=1
AXT_CACHE=$W bash "$FW_DIR/run-host.sh" "$FW_DIR/selftest/allskip.c" >"$W/as.out" 2>&1; echo $? >"$W/as.rc"
AXT_CACHE=$W AXT_ALLOW_ALL_SKIP=1 bash "$FW_DIR/run-host.sh" "$FW_DIR/selftest/allskip.c" >"$W/as2.out" 2>&1; echo $? >"$W/as2.rc"
chk "all-skip: fails by default" '[ "$(cat $W/as.rc)" != 0 ] && grep -q "pass=0" $W/as.out'
chk "all-skip: passes with AXT_ALLOW_ALL_SKIP=1" '[ "$(cat $W/as2.rc)" = 0 ]'
# -Werror include-both proof: axt.h + <ax/abi_types.h> + axt_linux.h, no redefinition.
$AXT_CC $AXT_CFLAGS -Werror "$FW_DIR/selftest/includeboth.c" -o "$W/incboth" 2>"$W/incboth.err"; ibrc=$?
chk "include-both: compiles under -Werror" '[ $ibrc = 0 ]'
[ $ibrc = 0 ] && { "$W/incboth" "$W/ib-root" >"$W/incboth.out" 2>&1; chk "include-both: runs, pass=1" 'grep -qx "SUMMARY pass=1 fail=0 skip=0" $W/incboth.out'; }
[ $ibrc = 0 ] || cat "$W/incboth.err"
# run-host.sh timeout: a hanging group (with a hanging child) must be TIMEOUT, rc != 0, no process left.
AXT_CACHE=$W AXT_TIMEOUT=2 bash "$FW_DIR/run-host.sh" "$FW_DIR/selftest/hang.c" >"$W/hang.out" 2>&1; echo $? >"$W/hang.rc"
chk "timeout: reported TIMEOUT" 'grep -q "^TIMEOUT selftest-hang" $W/hang.out'
chk "timeout: rc != 0" '[ "$(cat $W/hang.rc)" != 0 ]'
chk "timeout: no process left" '! pgrep -x selftest-hang >/dev/null'
# AXT_NO_SCRATCH mode: no mkdir/rmdir, scratch tests skip, axt_path() is ENOSYS.
$AXT_CC $AXT_CFLAGS -Werror -DAXT_NO_SCRATCH "$FW_DIR/selftest/noscratch.c" -o "$W/nosc" || { echo "FAIL selftest: build nosc"; exit 1; }
"$W/nosc" >"$W/nosc.out" 2>&1; echo $? >"$W/nosc.rc"
chk "noscratch: exit 0, pass=2 skip=1" '[ "$(cat $W/nosc.rc)" = 0 ] && grep -qx "SUMMARY pass=2 fail=0 skip=1" $W/nosc.out'
chk "noscratch: skip reason" 'grep -q "# SKIP needs scratch fs" $W/nosc.out'
# non-dumpable defense in depth (PR_GET_DUMPABLE read-back only; no fault is ever raised)
$AXT_CC $AXT_CFLAGS -Werror "$FW_DIR/selftest/nodump.c" -o "$W/nodump" || { echo "FAIL selftest: build nodump"; exit 1; }
mkdir "$W/s-nodump"; "$W/nodump" "$W/s-nodump/root" >"$W/nodump.out" 2>&1; echo $? >"$W/nodump.rc"
chk "nodump: runner and fork children non-dumpable, re-arm works" '[ "$(cat $W/nodump.rc)" = 0 ] && grep -qx "SUMMARY pass=3 fail=0 skip=0" $W/nodump.out && ! grep -q "# warning" $W/nodump.out'
chk "neg: exit 1 (not a signal)" '[ "$(cat $W/neg.rc)" = 1 ]'
chk "neg: SUMMARY pass=2 fail=8 skip=1" 'grep -qx "SUMMARY pass=2 fail=8 skip=1" $W/neg.out'
chk "neg: not ok lines present" '[ "$(grep -c "^not ok" $W/neg.out)" = 9 ]'
chk "neg: leak detected" 'grep -q "^not ok 5 leaves_file_in_scratch # .*left files" $W/neg.out'
chk "neg: assert returns early" '! grep -q "not reached" $W/neg.out'
chk "neg: multiple failures counted" 'grep -q "multiple_failures # .*\[+1 more\]" $W/neg.out'
chk "neg: empty test reported" 'grep -q "^not ok 6 empty_test_no_assertions # no assertions" $W/neg.out'
chk "neg: failing fork child detected" 'grep -q "^not ok 7 spawn_child_failure_detected" $W/neg.out && grep -q "# child failure: .*1 == 2" $W/neg.out'
chk "neg: leaked child detected" 'grep -q "^not ok 8 leaked_zombie_child # .*leaked child" $W/neg.out'
chk "neg: stray child reported and killed" 'grep -q "^not ok 11 stray_child_returns_into_runner # forked child returned" $W/neg.out'
chk "neg: no path leak (-ffile-prefix-map)" '! grep -q "$ROOT" $W/neg.out'
# The exit-code checks above are the real "no crash" proof (a signal death would give exit >128 and no
# SUMMARY line). A core-file check is meaningless under ulimit -c 0, so it is not done.
echo "evidence: HOST-TOOL"
exit $bad
