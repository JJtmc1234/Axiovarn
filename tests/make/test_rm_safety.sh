#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# SAFETY: our dangerous-value clean tests rely on a shim named `rm` on PATH. That only works if the Makefile and
# make/*.mk delete via a command literally named rm. Fail loudly if any recipe uses /bin/rm, $(RM), find -delete,
# unlink, rmdir, shred, rsync, git clean, python -c, ...: then those tests would delete for real.
. "$(dirname "$0")/lib.sh"
hits=$(rm_safety_scan)
if [ -z "$hits" ]; then pass "no recipe deletes through anything but a plain 'rm' (shim-rm tests are safe)"
else fail "DANGER: deletion not via plain rm; shim-based clean tests are disabled until reviewed" "$hits"; fi
# positive control: the clean/distclean recipes really do call a plain `rm` (otherwise the shim proves nothing)
new_sandbox || { finish; exit 1; }
mkdir -p "$SB/shim" "$SB/build"; printf '#!/bin/sh\necho "$@" >> "%s/rm.log"\nexit 0\n' "$SB" > "$SB/shim/rm"; chmod +x "$SB/shim/rm"
: > "$SB/rm.log"; OUT=$(cd "$SB" && PATH="$SB/shim:$PATH" make clean 2>&1); RC=$?
assert_rc_zero "make clean with shim rm exits 0" $RC
assert_contains "make clean called the plain rm on build" "$(cat "$SB/rm.log")" "build"
: > "$SB/rm.log"; OUT=$(cd "$SB" && PATH="$SB/shim:$PATH" make distclean 2>&1); RC=$?
assert_contains "make distclean called the plain rm on .config" "$(cat "$SB/rm.log")" ".config"
# the scanner itself must be able to see the dangerous forms (mutation check of the check)
mkdir -p "$SB/fake/make"; ROOT_SAVE=$AX_ROOT; AX_ROOT=$SB/fake
for bad in 'clean: ; /bin/rm -rf $(BUILD)' 'clean: ; $(RM) -r $(BUILD)' 'clean: ; find $(BUILD) -delete' 'clean: ; find $(BUILD) -exec rm -rf {} +' 'clean: ; rmdir $(BUILD)' 'clean: ; git clean -fdx' 'clean: ; python3 -c "import shutil"'; do
  printf '%s\n' "$bad" > "$SB/fake/Makefile"
  [ -n "$(rm_safety_scan)" ] && pass "scanner flags: $bad" || fail "scanner MISSES: $bad"
done
printf '%s\n' '# $(RM) in a comment is fine' 'clean: ; rm -rf -- $(BUILD)' > "$SB/fake/Makefile"
[ -z "$(rm_safety_scan)" ] && pass "scanner accepts plain rm and ignores comments" || fail "scanner false positive"
AX_ROOT=$ROOT_SAVE
finish
