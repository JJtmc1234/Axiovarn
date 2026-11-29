#!/bin/sh
# SPDX-License-Identifier: MIT
# test_runall.sh - tests of tests/host/net/run.sh's discovery and exit-code rules (T033, L10-W02). HOST-MODEL.
# Builds a private tree under $AX_TMP: a COPY of run.sh, a stub build_and_run.sh (the S0 script, exit code from $STUB_S0_RC)
# and fake sN_build.sh scripts, then runs the copy. The real scripts are never run here (no recursion) and the repo is not written.
#   test_runall.sh [ROOT]   ROOT = tree whose run.sh is tested (default: the repo).  Exit 0 iff no FAIL.
set -u
ROOT=$(cd "${1:-$(dirname "$0")/../../..}" && pwd -P) || exit 2
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
B=$(mktemp -d "$PARENT/net-runall.XXXXXX") || exit 2
trap 'rm -rf "$B"' EXIT INT TERM
N=$B/tests/host/net
mkdir -p "$N" || exit 2
cp "$ROOT/tests/host/net/run.sh" "$N/run.sh"
printf '#!/bin/sh\necho s0-ran >> "$ORDER_LOG"\nexit ${STUB_S0_RC:-0}\n' > "$N/build_and_run.sh"
fail=0
res() { if [ "$2" = ok ]; then echo "AXV-TEST PASS runall.$1"; else echo "AXV-TEST FAIL runall.$1"; fail=1; fi; }
fake() { printf '#!/bin/sh\necho %s-ran >> "$ORDER_LOG"\nexit %s\n' "$1" "$2" > "$N/$1_build.sh"; }
clean() { for f in "$N"/s[0-9]*_build.sh; do [ -e "$f" ] && rm -f "$f"; done; : > "$B/order"; }
run() { ORDER_LOG=$B/order STUB_S0_RC=${1:-0} NET_SLICE_TIMEOUT=${TMO:-20} sh "$N/run.sh" > "$B/out" 2>&1; echo $?; }
export ORDER_LOG=$B/order

clean; r=$(run);                      [ "$r" = 0 ] && ok=ok || ok=bad; res "s0_only_pass_is_0" $ok
clean; fake s1 0; fake s2 0; r=$(run); [ "$r" = 0 ] && ok=ok || ok=bad; res "all_pass_is_0" $ok
clean; fake s1 0; fake s9 1; r=$(run); [ "$r" = 1 ] && ok=ok || ok=bad; res "failing_s9_makes_run_fail" $ok
grep -q 'FAIL net_run.s9' "$B/out" && ok=ok || ok=bad; res "failure_is_named_in_output" $ok
clean; fake s1 0; fake s9 0; r=$(run); [ "$r" = 0 ] && ok=ok || ok=bad; res "neg_passing_s9_does_not_fail_run" $ok
clean; fake s1 77; r=$(run);           [ "$r" = 0 ] && ok=ok || ok=bad; res "skip_plus_s0_pass_is_0" $ok
clean; fake s1 77; r=$(run 77);       [ "$r" = 77 ] && ok=ok || ok=bad; res "all_skip_is_77" $ok
clean; fake s1 77; fake s2 1; r=$(run 77); [ "$r" = 1 ] && ok=ok || ok=bad; res "skip_never_hides_failure" $ok
clean; r=$(run 1);                     [ "$r" = 1 ] && ok=ok || ok=bad; res "s0_failure_fails_run" $ok
clean; fake s1 3; r=$(run);            [ "$r" = 1 ] && ok=ok || ok=bad; res "any_nonzero_rc_fails_run" $ok
clean; fake s10 0; fake s2 0; fake s1 0; : > "$B/order"; run >/dev/null
[ "$(tr '\n' ' ' < "$B/order")" = "s0-ran s1-ran s2-ran s10-ran " ] && ok=ok || ok=bad; res "natural_order_s0_s1_s2_s10" $ok
# the glob is s<digits>_build.sh only: other names are not run
clean; printf '#!/bin/sh\nexit 1\n' > "$N/sx_build.sh"; printf '#!/bin/sh\nexit 1\n' > "$N/s1_build.sh.bak"; printf '#!/bin/sh\nexit 1\n' > "$N/s1_helper.sh"
r=$(run); [ "$r" = 0 ] && ok=ok || ok=bad; res "non_matching_names_are_ignored" $ok
rm -f "$N/sx_build.sh" "$N/s1_build.sh.bak" "$N/s1_helper.sh"
clean; printf '#!/bin/sh\nsleep 30\n' > "$N/s1_build.sh"; r=$(TMO=1 run 0); [ "$r" = 1 ] && ok=ok || ok=bad; res "hanging_slice_times_out_and_fails" $ok
grep -q 'timeout' "$B/out" && ok=ok || ok=bad; res "timeout_is_named_in_output" $ok
[ $fail = 0 ] && exit 0 || exit 1
