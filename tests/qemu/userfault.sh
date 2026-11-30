#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: ax_exception_user_fault_hook (L04-W02). Ring 3 takes #UD, #BP, #PF (unmapped), #DE, #GP, #SS (non-canonical user rsp),
# #PF (kernel-half user rsp, kernel memory must stay unchanged) and #DB (TF); the test's strong hook records each and starts the next case.
#   tests/qemu/userfault.sh               pass = rc 33 and "AXV-TEST PASS userfault.ring3_faults_reach_hook"
#   tests/qemu/userfault.sh --negative    no strong hook linked (weak default = not handled): the first ring-3 fault (ud2) must PANIC.
#                                         Detected as: serial has the kernel panic banner and the #UD exception text, no PASS line, rc != 33
#                                         (the panic halts, so QEMU ends by the 25 s timeout, rc 124)
#   --no-kvm                              TCG instead of KVM
# Scratch: a fresh private mktemp -d under $AX_TMP (else ~/.cache/axiovarn), removed on exit; no per-agent default dir.
set -eu
cd "$(dirname "$0")/../.."
DEFS="-DAX_USERFAULT_TEST -DAX_USERMODE_TESTLIB"; mode=run; KV=""
for a in "$@"; do case $a in
  --negative) mode=neg; DEFS="$DEFS -DAX_USERFAULT_NOHOOK";;
  --no-kvm) KV=--no-kvm;;
  *) echo "usage: $0 [--negative] [--no-kvm]" >&2; exit 64;;
esac; done
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
B=$(mktemp -d "$ROOT/userfault.XXXXXX")
trap 'rm -rf "$B"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
make -s -B -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS=--wrap=kmain "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0; TO=60; [ "$mode" = neg ] && TO=25
TMPDIR="$B" ISO="$B/axiovarn.iso" BUILD="$B" timeout $TO scripts/run-qemu.sh --headless $KV --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?=]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST|EXCEPTION|PANIC|RIP=|booted' || true
echo "qemu exit code: $rc (33 = pass, 35 = fail, 124 = timeout)"
if [ "$mode" = neg ]; then
  if grep -aq 'KERNEL PANIC' "$B/serial.log" && grep -aq 'EXCEPTION #UD' "$B/serial.log" && ! grep -aq 'AXV-TEST PASS' "$B/serial.log" && [ "$rc" != 33 ]; then
    echo "NEGATIVE CONTROL OK (no hook linked: ring-3 ud2 panicked the kernel)"
  else echo "NEGATIVE CONTROL DID NOT TRIGGER"; exit 1; fi
else
  [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
fi
