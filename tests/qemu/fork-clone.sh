#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: ax_aspace_clone on a LIVE user space, fork-copy independence (T048, L04-W12). Host-tested logic only; this is the QEMU run.
# Builds into a private mktemp dir under ~/.cache/axiovarn (never /tmp), removed on exit. KVM if available, -display none.
#   tests/qemu/fork-clone.sh                  pass = QEMU rc 33, no AXV-TEST FAIL, uvm.fork_clone_independent and uvm.fork_clone_destroy PASS
#   tests/qemu/fork-clone.sh --mutant NAME    negative control: aspace.c is patched in a SCRATCH COPY of kernel/ (nothing in the tree
#                                             changes) and the test MUST fail (rc 35 and the named FAIL line). NAME:
#       share     clone shares the owned frames instead of copying      -> uvm.data_frame_differs
#       nx        clone drops the NX bit of owned leaves                -> uvm.data_flags_equal
#       writable  clone makes owned leaves writable (text too)          -> uvm.text_flags_equal
#       nocopy    clone allocates the frame but does not copy bytes     -> uvm.data_bytes_equal
#       leak      destroy does not free owned 4 KiB frames              -> uvm.child_destroy_returns_to_parent_state
#       uvm_noregions  ax_uvm_fork does not copy regions[]          -> uvm.uvm_fork_state_copied   (needs ax/uvm.h in the tree)
#       uvm_nobrk      ax_uvm_fork does not copy brk_cur            -> uvm.uvm_fork_state_copied   (needs ax/uvm.h in the tree)
#   tests/qemu/fork-clone.sh --all-mutants    runs every mutant, passes only if all are caught
#   Add --tcg (first argument, or env NOKVM=1) to force TCG (run-qemu.sh --no-kvm); default is KVM when usable.
set -eu
cd "$(dirname "$0")/../.."
NOKVM=${NOKVM:-}
if [ "${1:-}" = "--tcg" ]; then NOKVM=1; shift; fi
export NOKVM
if [ "${1:-}" = "--all-mutants" ]; then
  rc=0; for m in share nx writable nocopy leak uvm_noregions uvm_nobrk; do sh "$0" --mutant "$m" || rc=1; done; exit $rc
fi
MUT=""; EXPECT=""
case "${1:-}" in
  "") ;;
  --mutant) MUT=${2:?mutant name}
    case $MUT in
      share) EXPECT=uvm.data_frame_differs;; nx) EXPECT=uvm.data_flags_equal;; writable) EXPECT=uvm.text_flags_equal;;
      nocopy) EXPECT=uvm.data_bytes_equal;; uvm_noregions|uvm_nobrk) EXPECT=uvm.uvm_fork_state_copied;; leak) EXPECT=uvm.child_destroy_returns_to_parent_state;;
      *) echo "unknown mutant $MUT" >&2; exit 64;;
    esac;;
  *) echo "usage: $0 [--mutant NAME | --all-mutants]" >&2; exit 64;;
esac
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
T=$(mktemp -d "$ROOT/fork-clone.XXXXXX")
trap 'rm -rf "$T"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
export TMPDIR="$T"
KD=kernel
if [ -n "$MUT" ]; then
  mkdir "$T/src"; cp -r kernel "$T/src/kernel"; ln -s "$PWD/tests" "$T/src/tests"; KD="$T/src/kernel"   # kernel files include ../../../tests/... headers
  python3 -I - "$KD/mm" "$MUT" <<'PY'
import sys
d, m = sys.argv[1], sys.argv[2]
f = d + ("/uvm.c" if m.startswith("uvm_") else "/aspace.c")
s = open(f).read()
alloc = "			copy_page(phys_to_virt(nf), phys_to_virt(child),\n				  AX_PAGE_SIZE << order);\n			d[i] = (e & ~child) | nf;\n"
subs = {
 "share":    (alloc, "			(void)nf; (void)order; ax_page_free(nf, order); d[i] = e;\n"),
 "nx":       ("			d[i] = (e & ~child) | nf;\n", "			d[i] = ((e & ~child) | nf) & ~AX_PTE_NX;\n"),
 "writable": ("			d[i] = (e & ~child) | nf;\n", "			d[i] = ((e & ~child) | nf) | AX_PTE_W;\n"),
 "nocopy":   ("			copy_page(phys_to_virt(nf), phys_to_virt(child),\n				  AX_PAGE_SIZE << order);\n", "			/* mutant: bytes not copied */\n"),
 "uvm_noregions": ("	for (i = 0; i < AX_UVM_MAX_REGIONS; i++)\n		child->regions[i] = parent->regions[i];\n", "	(void)i;   /* mutant: regions[] not copied */\n"),
 "uvm_nobrk": ("	child->brk_cur = parent->brk_cur;\n", "	/* mutant: brk_cur not copied */\n"),
 "leak":     ("				ax_page_free(ax_pte_get_phys(e, 1), 0);\n", "				(void)0;\n"),
}
old, new = subs[m]
if s.count(old) != 1: raise SystemExit("mutant pattern does not match exactly once: " + m)
open(f, "w").write(s.replace(old, new))
PY
fi
B="$T/build"; mkdir -p "$B"
make -s -f kernel/Makefile.inc KERNEL_DIR="$KD" BUILD="$B" CFLAGS="-DAX_FORK_CLONE_SELFTEST" LDFLAGS=--wrap=kmain "$B/kernel.elf"
BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { tail -20 "$B/mkiso.log" >&2; echo "fork-clone.sh: mkiso failed" >&2; exit 1; }
rc=0
BUILD="$B" OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd} ISO="$B/axiovarn.iso" \
  timeout 240 scripts/run-qemu.sh ${NOKVM:+--no-kvm} --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST' "$B/serial.log" || true
echo "qemu exit code: $rc"
if [ -z "$MUT" ]; then
  [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log" \
    && grep -aq 'AXV-TEST PASS uvm.fork_clone_independent' "$B/serial.log" && grep -aq 'AXV-TEST PASS uvm.fork_clone_destroy' "$B/serial.log"
else
  if [ "$rc" = 35 ] && grep -aq "AXV-TEST FAIL $EXPECT" "$B/serial.log"; then echo "NEGATIVE CONTROL OK ($MUT caught by $EXPECT)"; else echo "NEGATIVE CONTROL BROKEN ($MUT not caught as $EXPECT)"; exit 1; fi
fi
