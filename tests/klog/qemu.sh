#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU serial test for the JSONL kernel log dump (T011). NOT RUN YET: it needs an ISO built
# with CONFIG_KLOG_DEBUG=y once L06 merges the end-of-kmain dump hook. It never passes
# without a real serial capture that contains JSON records.
# Build first: make defconfig && make iso  (defconfig generates ax/autoconf.h; add CONFIG_KLOG_DEBUG=y for the dump).
# Usage: tests/klog/qemu.sh [ISO]     (default build/axiovarn.iso; headless, 30s timeout)
set -u
cd "$(dirname "$0")/../.."
iso=${1:-build/axiovarn.iso}
[ -r "$iso" ] || { echo "klog qemu: ISO $iso not found (build with CONFIG_KLOG_DEBUG=y)" >&2; exit 66; }
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogq.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
timeout -s TERM 30 scripts/run-qemu.sh --iso "$iso" --display none --serial-file "$d/serial.log" 2>"$d/runner.err"
rc=$?
# 124 = our timeout killed an idle kernel; 33 = isa-debug-exit pass. Anything else is reported, not hidden.
echo "klog qemu: runner exit $rc"
[ -s "$d/serial.log" ] || { echo "klog qemu: FAIL empty serial log"; cat "$d/runner.err"; exit 1; }
python3 -I tests/klog/check_serial_log.py "$d/serial.log"
