#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build each syscall-compat group (gcc -static -nostdlib -ffreestanding) and run it on the HOST
# Linux. Evidence label: HOST-ORACLE (host Linux behaviour, NOT Axiovarn, NOT QEMU).
# Usage: run-host.sh [group.c ...]   default: every <syscall-compat>/*/*.c except in framework/ (AXT_GROUPS_DIR overrides the parent)
# Logs:  ~/.cache/axiovarn/syscall-compat/logs/<timestamp>/<group>.log  (+ summary.txt)
# Every group run is bounded: AXT_TIMEOUT seconds (default 120). On expiry timeout(1) sends SIGKILL to the
#        whole process group (timeout puts the group in its own pgrp), "TIMEOUT <group>" is printed and the
#        run fails, so a hanging test (or a leaked forked child) can never block a run.
# Exit:  0 only if every group built and ran with fail=0 and a SUMMARY line.
set -u
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
if [ $# -gt 0 ]; then srcs=("$@"); else
  # groups live in sibling dirs of framework/ (override the parent with AXT_GROUPS_DIR); the framework dir
  # itself (self-tests) is excluded by directory name.
  GD=${AXT_GROUPS_DIR:-$FW_DIR/..}
  srcs=(); for f in "$GD"/*/*.c; do [ -f "$f" ] || continue; [ "$(basename "$(dirname "$f")")" = framework ] && continue; srcs+=("$f"); done
fi
[ ${#srcs[@]} -gt 0 ] || { echo "run-host: no group sources found" >&2; exit 66; }
ts=$(date +%Y%m%d-%H%M%S)
LOG="$AXT_CACHE/logs/$ts"; mkdir -p "$LOG" "$AXT_CACHE" || exit 70
W=$(mktemp -d -p "$AXT_CACHE" run-host.XXXXXX) || exit 70
case $W in "$AXT_CACHE"/*) trap 'rm -rf "$W"' EXIT ;; *) echo "refusing: $W is not a private mktemp dir under $AXT_CACHE" >&2; exit 70 ;; esac
ulimit -c 0                       # never leave core dumps
echo "HOST-ORACLE run (host Linux, not QEMU). logs: $LOG"
rc=0; tp=0; tf=0; ts_=0
for src in "${srcs[@]}"; do
  g=$(basename "$(dirname "$src")")-$(basename "$src" .c); log="$LOG/$g.log"
  { echo "# HOST-ORACLE group=$g src=$src"; } >"$log"
  if ! $AXT_CC $AXT_CFLAGS "$src" -o "$W/$g" >>"$log" 2>&1; then
    echo "BUILD-FAIL $g (see $log)"; rc=1; continue
  fi
  mkdir "$W/s-$g"
  { timeout -s KILL "${AXT_TIMEOUT:-120}" "$W/$g" "$W/s-$g/root" >>"$log" 2>&1; r=$?; } 2>/dev/null
  if [ "$r" = 124 ] || [ "$r" = 137 ]; then   # 137 = 128+SIGKILL from timeout -s KILL
    echo "TIMEOUT $g (> ${AXT_TIMEOUT:-120}s, process group killed; see $log)"; rc=1; continue
  fi
  sum=$(grep -a '^SUMMARY ' "$log" | tail -1)
  left=$(ls -A "$W/s-$g" 2>/dev/null | head -1)
  p=${sum#*pass=}; p=${p%% *}; f=${sum#*fail=}; f=${f%% *}; s=${sum#*skip=}; s=${s%% *}
  if [ -z "$sum" ]; then echo "FAIL $g: no SUMMARY line (exit $r; >128 = killed by a signal)"; rc=1; continue; fi
  tp=$((tp+p)); tf=$((tf+f)); ts_=$((ts_+s))
  stray=$(grep -ac "^not ok" "$log")   # e.g. a stray forked child reports not ok without touching the parent SUMMARY
  allskip=0; [ "$p" = 0 ] && [ "${AXT_ALLOW_ALL_SKIP:-0}" != 1 ] && allskip=1   # nothing passed: all skipped or empty
  if [ "$allskip" = 1 ]; then echo "FAIL $g: pass=0 ($sum); every test skipped or no tests (AXT_ALLOW_ALL_SKIP=1 to allow)"; rc=1
  elif [ "$r" != 0 ] || [ "$f" != 0 ] || { [ "$stray" != 0 ] && [ "$f" = 0 ]; }; then echo "FAIL $g: $sum exit=$r"; rc=1; grep -a '^not ok' "$log" | head -20
  else echo "ok   $g: $sum"; fi
  [ -n "$left" ] && echo "WARN $g: scratch not removed ($left)"
done
echo "TOTAL pass=$tp fail=$tf skip=$ts_ [HOST-ORACLE]" | tee "$LOG/summary.txt"
exit $rc
