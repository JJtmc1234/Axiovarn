#!/bin/sh
# SPDX-License-Identifier: MIT
# Self-test of check_serial_log.py on SYNTHETIC logs. Not a kernel test, not QEMU.
set -u
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogser.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
chk="python3 -I tests/klog/check_serial_log.py"
fail=0
expect() { # name want(0|1) file
  $chk "$3" >"$d/out" 2>&1; rc=$?
  if [ "$rc" = "$2" ]; then echo "AXV-TEST PASS klog_selftest.$1"; else echo "AXV-TEST FAIL klog_selftest.$1 # rc=$rc"; cat "$d/out"; fail=1; fi
}
good='{"v":1,"seq":1,"ts":5,"lvl":"info","sub":"boot","cpu":0,"msg":"hi"}'
printf 'noise\r\n%s\r\n{"v":1,"seq":2,"ts":6,"lvl":"warn","sub":"b","cpu":0,"msg":"a\\"b","trunc":true}\r\nmore\r\n' "$good" >"$d/ok"
expect good 0 "$d/ok"
printf '{"v":1,"seq":1,"ts":5,"lvl":"panic","sub":"core","cpu":0,"msg":"x"}\n' >"$d/panic"; expect panic_level 0 "$d/panic"
printf 'boot only, no dump\n' >"$d/none";                                  expect no_records 1 "$d/none"
printf '%s\n{"v":1,"seq":3,"ts":6,"lvl":"info","sub":"b","cpu":0,"msg":"x"}\n' "$good" >"$d/gap"; expect seq_gap 1 "$d/gap"
printf '{"seq":1,"v":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x"}\n' >"$d/vorder"; expect v_not_first 1 "$d/vorder"
printf '{"v":2,"seq":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x"}\n' >"$d/v2";    expect wrong_v 1 "$d/v2"
printf '{"v":1,"seq":1,"ts":5,"lvl":"loud","sub":"b","cpu":0,"msg":"x"}\n' >"$d/lvl";   expect bad_level 1 "$d/lvl"
printf '{"v":1,"seq":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x\ty"}\n' >"$d/ctl"; expect raw_tab_in_string 1 "$d/ctl"
printf '{"v":1,"seq":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x\377"}\n' >"$d/utf"; expect invalid_utf8 1 "$d/utf"
printf '{"v":1,"seq":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x"\n' >"$d/trunc";  expect truncated_line 1 "$d/trunc"
printf '{"v":1,"seq":1,"ts":5,"lvl":"info","sub":"b","cpu":0,"msg":"x","trunc":false}\n' >"$d/tf"; expect trunc_false 1 "$d/tf"
exit $fail
