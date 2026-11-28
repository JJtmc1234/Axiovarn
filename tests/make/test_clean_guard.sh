#!/usr/bin/env bash
# Guard against destructive clean/distclean. EVERY case here is `make -n` (nothing is deleted); the one real
# clean runs on a sandbox dir. Refusal = rc 2, "refusing to clean|distclean", and no `rm` command printed.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
cd "$SB" && git init -q . && git add Makefile scripts keep_source.c 2>/dev/null; cd - >/dev/null
mkdir -p "$SB/.worktrees" "$SB/sub" "$SB/adir" "$SB/out"; ln -s /usr "$SB/lnk_usr"
OUTSIDE=$(mktemp -d "${TMPDIR:-/tmp}/axbuildout.XXXXXX"); trap 'rm -rf "$SB" "$OUTSIDE"' EXIT

refuse_build() { mk -n clean BUILD="$1"
  assert_eq "clean BUILD='$1' -n: rc 2" 2 "$RC"
  assert_contains "clean BUILD='$1' -n: says refusing to clean" "$OUT" "refusing to clean"
  assert_not_contains "clean BUILD='$1' -n: prints no rm" "$OUT" "rm "; }
accept_build() { mk -n clean BUILD="$1"
  assert_rc_zero "clean BUILD='$1' -n accepted" $RC
  assert_not_contains "clean BUILD='$1' -n: no refusal" "$OUT" "refusing"
  assert_contains "clean BUILD='$1' -n: prints the rm it would run" "$OUT" "rm "; }
refuse_cfg() { mk -n distclean CONFIG="$1"
  assert_eq "distclean CONFIG='$1' -n: rc 2" 2 "$RC"
  assert_contains "distclean CONFIG='$1' -n: says refusing to distclean" "$OUT" "refusing to distclean"
  assert_not_contains "distclean CONFIG='$1' -n: prints no rm" "$OUT" "rm "; }
accept_cfg() { mk -n distclean CONFIG="$1"
  assert_rc_zero "distclean CONFIG='$1' -n accepted" $RC
  assert_not_contains "distclean CONFIG='$1' -n: no refusal" "$OUT" "refusing"; }

for b in "" "/" "/usr" "$HOME" "." ".." "$SB" "scripts" ".git" ".worktrees" "lnk_usr"; do refuse_build "$b"; done
for b in "build" "out" "nonexistent_dir"; do accept_build "$b"; done
# default BUILD (no argument)
mk -n clean; assert_rc_zero "plain make -n clean accepted" $RC
# out-of-tree BUILD needs the marker
refuse_build "$OUTSIDE"
touch "$OUTSIDE/.axiovarn-build"; accept_build "$OUTSIDE"
rm -f "$OUTSIDE/.axiovarn-build"; refuse_build "$OUTSIDE"
mk version BUILD="$OUTSIDE"; assert_rc_zero "make version BUILD=<outside dir> works" $RC
[ -e "$OUTSIDE/.axiovarn-build" ] && pass "make version created the .axiovarn-build marker" || fail "make version did not create the marker"
accept_build "$OUTSIDE"

for c in "" "." ".." "/usr" "../x" "Makefile" "adir" "$SB/Makefile"; do refuse_cfg "$c"; done
for c in ".config" "sub/.cfg"; do accept_cfg "$c"; done

# a real clean (sandbox only) on an accepted out-of-tree dir with marker really removes it, and nothing else
echo x > "$OUTSIDE/kernel.elf"; touch "$OUTSIDE/.axiovarn-build"
mk clean BUILD="$OUTSIDE"; assert_rc_zero "real clean of marked out-of-tree sandbox dir" $RC
[ ! -e "$OUTSIDE" ] && pass "marked out-of-tree dir removed" || fail "marked dir still exists"
[ -f "$SB/Makefile" ] && [ -f "$SB/.config" ] && [ -d /usr ] && pass "sources, .config and /usr untouched" || fail "something outside BUILD vanished"
finish
