#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: timer ticks taken in RING 3 reach ax_sched_tick (and, later steps, the signal user-return hook), T008, L05-W09.
# Builds into ~/.cache/axiovarn/<id>/ (never /tmp). Needs clang, ld.lld, xorriso, limine, qemu, OVMF, KVM.
# NOT x2APIC-independent: needs KVM with -cpu host (the xAPIC path needs ax_mmio_map, which does not exist yet).
#   tests/qemu/preempt-user.sh             pass = QEMU rc 33 and no AXV-TEST FAIL
# Enabled via CFLAGS=-DAX_PREEMPT_USER_SELFTEST LDFLAGS=--wrap=kmain, kernel/core/main.c untouched.
set -eu
cd "$(dirname "$0")/../.."
mode=${1:-run}
B=${BUILD_DIR:-$HOME/.cache/axiovarn/${AGENT_ID:-L05-W09}/preempt-user-$mode}
FL="-DAX_PREEMPT_USER_SELFTEST"
case "$mode" in run) ;; *) echo "unknown mode $mode" >&2; exit 2;; esac
rm -rf "$B"; mkdir -p "$B"
KSRC_EXCLUDE="${KSRC_EXCLUDE:-}" \
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$FL" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0
ISO="$B/axiovarn.iso" BUILD="$B" timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST|preempt_user:|booted' || true
echo "qemu exit code: $rc (33 = pass, 35 = test failed)"
# A guest that faults or hangs before its END marker dies silently (triple fault = QEMU reset, or timeout).
if ! grep -aq 'AXV-TEST END preempt_user ' "$B/serial.log"; then
	echo "AXV-TEST FAIL preempt_user.no-end-marker (guest died, reset or hung before finishing; rc=$rc)"
	rm -rf "$B"; exit 1
fi
ok=1
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log" && ok=0
rm -rf "$B"; exit $ok
