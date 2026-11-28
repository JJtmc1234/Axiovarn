#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: ring 3 + SYSCALL/SYSRET + fault-fixup copy + fork-child resume (T008, L05-W12).
# Builds into build/ut*/ only; QEMU's OVMF vars temp file goes to a private mktemp dir under $AX_TMP or ~/.cache/axiovarn (never /tmp), removed on exit.
# Needs the dependency headers (ax/gdt.h from L04, ax/syscall*.h from W01/W10 rev 3+) in the tree.
#   tests/qemu/usermode.sh                pass = exit code 33 (isa-debug-exit 0x10) and no AXV-TEST FAIL
#   tests/qemu/usermode.sh --negative     negative control: a faulting kernel load with no fixup entry must
#                                         reach the unhandled #PF path. Pass = exit 35 and "FAIL usermode.unhandled_pf"
#   tests/qemu/usermode.sh --negative-ptr8 same, but the unprotected load is at pointer 8 (the old range predicate accepted it)
#   tests/qemu/usermode.sh --negative-fork negative control: the fork hook corrupts the child's rbx; the user
#                                         program must notice and exit(2). Pass = exit 35 and "exit=2"
set -eu
cd "$(dirname "$0")/../.."
DEFS=-DAX_USERMODE_SELFTEST; B=build/ut; MODE=pos
case "${1:-}" in
  --negative)      DEFS="$DEFS -DAX_USERMODE_SELFTEST_NEGATIVE"; B=build/ut-neg; MODE=neg;;
  --negative-ptr8) DEFS="$DEFS -DAX_USERMODE_SELFTEST_NEGATIVE_PTR8"; B=build/ut-negptr8; MODE=neg;;
  --negative-fork) DEFS="$DEFS -DAX_USERMODE_SELFTEST_NEGATIVE_FORK"; B=build/ut-negfork; MODE=negfork;;
  "") ;;
  *) echo "usage: $0 [--negative|--negative-ptr8|--negative-fork]" >&2; exit 64;;
esac
# QEMU/OVMF temp files: a fresh private `mktemp -d` under $AX_TMP (else ~/.cache/axiovarn), removed on EXIT/INT/TERM. A caller's
# AX_TMP is only a parent and is never deleted; no per-agent default directory. The build tree build/ut*/ is repo-local.
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
T=$(mktemp -d "$ROOT/usermode.XXXXXX")
trap 'rm -rf "$T"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
export TMPDIR="$T"
mkdir -p "$B"; rm -f "$B"/kobj/arch/x86_64/usermode_selftest.o
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { tail -20 "$B/mkiso.log" >&2; echo "usermode.sh: mkiso failed (log: $B/mkiso.log)" >&2; exit 1; }
rc=0
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd} ISO="$B/axiovarn.iso" \
  timeout 60 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST' "$B/serial.log" || true
case $MODE in
  neg)     echo "qemu exit code: $rc (35 = control triggered)"
           [ "$rc" = 35 ] && grep -aq 'FAIL usermode.unhandled_pf' "$B/serial.log" && echo "NEGATIVE CONTROL OK";;
  negfork) echo "qemu exit code: $rc (35 = control triggered)"
           [ "$rc" = 35 ] && grep -aq 'FAIL usermode.ring3_syscall_roundtrip (exit=2' "$B/serial.log" && echo "NEGATIVE FORK CONTROL OK";;
  pos)     echo "qemu exit code: $rc (33 = pass)"
           [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log";;
esac
