#!/usr/bin/env bash
# clean removes only build/; distclean also removes .config; neither touches source files.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
populate() { mkdir -p "$SB/build/generated/ax" "$SB/build/obj"; echo x > "$SB/build/kernel.elf"; echo x > "$SB/build/generated/ax/autoconf.h"; }
populate; mk clean
assert_rc_zero "make clean exits 0" $RC
[ ! -e "$SB/build" ] && pass "build/ removed" || fail "build/ still exists"
[ -f "$SB/.config" ] && pass ".config kept by clean" || fail "clean removed .config"
[ -f "$SB/keep_source.c" ] && pass "source file kept" || fail "clean removed source"
[ -f "$SB/Makefile" ] && [ -x "$SB/scripts/mkiso.sh" ] && pass "Makefile and scripts kept" || fail "clean removed Makefile/scripts"
mk clean; assert_rc_zero "make clean twice (nothing to clean) exits 0" $RC
populate; mk distclean
assert_rc_zero "make distclean exits 0" $RC
[ ! -e "$SB/build" ] && [ ! -e "$SB/.config" ] && pass "distclean removed build/ and .config" || fail "distclean left build/ or .config"
[ -f "$SB/keep_source.c" ] && [ -f "$SB/Makefile" ] && [ -x "$SB/scripts/mkiso.sh" ] && pass "distclean kept sources" || fail "distclean removed sources"
mkdir -p "$SB/out"; echo x > "$SB/out/kernel.elf"; populate; mk BUILD=out clean
[ ! -e "$SB/out" ] && pass "clean with BUILD=out removes out/" || fail "clean ignored BUILD=out (out/ still exists)"
[ -d "$SB/build" ] && pass "clean with BUILD=out leaves default build/ alone" || fail "clean BUILD=out removed build/ instead of out/"
mk clean >/dev/null; : > "$LOG"; mk clean; assert_eq "clean runs no delegate" 0 "$(wc -l < "$LOG")"
finish
