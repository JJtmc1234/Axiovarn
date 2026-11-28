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
# ---- safety: clean must refuse dangerous BUILD values and must not even call rm for them ----
# A shim rm first on PATH records its arguments and deletes nothing, so a missing guard can never hurt the host.
mkdir -p "$SB/shim"; printf '#!/bin/sh\necho "$@" >> "%s/rm.log"\nexit 0\n' "$SB" > "$SB/shim/rm"; chmod +x "$SB/shim/rm"
for bad in "/" "" "." ".." "/usr" "$HOME"; do
  : > "$SB/rm.log"
  OUT=$(cd "$SB" && PATH="$SB/shim:$PATH" STUB_LOG=$LOG make clean BUILD="$bad" 2>&1); RC=$?
  assert_rc_nonzero "make clean BUILD='$bad' refuses (non-zero)" $RC
  assert_eq "make clean BUILD='$bad' did not call rm" 0 "$(wc -l < "$SB/rm.log")"
done
for bad in "/" "" "."; do
  : > "$SB/rm.log"
  OUT=$(cd "$SB" && PATH="$SB/shim:$PATH" STUB_LOG=$LOG make distclean CONFIG="$bad" 2>&1); RC=$?
  assert_rc_nonzero "make distclean CONFIG='$bad' refuses (non-zero)" $RC
  assert_eq "make distclean CONFIG='$bad' did not call rm" 0 "$(wc -l < "$SB/rm.log")"
done
finish
