#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: timer ticks taken in RING 3 reach ax_sched_tick (and, later steps, the signal user-return hook), T008, L05-W09.
# Builds into a private mktemp dir under ~/.cache/axiovarn (never /tmp). Needs clang, ld.lld, xorriso, limine, qemu, OVMF, KVM.
# NOT x2APIC-independent: needs KVM with -cpu host (the xAPIC path needs ax_mmio_map, which does not exist yet).
#   tests/qemu/preempt-user.sh             pass = QEMU rc 33 and no AXV-TEST FAIL
#   tests/qemu/preempt-user.sh nohook      negative control: hook not installed, MUST fail with rc 35 (hook-called-once-after-sigpending)
#   tests/qemu/preempt-user.sh corrupt     negative control: the hook flips a saved user register, MUST fail with rc 35 (the program notices, exit 2)
#   tests/qemu/preempt-user.sh writeok     negative control: the P3 store is aimed at a WRITABLE page, MUST fail with rc 35 (ro-write-faults)
#   tests/qemu/preempt-user.sh nogate      negative control: the sig_pending condition is removed from kernel/sched/preempt.c IN THE BUILD (restored
#                                          by a trap; refuses a dirty tree), MUST fail with rc 35 (gate-no-hook-call-without-sigpending)
# Enabled via CFLAGS="-DAX_PREEMPT_USER_SELFTEST -DAX_USERMODE_TESTLIB" (W12's shared address-space helper) LDFLAGS=--wrap=kmain, kernel/core/main.c untouched.
set -eu
cd "$(dirname "$0")/../.."
mode=${1:-run}
# Build dir: a fresh private mktemp -d under ~/.cache/axiovarn, removed after the run, unless the caller gives BUILD_DIR
# (then it is used as is and never deleted; only this script's own outputs inside it are replaced).
own=0
if [ -n "${BUILD_DIR:-}" ]; then B=$BUILD_DIR; mkdir -p "$B"
else mkdir -p "$HOME/.cache/axiovarn"; B=$(mktemp -d "$HOME/.cache/axiovarn/preempt-user.XXXXXX"); own=1; fi
restore_pre=0
cleanup() { [ "$restore_pre" = 1 ] && git checkout -- kernel/sched/preempt.c; [ "$own" = 1 ] && rm -rf "$B"; return 0; }
trap cleanup EXIT INT TERM
FL="-DAX_PREEMPT_USER_SELFTEST -DAX_USERMODE_TESTLIB"
case "$mode" in
run) ;;
nohook) FL="$FL -DAX_PREEMPT_USER_NOHOOK" ;;
corrupt) FL="$FL -DAX_PREEMPT_USER_CORRUPT" ;;
writeok) FL="$FL -DAX_PREEMPT_USER_WRITE_OK" ;;
nogate)
	if [ -n "$(git status --porcelain --untracked-files=no)" ]; then echo "nogate: dirty tree, commit or stash first" >&2; exit 2; fi
	restore_pre=1
	python3 -I - <<'PY'
f = "kernel/sched/preempt.c"
old = " && (frame->cs & 3) && ax_sched_current()->sig_pending)"
s = open(f).read()
if s.count(old) != 1: raise SystemExit("nogate: pattern does not match exactly once")
open(f, "w").write(s.replace(old, " && (frame->cs & 3))"))
PY
	;;
*) echo "unknown mode $mode" >&2; exit 2 ;;
esac
rm -f "$B/serial.log" "$B/axiovarn.iso" "$B/kernel.elf"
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
	exit 1
fi
ok=1
case "$mode" in
nohook) want=hook-called-once-after-sigpending ;;
corrupt) want=user-program-exit-0-markers-intact ;;
nogate) want=gate-no-hook-call-without-sigpending ;;
writeok) want=ro-write-faults ;;
*) want= ;;
esac
if [ -n "$want" ]; then
	[ "$rc" = 35 ] && grep -aq "AXV-TEST FAIL preempt_user.$want" "$B/serial.log" && ok=0
	[ "$ok" = 0 ] && echo "negative control OK ($mode): failed by 'preempt_user.$want' as required"
	exit $ok
fi
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log" && ok=0
exit $ok
