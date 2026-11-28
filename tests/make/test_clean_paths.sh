#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The sandbox's ABSOLUTE path contains /.worktrees/ and /.git-like/, as real worktrees do. Default clean must
# still work, while BUILD=.git / .worktrees / .worktrees/x are refused. build/ always exists first.
. "$(dirname "$0")/lib.sh"; new_sandbox ".worktrees/.git-like/sb" || { finish; exit 1; }
cd "$SB" && git init -q . && git add Makefile scripts keep_source.c 2>/dev/null; cd - >/dev/null
mkdir -p "$SB/.worktrees/x"
assert_contains "sandbox path contains /.worktrees/" "$SB" "/.worktrees/"
assert_contains "sandbox path contains /.git-like/" "$SB" "/.git-like/"
populate() { mkdir -p "$SB/build/generated/ax"; echo x > "$SB/build/kernel.elf"; }
populate; mk clean
assert_rc_zero "default make clean works inside a /.worktrees/ path" $RC
[ ! -e "$SB/build" ] && pass "build/ removed" || fail "build/ still exists" "$OUT"
[ -f "$SB/Makefile" ] && [ -d "$SB/.git" ] && [ -d "$SB/.worktrees/x" ] && pass ".git, .worktrees and sources untouched" || fail "clean removed something outside build/"
populate; mk -n clean; assert_rc_zero "make -n clean works with build/ present" $RC
for b in ".git" ".worktrees" ".worktrees/x"; do
  populate; mk clean BUILD="$b"
  assert_eq "clean BUILD=$b: rc 2" 2 "$RC"
  assert_contains "clean BUILD=$b: refusing" "$OUT" "refusing"
  [ -d "$SB/$b" ] && pass "$b still exists after refusal" || fail "$b was deleted"
  [ -d "$SB/.git" ] && [ -d "$SB/.worktrees" ] && pass ".git and .worktrees intact" || fail ".git or .worktrees damaged"
done
finish
