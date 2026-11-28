#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Overlay the committed tips of agent/L09-W01..W14 (docs/tools/tests/installer only) into a scratch dir,
# run every installer test there and print per-suite results plus a one-line total.
# Host-only. Never opens a device. Scratch under SCRATCH (default ~/.cache/axiovarn/scratch), removed unless KEEP=1.
# usage: run-overlay.sh   (run from any worktree of the repo)
set -u
# Runs compiled code (tests build and load wguard via cc/ctypes) that can fault. A crash would hit systemd-coredump and
# JJ's desktop (wg1 SIGSEGV, 2026-11-28). Wrapper-then-exec does NOT work (execve resets dumpable) and ulimit -c 0 is
# not enough. Allowed only when every compiled test binary calls prctl(PR_SET_DUMPABLE,0) itself in a constructor before
# main (check-guard-bypass.sh checks this), no test raises SEGV/ABRT/BUS/FPE/ILL, no TSan, and you prove it afterwards
# with `coredumpctl list --since -1min` showing no entry.
[ "${AXIOVARN_ALLOW_COMPILED:-0}" = 1 ] || { echo "run-overlay.sh: refusing to run compiled code (see header). Set AXIOVARN_ALLOW_COMPILED=1 only after check-guard-bypass.sh passes the PR_SET_DUMPABLE constructor rule, and run 'coredumpctl list --since -1min' afterwards." >&2; exit 3; }
SCRATCH=${SCRATCH:-${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}}; mkdir -p "$SCRATCH"
O=$(mktemp -d -p "$SCRATCH" overlay.XXXXXX); [ "${KEEP:-0}" = 1 ] || trap 'rm -rf "$O"' EXIT
tips=""
for n in 01 02 03 04 05 06 07 08 09 10 11 12 13 14; do
  b=agent/L09-W$n; git rev-parse -q --verify "$b" >/dev/null || continue
  tips="$tips W$n:$(git rev-parse --short "$b")"
  for p in docs/installer tools/installer tests/installer; do
    git cat-file -e "$b:$p" 2>/dev/null && git archive "$b" -- "$p" | tar -x -C "$O"
  done
done
echo "tips:$tips"
cd "$O" || exit 2
export TMPDIR="$O/.tmp" AXIOVARN_WORKTREES="$O" W02_DIR="$O/tools/installer" W04_DIR="$O/tools/installer" W05_DIR="$O/tools/installer" W08_DIR="$O/tools/installer/wguard" WGUARD_SRC="$O/tools/installer/wguard" HOME="$O/home"
mkdir -p "$TMPDIR" "$HOME"
ok=0 bad=0 skipped=0
export AXIOVARN_INSTALLER_TOOLS="$O/tools/installer/wguard:$O/tools/installer"
suite() { # label, command...  (unittest-style output)
  lbl=$1; shift; out=$("$@" 2>&1); rc=$?
  sk=$(echo "$out" | rg -o 'skipped=([0-9]+)' -r '$1' | tail -1); sk=${sk:-0}
  ran=$(echo "$out" | rg -o '^Ran ([0-9]+) tests?' -r '$1' | tail -1); ran=${ran:-?}
  if [ $rc -eq 0 ]; then ok=$((ok+1)); else bad=$((bad+1)); fi
  skipped=$((skipped+sk))
  printf '%-62s rc=%s ran=%s skipped=%s%s\n' "$lbl" "$rc" "$ran" "$sk" "$([ "$sk" != 0 ] && [ $rc -eq 0 ] && echo '  VACUOUS-RISK')"
  [ $rc -ne 0 ] && echo "$out" | rg '^(FAIL|ERROR):' | sed 's/^/      /' | head -12
}
[ -f tests/installer/unit/run.sh ] && suite "unit/run.sh (W10 discovery: all of tests/installer/unit)" sh tests/installer/unit/run.sh
[ -d tests/installer/static ] && suite "static (INV-19(a), W10)" python3 -B -m unittest discover -s tests/installer/static
for t in $(fd -e py '^test_' tests/installer -E unit -E static | sort); do
  out=$((cd "$(dirname "$t")" && timeout 300 python3 -B -W error "$(basename "$t")") 2>&1); rc=$?
  sk=$(echo "$out" | rg -o 'skipped=([0-9]+)' -r '$1' | tail -1); sk=${sk:-0}
  ran=$(echo "$out" | rg -o '^Ran ([0-9]+) tests?' -r '$1' | tail -1); ran=${ran:-?}
  if [ $rc -eq 0 ]; then ok=$((ok+1)); else bad=$((bad+1)); fi
  skipped=$((skipped+sk))
  printf '%-62s rc=%s ran=%s skipped=%s%s\n' "$t" "$rc" "$ran" "$sk" "$([ "$sk" != 0 ] && [ $rc -eq 0 ] && echo '  VACUOUS-RISK')"
done
if [ -f tests/installer/wguard/test_wguard.c ]; then
  if cc -Wall -O1 -o "$TMPDIR/wgtest" tests/installer/wguard/test_wguard.c tools/installer/wguard/wguard.c -Itools/installer/wguard 2>"$TMPDIR/cc.err" && (cd "$TMPDIR" && ./wgtest >wg.out 2>&1) && rg -q 'PASSED \(0 failures\)' "$TMPDIR/wg.out"; then
    echo "wguard C test: PASSED (0 failures)"; ok=$((ok+1)); else echo "wguard C test: FAILED or did not build"; bad=$((bad+1)); fi
fi
if [ -f tests/installer/run-qemu-tests.sh ]; then
  bash tests/installer/run-qemu-tests.sh > "$TMPDIR/qemu-runner.log" 2>&1; rc=$?
  echo "run-qemu-tests.sh rc=$rc: $(rg 'summary:' "$TMPDIR/qemu-runner.log" | head -1); QEMU lines: $(rg -c "^QEMU +PASS" "$TMPDIR/qemu-runner.log" || echo 0) pass, $(rg -c "^QEMU +SKIP" "$TMPDIR/qemu-runner.log" || echo 0) skip"
  [ $rc -eq 0 ] && ok=$((ok+1)) || bad=$((bad+1))
fi
echo "TOTAL: suites_ok=$ok suites_failed=$bad tests_skipped=$skipped (skips that exit 0 are marked VACUOUS-RISK)"
[ $bad -eq 0 ]
