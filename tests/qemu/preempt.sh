#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: timer preemption, sleep, wait queues (T008, L05-W09). Builds into
# a private mktemp dir under ~/.cache/axiovarn (never /tmp). Needs clang, ld.lld, xorriso, limine, qemu, OVMF, KVM
# (x2APIC via -cpu host: the xAPIC path needs ax_mmio_map, which does not exist yet).
#   tests/qemu/preempt.sh            pass = QEMU rc 33 and no AXV-TEST FAIL
#   tests/qemu/preempt.sh nohook     negative control: hook not installed, MUST fail with rc 35
#   tests/qemu/preempt.sh noproducer negative control: the IRQ handler never calls wake_one, MUST fail with rc 35
#                                    (irq-cond-wake-rc and friends FAIL; the checks print FAIL lines, no watchdog)
# Enabled via CFLAGS=-DAX_PREEMPT_SELFTEST LDFLAGS=--wrap=kmain, kernel/core/main.c untouched.
# The test does its own LAPIC-only bring-up (arch_init faults in ACPI); if arch_init.c still gets linked it is unused.
# Needs L04's timer units in the tree (kernel/arch/x86_64/time.c); without them preempt.c is excluded and this fails to link.
set -eu
cd "$(dirname "$0")/../.."
mode=${1:-run}
# Build dir: a fresh private mktemp -d under ~/.cache/axiovarn, removed after the run, unless the caller gives BUILD_DIR
# (then it is used as is, never deleted; only this script's own outputs inside it are replaced).
own=0
if [ -n "${BUILD_DIR:-}" ]; then B=$BUILD_DIR; mkdir -p "$B"
else mkdir -p "$HOME/.cache/axiovarn"; B=$(mktemp -d "$HOME/.cache/axiovarn/preempt.XXXXXX"); own=1; fi
cleanup() { [ "$own" = 1 ] && rm -rf "$B"; return 0; }
trap cleanup EXIT INT TERM
FL="-DAX_PREEMPT_SELFTEST"; [ "$mode" = nohook ] && FL="$FL -DAX_PREEMPT_NOHOOK"
[ "$mode" = noproducer ] && FL="$FL -DAX_PREEMPT_IRQ_NOPRODUCER"
# axfs/wait.h binder case: runs only when L07's header (kernel/fs/include/axfs/wait.h) is in the tree, which is also
# what makes kernel/sched/Makefile.inc build wait_bind.c. Without it the case prints SKIP (NOT QEMU-TESTED).
if [ -f kernel/fs/include/axfs/wait.h ]; then FL="$FL -DAX_WAIT_BIND_SELFTEST -Ikernel/fs/include"; fi
rm -f "$B/serial.log" "$B/axiovarn.iso" "$B/kernel.elf"
# KSRC_EXCLUDE goes through the ENVIRONMENT and is appended to the caller's value: a make
# command-line variable would override the fragments' own `KSRC_EXCLUDE +=` (kernel/*/Makefile.inc).
# The normal build objects are used as they are, including *.S (main's Makefile.inc builds isr.S).
KSRC_EXCLUDE="${KSRC_EXCLUDE:-} ${PREEMPT_EXTRA_EXCLUDE:-}" \
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$FL" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0
ISO="$B/axiovarn.iso" BUILD="$B" timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST|preempt:|booted' || true
echo "qemu exit code: $rc (33 = pass, 35 = test failed)"
# A guest that faults or hangs before its END marker dies silently (triple fault = QEMU reset, or timeout).
# This FAIL line is printed by the runner, it is not in the serial log.
if ! grep -aq 'AXV-TEST END preempt ' "$B/serial.log"; then
	echo "AXV-TEST FAIL preempt.no-end-marker (guest died, reset or hung before finishing; rc=$rc)"
	exit 1
fi
ok=1
if [ "$mode" = nohook ]; then
	[ "$rc" = 35 ] && grep -aq 'preempt.watchdog' "$B/serial.log" && ok=0   # expected failure
	[ "$ok" = 0 ] && echo "negative control OK: failed by watchdog as required"
	exit $ok
fi
if [ "$mode" = noproducer ]; then
	[ "$rc" = 35 ] && grep -aq 'FAIL preempt.irq-cond-wake-rc' "$B/serial.log" && ok=0
	case "$FL" in *AX_WAIT_BIND_SELFTEST*) grep -aq 'FAIL preempt.bind-wait-until-woken-by-ax-wake-from-irq' "$B/serial.log" || ok=1;; esac
	[ "$ok" = 0 ] && echo "negative control OK: no producer, the IRQ-woken wait failed as required"
	exit $ok
fi
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log" && ok=0
exit $ok
