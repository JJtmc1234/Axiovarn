#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Parse-time guards in the top Makefile.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
# clean/distclean must be the ONLY goal (otherwise `make -j8 iso clean` races).
for goals in "iso clean" "clean iso" "-j8 iso clean" "distclean help" "clean distclean" "clean clean"; do
  : > "$LOG"; mkdir -p "$SB/build"; mk $goals
  assert_rc_nonzero "make $goals is refused" $RC
  assert_contains "make $goals: message says clean/distclean must be the only goal" "$OUT" "only goal"
  assert_eq "make $goals ran no delegate" 0 "$(wc -l < "$LOG")"
  [ -d "$SB/build" ] && pass "make $goals left build/ alone" || fail "make $goals deleted build/ despite refusing"
done
mk clean;     assert_rc_zero "make clean alone still works" $RC
mk distclean; assert_rc_zero "make distclean alone still works" $RC
# old GNU make: the Makefile uses grouped targets (&:, needs 4.3). Fake the version via MAKE_VERSION.
new_sandbox >/dev/null; echo 'CONFIG_STUB=y' > "$SB/.config"
mk MAKE_VERSION=4.2.1 help
assert_rc_nonzero "make with MAKE_VERSION=4.2.1 errors" $RC
assert_contains "old-make error says GNU make >= 4.3 required" "$OUT" "GNU make >= 4.3 required"
mk MAKE_VERSION=4.3 help; assert_rc_zero "make with MAKE_VERSION=4.3 is accepted" $RC
mk MAKE_VERSION=4.4.1 help; assert_rc_zero "make with MAKE_VERSION=4.4.1 is accepted" $RC
mk MAKE_VERSION=3.82 help; assert_rc_nonzero "make with MAKE_VERSION=3.82 errors" $RC
finish
