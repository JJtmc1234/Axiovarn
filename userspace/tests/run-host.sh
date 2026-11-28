#!/bin/sh
# SPDX-License-Identifier: MIT
# Host runner (validator adopted from W11 3d35e56)
# Host runner + marker validator. Runs each test, then independently re-parses its
# markers and checks: BEGIN first, END last, END counts match the PASS/FAIL/SKIP lines
# seen, exit status agrees with fail count. Exit 0 only if everything is consistent and fail=0.
cd "$(dirname "$0")" || exit 2
BUILD=${BUILD:-build}
TESTS="hello argv_env malloc_free string errno_test stdio"
rc=0
C=${AXV_CACHE:-$HOME/.cache/axiovarn}; mkdir -p "$C"
W=$(mktemp -d "$C/run-host.XXXXXX") || exit 2; trap 'rm -rf "$W"' EXIT   # private; only this dir is removed
out=$W/out
for t in $TESTS; do
  bin="$BUILD/$t"; suite=$t; [ $t = errno_test ] && suite=errno
  [ -x "$bin" ] || { echo "MISSING $bin"; rc=1; continue; }
  case $t in
    argv_env) AXV_VAR=hello "$bin" a b >"$out" 2>/dev/null; st=$? ;;
    stdio)    AXV_TMPFILE=$W/stdio.tmp "$bin" >"$out" 2>/dev/null; st=$? ;;
    *)        "$bin" >"$out" 2>/dev/null; st=$? ;;
  esac
  grep '^AXV-TEST ' "$out" | awk -v suite="$suite" -v st="$st" '
    NR==1 { if ($2!="BEGIN" || $3!=suite) bad("first line not BEGIN " suite) }
    $2=="PASS" { p++; if (index($3, suite".")!=1) bad("case outside suite: " $3) }
    $2=="FAIL" { f++; print "  FAIL " $3 }
    $2=="SKIP" { s++ }
    $2=="END"  { ended=1; endline=$0; if ($3!=suite) bad("END suite mismatch"); n++ }
    ended && $2!="END" { bad("output after END") }
    END {
      if (!ended) bad("no END marker")
      else if (endline != sprintf("AXV-TEST END %s pass=%d fail=%d skip=%d", suite, p, f, s)) bad("END counts disagree: " endline)
      if ((f>0) != (st!=0)) bad("exit status " st " disagrees with fail=" f)
      printf "%-9s pass=%d fail=%d skip=%d exit=%d\n", suite, p, f, s, st
      exit (bad_n>0 || f>0)
    }
    function bad(m) { print "  BAD " m; bad_n++ }' || rc=1
done
# Wait-status oracle for crashing children. Crash-safe: each child sets and verifies
# PR_SET_DUMPABLE 0 before crashing (no core / coredump entry). Plain output, not AXV-TEST.
if [ -x "$BUILD/sigstatus" ]; then echo "== sigstatus"; "$BUILD/sigstatus" || rc=1; fi
[ $rc -eq 0 ] && echo "ALL OK" || echo "FAILURES"
exit $rc
