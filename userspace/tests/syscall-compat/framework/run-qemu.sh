#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# SKELETON. Boot an Axiovarn ISO whose userspace runs the axt groups, capture serial, parse SUMMARY.
# Evidence label when it works: QEMU. Until a userspace exists it NEVER passes:
#   prints "QEMU userspace not available yet" and exits 3.
# Reuses scripts/run-qemu.sh (L06-W04: UEFI, -display none, read-only ISO, serial file under
# ~/.cache/axiovarn, exit 33 = guest wrote 0x10 to isa-debug-exit) and the conventions of
# tests/qemu/syscall-ring3/run.sh and sched.sh: output under ~/.cache/axiovarn (never /tmp), timeout,
# "qemu rc=N (33 = guest passed, 35 = guest failed)", serial log kept, missing end marker = failure.
# Usage: run-qemu.sh [--iso PATH] [--timeout SEC]
# Gate:  the real path only runs with AXT_QEMU_USERSPACE=1 (set by whoever builds an ISO with a
#        userspace init that runs the groups and prints the axt output on serial). Without it, exit 3.
# Expected guest protocol. PROPOSAL, UNTESTED, to be agreed with L05/L08 when an init runner exists: init runs every group
#   binary, the axt output goes to the serial console, then init writes 0x10 (all groups fail=0) or
#   0x11 to port 0xf4 (or reboot(POWER_OFF)). This script does not trust the exit code alone: it
#   needs a "SUMMARY" line per group in the log, none with fail>0, and no "not ok" line.
set -u
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
ISO=${ISO:-$ROOT/build/axiovarn.iso}; TMO=${AXT_QEMU_TIMEOUT:-120}
while [ $# -gt 0 ]; do
  case $1 in
    --iso) ISO=$2; shift 2;; --timeout) TMO=$2; shift 2;;
    -h|--help) sed -n '2,17p' "$0"; exit 0;;
    *) echo "run-qemu: unknown option $1" >&2; exit 64;;
  esac
done
if [ "${AXT_QEMU_USERSPACE:-0}" != 1 ]; then
  echo "QEMU userspace not available yet (no ISO with a userspace init that runs the axt groups)."
  echo "Not running anything and NOT reporting a pass. Set AXT_QEMU_USERSPACE=1 once such an ISO exists."
  exit 3
fi
[ -f "$ISO" ] || { echo "run-qemu: ISO not found: $ISO" >&2; exit 66; }
LOG="$AXT_CACHE/qemu-logs/$(date +%Y%m%d-%H%M%S)-serial.log"; mkdir -p "$(dirname "$LOG")" || exit 70
echo "QEMU run: iso=$ISO timeout=${TMO}s serial=$LOG"
rc=0
(cd "$ROOT" && timeout "$TMO" scripts/run-qemu.sh --iso "$ISO" --serial-file "$LOG" --display none >/dev/null 2>&1) || rc=$?
echo "qemu rc=$rc (33 = guest passed via isa-debug-exit 0x10, 35 = guest failed, 124 = timeout)"
sums=$(grep -a '^SUMMARY ' "$LOG" 2>/dev/null)
[ -n "$sums" ] || { echo "FAIL: no SUMMARY line in serial log (guest died, hung or has no userspace; qemu rc=$rc)"; exit 1; }
if [ "${AXT_ALLOW_ALL_SKIP:-0}" != 1 ] && echo "$sums" | grep -aq 'pass=0 '; then echo "FAIL: a group has pass=0 (all tests skipped or none; AXT_ALLOW_ALL_SKIP=1 to allow)"; exit 1; fi
if grep -aq '^not ok' "$LOG" || echo "$sums" | grep -aqv 'fail=0 '; then echo "FAIL: failing tests (qemu rc=$rc)"; grep -a '^not ok' "$LOG" | head -20; exit 1; fi
[ "$rc" = 33 ] || { echo "FAIL: SUMMARY ok but qemu rc=$rc (expected 33 = guest pass)"; exit 1; }
echo "PASS [QEMU]: $(echo "$sums" | wc -l) group(s) fail=0"
