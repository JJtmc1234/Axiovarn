#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# `make modules` is an approved STUB: prints that there are no loadable modules, exits 0, builds nothing.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
snap() { (cd "$SB" && find . -path ./stub.log -prune -o -print | LC_ALL=C sort | xargs -d '\n' stat -c '%n %s %Y' 2>/dev/null); }
before=$(snap); : > "$LOG"
mk modules
assert_rc_zero "make modules exits 0" $RC
assert_contains "make modules says STUB" "$OUT" "STUB"
assert_contains "make modules says there are no loadable modules" "$OUT" "no loadable modules"
assert_eq "make modules ran no delegate and no kernel recipe" 0 "$(wc -l < "$LOG")"
assert_eq "make modules created/changed no files" "$before" "$(snap)"
[ ! -e "$SB/build" ] && pass "make modules did not create build/" || fail "make modules created build/"
mk -n modules; assert_rc_zero "make -n modules exits 0" $RC
mk -j8 modules; assert_rc_zero "make -j8 modules exits 0" $RC
mk modules BUILD=out; assert_rc_zero "make modules BUILD=out exits 0" $RC; [ ! -e "$SB/out" ] && pass "no out/ created" || fail "out/ created"
finish
