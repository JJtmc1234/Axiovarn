#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Proves lib.sh cleanup only ever removes what lib.sh created. Plants sentinel files/dirs in the caller's directory,
# in the private scratch base and in the default base, then runs real scripts that source lib.sh: one that passes, one
# with a failing assertion, one killed by SIGTERM, one with hostile names (spaces, *, ?, [, leading '-') and hostile
# cleanup entries. Sentinels must survive and no sandbox may leak. Everything lives in a private mktemp dir under
# ${AX_TEST_TMP:-~/.cache/axiovarn}; the only rm -rf here is on that dir (marker + direct-child checked).
# AX_HYG_LIB=<path> points the test at another lib.sh (used to prove the test fails on a mutant with the old unquoted rm).
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
LIB=${AX_HYG_LIB:-$here/lib.sh}
P=0; F=0
ok()  { P=$((P+1)); echo "  ok   - $1"; }
bad() { F=$((F+1)); echo "  FAIL - $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/         | /'; return 0; }
check() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "expected: $2
actual:   $3"; fi; }

BASE0=${AX_TEST_TMP:-$HOME/.cache/axiovarn}
mkdir -p -- "$BASE0" && BASE0=$(cd -P -- "$BASE0" && pwd -P) || { echo "cannot make $BASE0"; exit 2; }
case $BASE0 in /tmp|/tmp/*|/dev/shm|/dev/shm/*|/|"$HOME") echo "refusing scratch base $BASE0"; exit 2;; esac
W=$(mktemp -d -- "$BASE0/axhyg.XXXXXX") || exit 2
: > "$W/.axhyg-marker"
DEFSENT=()   # exact sentinel paths planted in the default base; removed one by one (never a glob)
cleanup() {
  local p
  for p in ${DEFSENT[@]+"${DEFSENT[@]}"}; do
    case $p in "$HOME/.cache/axiovarn"/.axhyg-sentinel-*) rm -rf -- "$p";; esac
  done
  if [ -n "$W" ] && [ "$(dirname -- "$W")" = "$BASE0" ] && [ -f "$W/.axhyg-marker" ] && [ ! -L "$W" ]; then rm -rf -- "$W"; fi
  return 0
}
trap cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM

mkdir -p "$W/scripts" "$W/caller" "$W/fakehome"
# ---- sentinels in the caller's directory (the cwd of every script run below)
plant() { # DIR: a sentinel file and a sentinel dir with content, plus hostile-named ones
  mkdir -p -- "$1/SENT_DIR/inner"; echo keep > "$1/SENT_FILE"; echo keep > "$1/SENT_DIR/inner/f"
  : > "$1/SENT_DIR/.axmake-sandbox"; echo keep > "$1/-rf"; echo keep > "$1/*"; echo keep > "$1/a b"; mkdir -p -- "$1/-dir" "$1/sp ace"; echo keep > "$1/-dir/f"
}
snap() { (cd -- "$1" && find . -mindepth 1 -printf '%p|%y|%s|%T@\n' | sort; find . -type f -print0 | sort -z | xargs -0 cat | cksum); }
plant "$W/caller"; mkdir -p "$W/base"; plant "$W/base"
HOST="$W/-ho stile *?[x] dir"; mkdir -p -- "$HOST"; plant "$HOST"

# ---- scripts under test: real lib.sh, real new_sandbox
cat > "$W/scripts/pass.sh" <<EOF
. "$LIB"; new_sandbox || exit 1
echo "\$AX_TMP" > "\$OUTFILE"; pass "x"; finish
EOF
cat > "$W/scripts/failing.sh" <<EOF
. "$LIB"; new_sandbox || exit 1
echo "\$AX_TMP" > "\$OUTFILE"; assert_eq "deliberate failure" 1 2; finish
EOF
cat > "$W/scripts/term.sh" <<EOF
. "$LIB"; new_sandbox || exit 1
echo "\$AX_TMP" > "\$OUTFILE"; echo \$\$ > "\$OUTFILE.pid"; : > "\$OUTFILE.ready"
sleep 5 & wait \$!
finish
EOF
cat > "$W/scripts/unit.sh" <<EOF
. "$LIB"
ax_mktemp_into GOOD good
mkdir -p "\$AX_TMP/nomark" "\$AX_TMP/deep/er"; : > "\$AX_TMP/deep/.axmake-sandbox"; ln -s "\$CALLER/SENT_DIR" "\$AX_TMP/lnk";
for p in "" / "\$HOME" "\$HOME/" relative "\$CALLER/SENT_DIR" "\$AX_TMP" "\$AX_TMP/nomark" "\$AX_TMP/deep/er" "\$AX_TMP/lnk" "\$AX_TMP/missing" "\$AX_TMP/../x" "\$AX_TMP/./good" '*' -rf; do
  if ax_owned_check "\$p"; then echo "ACCEPTED:\$p"; else echo "refused:\$p"; fi
done
ax_owned_check "\$GOOD" && echo "accepted-own"
EOF
# hostile: appends dangerous entries; exits through ax_cleanup, which must refuse them all and keep every sentinel
cat > "$W/scripts/hostile.sh" <<EOF
. "$LIB"; new_sandbox || exit 1
echo "\$AX_TMP" > "\$OUTFILE"
ax_mktemp_into WEIRD '-we ird *?[a]'               # legit hostile-named child: MUST be removed
mkdir -p "\$AX_TMP/decoy"                            # unmarked child
# (SENT_DIR carries a marker file from plant(): marker but wrong parent)
ln -s "\$CALLER/SENT_DIR" "\$AX_TMP/lnk"; : > "\$AX_TMP/lnk-marker"
AX_EXTRA_CLEAN+=('' '*' '-rf' '-r *' 'relative' "\$CALLER/SENT_DIR" "\$CALLER" "\$HOME" "\$AX_BASE" "\$AX_TMP/decoy" "\$AX_TMP/lnk" "\$AX_TMP/../caller" "\$CALLER/*")
SB_BASE_KEEP=\$SB_BASE
echo "\$WEIRD" > "\$OUTFILE.weird"
exit 0
EOF
cat > "$W/scripts/badsb.sh" <<EOF
. "$LIB"; new_sandbox || exit 1
echo "\$AX_TMP" > "\$OUTFILE"
SB_BASE=\$BADSB          # corrupted value: must be refused, not removed
exit 0
EOF

run() { # NAME [ENV=VAL...] ; runs scripts/NAME.sh with cwd=caller; sets RC, OUT, OUTFILE
  local n=$1; shift; OUTFILE=$W/out.$n; rm -f -- "$OUTFILE" "$OUTFILE.ready" "$OUTFILE.weird"
  OUT=$(cd -- "$W/caller" && env CALLER="$W/caller" OUTFILE="$OUTFILE" "$@" bash "$W/scripts/$n.sh" 2>&1); RC=$?
}
survive() { # LABEL DIR BEFORE
  check "$1: sentinels and directory listing unchanged" "$3" "$(snap "$2")"
}
noleak() { # LABEL FILE-with-AX_TMP-path
  local t; t=$(cat -- "$2" 2>/dev/null)
  if [ -n "$t" ] && [ ! -e "$t" ]; then ok "$1: private scratch dir $(basename -- "$t") removed (no leak)"; else bad "$1: scratch dir leaked or unknown ('$t')"; fi
}

cb=$(snap "$W/caller"); bb=$(snap "$W/base"); hb=$(snap "$HOST")

# ---- 1. passing script, base given by AX_TEST_TMP
run pass AX_TEST_TMP="$W/base"
check "pass: rc 0" 0 "$RC"; survive "pass (caller)" "$W/caller" "$cb"; survive "pass (base)" "$W/base" "$bb"; noleak pass "$OUTFILE"
# ---- 2. failing assertion
run failing AX_TEST_TMP="$W/base"
check "failing assertion: rc 1" 1 "$RC"; survive "failing (caller)" "$W/caller" "$cb"; survive "failing (base)" "$W/base" "$bb"; noleak failing "$OUTFILE"
# ---- 3. killed by SIGTERM mid-run
( cd -- "$W/caller" && env CALLER="$W/caller" OUTFILE="$W/out.term" AX_TEST_TMP="$W/base" bash "$W/scripts/term.sh" >/dev/null 2>&1 ) &
tp=$!; for _ in $(seq 1 100); do [ -e "$W/out.term.ready" ] && break; sleep 0.1; done
kill -TERM "$(cat "$W/out.term.pid")" 2>/dev/null; wait "$tp"; trc=$?
for _ in $(seq 1 50); do t=$(cat "$W/out.term" 2>/dev/null); [ -n "$t" ] && [ ! -e "$t" ] && break; sleep 0.1; done
check "SIGTERM: script ended by the signal (rc 143)" 143 "$trc"; survive "SIGTERM (caller)" "$W/caller" "$cb"; survive "SIGTERM (base)" "$W/base" "$bb"; noleak SIGTERM "$W/out.term"
# ---- 4. default base (no AX_TEST_TMP): sentinels planted by exact name in ~/.cache/axiovarn
DEFBASE=$HOME/.cache/axiovarn; mkdir -p -- "$DEFBASE"; DS=$DEFBASE/.axhyg-sentinel-$$; DEFSENT+=("$DS-file" "$DS-dir"); echo keep > "$DS-file"; mkdir -p -- "$DS-dir"; echo keep > "$DS-dir/f"
run pass AX_TEST_TMP=
[ -f "$DS-file" ] && [ -f "$DS-dir/f" ] && ok "default base: sentinels survive" || bad "default base: sentinel deleted"
check "default base: rc 0" 0 "$RC"; survive "default base (caller)" "$W/caller" "$cb"; noleak "default base" "$OUTFILE"
# ---- 5. no per-agent default path and no /tmp anywhere in lib.sh
n=$(rg -n 'L02-W07|\$\{TMPDIR|/tmp/' "$here/lib.sh" 2>/dev/null | rg -v '^[0-9]+:\s*#|never /tmp|not /tmp|case \$AX_BASE in' | wc -l)
check "lib.sh has no per-agent path, TMPDIR default or /tmp default" 0 "$n"
# ---- 6. pure unit checks of ax_owned_check (no deletion involved)
run unit AX_TEST_TMP="$W/base"
case $OUT in *ACCEPTED:*) bad "ax_owned_check accepted something it must refuse" "$OUT";; *) ok "ax_owned_check refuses '', /, HOME, relative, outside, unmarked, grandchild, symlink, .., globs";; esac
case $OUT in *accepted-own*) ok "ax_owned_check accepts a marked direct child it created";; *) bad "ax_owned_check rejected its own child" "$OUT";; esac
[ "$(printf '%s\n' "$OUT" | grep -c '^refused:')" -eq 15 ] && ok "all 15 hostile candidates reported refused" || bad "expected 15 refusals" "$OUT"
survive "unit (caller)" "$W/caller" "$cb"
# ---- 7. hostile names in the base dir and hostile cleanup entries
run hostile AX_TEST_TMP="$HOST" HOME="$W/fakehome"
check "hostile entries: lib.sh exits 1 and says REFUSING" 1 "$RC"
case $OUT in *"REFUSING to remove"*) ok "hostile entries: loud REFUSING message";; *) bad "hostile entries: no REFUSING message" "$OUT";; esac
survive "hostile (caller; incl. '-rf', '*', 'a b', '-dir')" "$W/caller" "$cb"
survive "hostile (hostile-named base dir)" "$HOST" "$hb"
check "hostile: fakehome untouched" "" "$(ls -A "$W/fakehome")"
noleak hostile "$OUTFILE"
w=$(cat "$OUTFILE.weird" 2>/dev/null); [ -n "$w" ] && [ ! -e "$w" ] && ok "hostile: legit hostile-named child was removed" || bad "hostile: legit child '$w' still exists"
# ---- 8. corrupted SB_BASE values: empty, relative, glob, outside the base, marked-but-outside
for v in "" relative '*' "$W/caller/SENT_DIR" "$W/caller" "$W/fakehome"; do
  run badsb AX_TEST_TMP="$HOST" HOME="$W/fakehome" BADSB="$v"
  check "SB_BASE='$v': refused loudly (rc 1)" 1 "$RC"
  case $OUT in *"REFUSING to remove"*) ok "SB_BASE='$v': REFUSING message printed";; *) bad "SB_BASE='$v': no REFUSING message" "$OUT";; esac
  survive "SB_BASE='$v' (caller)" "$W/caller" "$cb"; survive "SB_BASE='$v' (hostile base)" "$HOST" "$hb"
done

echo "  -- $P passed, $F failed"
[ "$F" -eq 0 ]
