#!/bin/sh
# SPDX-License-Identifier: MIT
# Self-test of check_ts.py on SYNTHETIC logs. Not a kernel test, not QEMU.
# The negative controls (ts all 0, decreasing, constant, too few records) must FAIL.
set -u
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogts.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
chk="python3 -I tests/klog/check_ts.py"
fail=0
expect() { # name want(0|1|2) file [extra args]
  n=$1; w=$2; f=$3; shift 3
  $chk "$f" "$@" >"$d/out" 2>&1; rc=$?
  if [ "$rc" = "$w" ]; then echo "AXV-TEST PASS klog_ts_selftest.$n"; else echo "AXV-TEST FAIL klog_ts_selftest.$n # rc=$rc want $w"; cat "$d/out"; fail=1; fi
}
rec() { printf '{"v":1,"seq":%s,"ts":%s,"lvl":"info","sub":"boot","cpu":0,"msg":"m"}\r\n' "$1" "$2"; }
gen() { # ts list -> records with seq 1..n, console noise around them
  printf 'Axiovarn kernel booted\r\n'; s=1
  for t in "$@"; do rec "$s" "$t"; s=$((s + 1)); done
  printf '[INFO] after dump\r\n'
}
gen 1000 2000 3000 4000 5000 6000 >"$d/good";        expect good_synthetic_steps 0 "$d/good"
gen 1000 1000 1000 2500 2500 9000000 >"$d/eq";       expect equal_neighbours_ok 0 "$d/eq"
gen 120 4000000 83000000 83000100 99000000 >"$d/real"; expect good_calibrated_jump 0 "$d/real"
gen 0 0 0 0 0 0 >"$d/zero";                          expect NEG_all_zero_fails 1 "$d/zero"
gen 0 0 3000 4000 5000 6000 >"$d/lead0";             expect NEG_leading_zero_fails 1 "$d/lead0"
gen 1000 2000 3000 2500 5000 6000 >"$d/back";        expect NEG_decrease_fails 1 "$d/back"
gen 7000 7000 7000 7000 7000 7000 >"$d/const";       expect NEG_constant_fails 1 "$d/const"
gen 1000 2000 3000 >"$d/few";                        expect NEG_too_few_fails 1 "$d/few"
gen 1000 2000 3000 >"$d/few3";                       expect min_records_option 0 "$d/few3" --min-records 3
printf 'boot only, no dump\r\n' >"$d/none";          expect NEG_no_records_fails 1 "$d/none"
printf '%s%s{"v":1,"seq":3,"ts":oops}\r\n' "$(rec 1 10)" "$(rec 2 20)" >"$d/bad"; expect NEG_unparsable_json_fails 1 "$d/bad" --min-records 2
# seq order, not file order, decides: records printed out of order but ts follows seq
{ rec 3 300; rec 1 100; rec 2 200; rec 4 400; rec 5 500; } >"$d/ooo"; expect out_of_file_order_ok 0 "$d/ooo"
$chk >/dev/null 2>&1; [ $? = 2 ] && echo "AXV-TEST PASS klog_ts_selftest.usage_rc2" || { echo "AXV-TEST FAIL klog_ts_selftest.usage_rc2"; fail=1; }
exit $fail
