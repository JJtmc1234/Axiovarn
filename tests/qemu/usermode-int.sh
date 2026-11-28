#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: timer interrupts taken in ring 3 (T008, L05-W12). Scratch under $AX_TMP or ~/.cache/axiovarn (never /tmp, see below).
# Needs clang, ld.lld, xorriso, limine, qemu, OVMF, KVM (-cpu host for x2APIC, as W09's preempt test).
#   tests/qemu/usermode-int.sh             pass = QEMU rc 33 and a PASS line
#   --negative-norflags   rflags mask removed: must fail by name rflags_not_sanitised (user sees IOPL/NT/AC/VIF/VIP/ID)
#   --negative-nocanon    SYSRET-path canonical-rip guard removed. WEAK on AMD (measured): SYSRET with a non-canonical rip faults in ring 3
#                         (vec 13, cs 0x23, kernel_gp=0), so the kernel survives either way; the build differs only by the observed rip. It
#                         proves the guard is PRESENT (check noncanonical_rip_not_replaced), not that the kernel would fault without it.
#                         Intel SYSRET behaviour: from memory, unverified, not measured.
#   --negative-nosaferip  IRETQ-path substitution removed: iretq to a non-canonical rip faults in RING 0 (measured): must fail by name
#                         kernel_gp_on_noncanonical_rip. This is the negative that really reproduces the kernel #GP.
#   (the AX_USERMODE_TEST_* knobs are test-only and OFF by default; see usermode.c)
#   tests/qemu/usermode-int.sh --negative  negative control: the tick hook corrupts the saved user r12; must report FAIL, rc 35
#   tests/qemu/usermode-int.sh --negative-oldstar  negative control: the old STAR (0x10): SS=0x18 after SYSRET, #GP(0x18) at the
#                                          iretq of the first interrupt after it (the bug W13 hit); must NOT pass (panic, rc 124)
set -eu
cd "$(dirname "$0")/../.."
mode=run; DEFS=-DAX_USERMODE_INTTEST
[ "${1:-}" = --negative ] && { mode=neg; DEFS="$DEFS -DAX_USERMODE_INT_NEG"; }
[ "${1:-}" = --negative-oldstar ] && { mode=oldstar; DEFS="$DEFS -DAX_USERMODE_INT_OLDSTAR"; QEMU_TIMEOUT=${QEMU_TIMEOUT:-25}; }
[ "${1:-}" = --negative-norflags ] && { mode=norflags; DEFS="$DEFS -DAX_USERMODE_TEST_NO_SANITISE_RFLAGS"; }
[ "${1:-}" = --negative-nocanon ] && { mode=nocanon; DEFS="$DEFS -DAX_USERMODE_TEST_NO_CANON_GUARD"; }
[ "${1:-}" = --negative-nosaferip ] && { mode=nosaferip; DEFS="$DEFS -DAX_USERMODE_TEST_NO_SAFE_RIP"; }
[ "${1:-}" = --negative-nocli ] && { mode=nocli; DEFS="$DEFS -DAX_USERMODE_TEST_NO_CLI"; }
[ "${1:-}" = --negative-nocli-enter ] && { mode=nocli; DEFS="$DEFS -DAX_USERMODE_TEST_NO_ENTER_CLI"; }
[ -n "${1:-}" ] && [ "$1" != --negative-norflags ] && [ "$1" != --negative-nocanon ] && [ "$1" != --negative-nosaferip ] && [ "$1" != --negative-nocli-enter ] && [ "$1" != --negative ] && [ "$1" != --negative-oldstar ] && [ "$1" != --negative-nocli ] && { echo "usage: $0 [--negative|--negative-oldstar|--negative-nocli|--negative-nocli-enter|--negative-norflags|--negative-nocanon|--negative-nosaferip]" >&2; exit 64; }
# Scratch: a fresh private `mktemp -d` under $AX_TMP (else ~/.cache/axiovarn), removed on EXIT/INT/TERM (KEEP=1 keeps it).
# A caller-given BUILD_DIR is only USED: it is never deleted (the files built into it are overwritten; make -B rebuilds
# everything because objects do not depend on CFLAGS). No per-agent default directories.
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
if [ -n "${BUILD_DIR:-}" ]; then B=$BUILD_DIR; OWN=""; mkdir -p "$B"
else B=$(mktemp -d "$ROOT/usermode-int.XXXXXX"); OWN=$B; fi
cleanup() { if [ -n "$OWN" ]; then if [ "${KEEP:-0}" = 1 ]; then echo "kept: $OWN"; else rm -rf "$OWN"; fi; fi; }
trap cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
make -s -B -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0
TMPDIR="$B" ISO="$B/axiovarn.iso" BUILD="$B" timeout ${QEMU_TIMEOUT:-60} scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?=]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST|EXCEPTION|PANIC|RIP=|booted' || true
echo "qemu exit code: $rc (33 = pass, 35 = fail, 124 = timeout)"
if [ "$mode" = nocli ]; then
  # without the exit-path cli, single-stepped boundaries after the user rsp load / SWAPGS have IF=1 (db_bad_if > 0): deterministic FAIL
  if grep -aq "AXV-TEST FAIL usermode_int" "$B/serial.log" || [ "$rc" != 33 ]; then echo "NEGATIVE CONTROL OK (no-cli build failed: rc=$rc)"; else echo "NEGATIVE CONTROL DID NOT TRIGGER (no-cli build passed; window not hit this run)"; exit 1; fi
elif [ "$mode" = norflags ] || [ "$mode" = nocanon ] || [ "$mode" = nosaferip ]; then
  # each of these must fail BY ITS OWN CHECK NAME, not just any FAIL + rc 35
  case $mode in norflags) want=rflags_not_sanitised;; nocanon) want=noncanonical_rip_not_replaced;; nosaferip) want=kernel_gp_on_noncanonical_rip;; esac
  if [ "$rc" = 35 ] && grep -aq "AXV-TEST FAIL usermode_int.$want" "$B/serial.log"; then echo "NEGATIVE CONTROL OK ($mode: rc 35 + FAIL usermode_int.$want)"; else echo "NEGATIVE CONTROL DID NOT TRIGGER AS PLANNED ($mode: rc=$rc, wanted FAIL usermode_int.$want)"; exit 1; fi
elif [ "$mode" = oldstar ]; then
  grep -aq "AXV-TEST gp: err=0x18" "$B/serial.log" && ! grep -aq "AXV-TEST PASS" "$B/serial.log" && [ "$rc" != 33 ] && echo "NEGATIVE CONTROL OK (old STAR reproduces #GP 0x18)"
elif [ "$mode" = neg ]; then
  [ "$rc" = 35 ] && grep -aq 'AXV-TEST FAIL usermode_int' "$B/serial.log" && echo "NEGATIVE CONTROL OK"
else
  [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
fi
