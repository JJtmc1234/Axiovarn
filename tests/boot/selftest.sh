#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/selftest.sh - owned by L08-W07.
# Runs tests/boot/axv-test on every W06 fixture and checks that each one is
# classified as expected (JSON outcome AND process exit code). The fixtures
# that must fail are the negative proof: if axv-test ever exits 0 for one of
# them, this selftest fails. Exit 0 only if every check passed.
#
# Env: AXV_TEST (default ./axv-test), FIXDIR (default ./fixtures),
#      FIXEXT (default .img), SELFTEST_TIMEOUT (default 20), SELFTEST_OUT.
set -u
cd "$(dirname "$0")" || exit 2

AXV_TEST=${AXV_TEST:-./axv-test}
FIXDIR=${FIXDIR:-./fixtures/out}
FIXEXT=${FIXEXT:-.img}
TMO=${SELFTEST_TIMEOUT:-20}
# Artifacts live under the cache dir (not /tmp) and are removed at the end
# unless SELFTEST_KEEP=1.
if [ -n "${SELFTEST_OUT:-}" ]; then
  OUT=$SELFTEST_OUT
  mkdir -p "$OUT"
else
  CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/L08-W07
  mkdir -p "$CACHE"
  OUT=$(mktemp -d "$CACHE/selftest.XXXXXX")
  [ -n "${SELFTEST_KEEP:-}" ] || trap 'rm -rf -- "$OUT"' EXIT
fi
mkdir -p "$OUT"

# fixture : expected outcome : expected axv-test exit code
TABLE=(
  "pass:pass:0"
  "skip:pass:0"
  "fail:fail:1"
  "exit-ok:pass:0"
  "exit-fail:fail:1"
  "badcount:fail:1"
  "triple-fault:fail:1"
  "no-end:timeout:2"
  "partial:timeout:2"
  "hang:timeout:2"
)

# Build the fixtures into their default dir so this works on a clean tree.
if [ -z "${SELFTEST_NESTED:-}" ] && [ "$FIXDIR" = ./fixtures/out ]; then
  ./fixtures/build.sh >"$OUT/build.log" 2>&1 || { cat "$OUT/build.log" >&2; echo "selftest: fixtures/build.sh failed" >&2; exit 2; }
fi

[ -x "$AXV_TEST" ] || { echo "selftest: $AXV_TEST missing or not executable" >&2; exit 2; }

nfail=0 npass=0
for row in "${TABLE[@]}"; do
  IFS=: read -r name want_outcome want_rc <<<"$row"
  img="$FIXDIR/$name$FIXEXT"
  if [ ! -f "$img" ]; then
    echo "FAIL $name: fixture image $img missing"; nfail=$((nfail+1)); continue
  fi
  json="$OUT/$name.json"
  "$AXV_TEST" --json --image "$img" --name "$name" --timeout "$TMO" \
      --firmware bios --expect-suite fx --accel auto --run-dir "$OUT/run-$name" >"$json" 2>"$OUT/$name.stderr"
  rc=$?
  got=$(python3 -I -c '
import json,sys
d=json.load(open(sys.argv[1]))
c=d["cases"]
print(c[0]["outcome"] if len(c)==1 else "bad-case-count:%d" % len(c))
' "$json" 2>/dev/null) || got="unparsable-json"
  if [ "$got" = "$want_outcome" ] && [ "$rc" -eq "$want_rc" ]; then
    echo "ok   $name: outcome=$got exit=$rc"; npass=$((npass+1))
  else
    echo "FAIL $name: want outcome=$want_outcome exit=$want_rc, got outcome=$got exit=$rc (see $OUT/$name.stderr)"
    nfail=$((nfail+1))
  fi
done

echo "selftest: $npass ok, $nfail failed (artifacts: $OUT, removed unless SELFTEST_KEEP=1)"

# Negative proof of the selftest itself: against a broken "axv-test" that
# reports pass and exits 0 for everything, this script must fail. Skipped in
# the nested run (SELFTEST_NESTED=1) to avoid recursion.
if [ -z "${SELFTEST_NESTED:-}" ]; then
  fake="$OUT/fake-axv-test"
  printf '%s\n' '#!/bin/sh' \
    'echo '"'"'{"schema":1,"ok":true,"cases":[{"name":"x","outcome":"pass"}]}'"'"'' \
    'exit 0' >"$fake"
  chmod +x "$fake"
  if SELFTEST_NESTED=1 AXV_TEST="$fake" SELFTEST_OUT="$OUT/neg" "$0" >"$OUT/neg.log" 2>&1; then
    echo "FAIL negative proof: selftest passed against an axv-test that always says pass"
    nfail=$((nfail+1))
  else
    echo "ok   negative proof: selftest rejects an axv-test that always says pass"
  fi
fi
[ "$nfail" -eq 0 ]
