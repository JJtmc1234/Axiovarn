#!/usr/bin/env bash
# Build and run the ring 3 syscall selftest in QEMU, from commits only.
# Pinned inputs (override with W12_REF / L04_REF; run from any clone containing these refs):
#   W12_REF=7b7dd89  agent/L05-W12-merge (usermode, fixup, kernel base with L06 boot; until it is in main)
#   L04_REF=main     (GDT: kernel/arch/x86_64/gdt*.c, include/ax/gdt.h)
# Both are overridable. An unreachable ref is a hard error (no silent fallback).
# --negative-dispatch: build the guest with a deliberately wrong getpid backend (returns 2). The ring-3 check
#   must then FAIL (qemu rc=35, 'AXV-TEST FAIL' printed by the guest verdict), proving the test can fail on a
#   dispatcher/backend error and not only on the reboot exit-code path.
# This repo's working tree supplies kernel/syscall/*.c, syscall.h, syscall_dispatch.h and tests/qemu/syscall-ring3/.
# Usage: run.sh [outdir]. Never touches a physical disk. The ISO and build tree are deleted after the run;
# only build.log and serial.log are kept under outdir (set KEEP=1 to keep everything).
set -euo pipefail
NEG=0; if [ "${1:-}" = "--negative-dispatch" ]; then NEG=1; shift; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_DISPATCH"; fi
HERE=$(cd "$(dirname "$0")/../../.." && pwd)
W12_REF=${W12_REF:-7b7dd89}; L04_REF=${L04_REF:-main}
OUT=${1:-$HOME/.cache/axiovarn/L05-W10/syscall-ring3}   # never /tmp (RAM-backed); see CLAUDE.md
rm -rf "$OUT"; mkdir -p "$OUT"
cd "$HERE"
for r in "$W12_REF" "$L04_REF"; do git rev-parse --verify --quiet "$r^{commit}" >/dev/null || { echo "ERROR: ref '$r' is not reachable in $HERE (set W12_REF/L04_REF)" >&2; exit 2; }; done
git archive "$W12_REF" kernel boot scripts | tar -x -C "$OUT"
git archive "$L04_REF" kernel/arch/x86_64/gdt.c kernel/arch/x86_64/gdt_encode.c kernel/include/ax/gdt.h | tar -x -C "$OUT"
[ -f "$OUT/kernel/arch/x86_64/usermode.c" ] || { echo "no usermode.c in $W12_REF" >&2; exit 1; }
rm -f "$OUT/kernel/arch/x86_64/usermode_selftest.c" "$OUT/kernel/core/main.c"
rm -rf "$OUT/kernel/syscall" "$OUT/kernel/proc"; mkdir -p "$OUT/kernel/syscall"
cp "$HERE"/kernel/syscall/*.c "$OUT/kernel/syscall/"
cp "$HERE"/kernel/include/ax/syscall_dispatch.h "$HERE"/kernel/include/ax/syscall.h "$HERE"/kernel/include/ax/abi_types.h "$OUT/kernel/include/ax/"
cp "$HERE/tests/qemu/syscall-ring3/main.c" "$OUT/kernel/core/main.c"
cp "$HERE/tests/qemu/syscall-ring3/selftest.c" "$OUT/kernel/core/syscall_ring3_selftest.c"
cd "$OUT"
make -f kernel/Makefile.inc BUILD="$OUT/build" CFLAGS="-DAX_TEST_BUILD${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}" kernel >"$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; exit 1; }
scripts/mkiso.sh BUILD="$OUT/build" >>"$OUT/build.log" 2>&1
timeout 60 scripts/run-qemu.sh --iso "$OUT/build/axiovarn.iso" --serial-file "$OUT/serial.log" --display none || rc=$?
[ "$NEG" = 1 ] && echo "NEGATIVE CONTROL (getpid backend returns 2): expect rc=35 and AXV-TEST FAIL"
echo "qemu rc=${rc:-0} (33 = guest passed via isa-debug-exit 0x10, 35 = guest failed)"
[ "${KEEP:-0}" = 1 ] || rm -rf "$OUT/build" "$OUT/kernel" "$OUT/boot" "$OUT/scripts"
echo "---- AXV-TEST lines ($OUT/serial.log has the full log) ----"; grep -a 'AXV-TEST\|ring 3\|booted' "$OUT/serial.log" | tr -d '\033' | sed 's/\[[0-9;?=]*[a-zA-Z]//g'
