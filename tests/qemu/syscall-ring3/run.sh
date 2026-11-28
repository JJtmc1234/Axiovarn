#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build and run the ring 3 syscall selftest in QEMU, from THIS checkout (main by default).
# Usage: run.sh [--negative | --negative-dispatch] [outdir]
#   (no flag)             expect qemu rc=33 and 'AXV-TEST PASS syscall.ring3_dispatch'
#   --negative            guest reports verdict 1 through reboot(2): expect rc=35 (proves the exit-code path)
#   --negative-dispatch   guest built with a wrong getpid backend (returns 2): expect rc=35 and an 'AXV-TEST FAIL'
#                         printed by the guest check (proves the test can fail on a dispatcher/backend error)
# How it works: `git archive HEAD` of kernel/, boot/, scripts/ is unpacked into the output dir, kernel/core/main.c
# is replaced by tests/qemu/syscall-ring3/main.c and the selftest is added; nothing is taken from other branches.
# Optional overrides (unset by default; set only to test a different base, unreachable ref = hard error):
#   W12_REF=<commit>  overlay kernel/, boot/, scripts/ from this commit (the usermode/fixup base)
#   L04_REF=<commit>  overlay the GDT files (kernel/arch/x86_64/gdt*.c, kernel/include/ax/gdt.h) from this commit
# Never touches a physical disk. The ISO and build tree are deleted after the run; build.log and serial.log
# stay under outdir (KEEP=1 keeps everything). Scratch is under ~/.cache, never /tmp (RAM-backed).
set -euo pipefail
NEG=""
while [ $# -gt 0 ]; do case "$1" in
  --negative) NEG="verdict"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_VERDICT"; shift ;;
  --negative-random) NEG="random"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_RANDOM"; shift ;;
  --negative-kill) NEG="kill"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_KILL"; shift ;;
  --negative-dispatch) NEG="dispatch"; EXTRA_CFLAGS="${EXTRA_CFLAGS:+$EXTRA_CFLAGS }-DAX_NEG_DISPATCH"; shift ;;
  -*) echo "unknown option $1" >&2; exit 2 ;;
  *) break ;; esac; done
HERE=$(cd "$(dirname "$0")/../../.." && pwd)
OUT=${1:-$HOME/.cache/axiovarn/L05-W10/syscall-ring3}
rm -rf "$OUT"; mkdir -p "$OUT"
cd "$HERE"
for r in ${W12_REF:-} ${L04_REF:-}; do git rev-parse --verify --quiet "$r^{commit}" >/dev/null || { echo "ERROR: ref '$r' is not reachable in $HERE" >&2; exit 2; }; done
git archive HEAD kernel boot scripts | tar -x -C "$OUT"
[ -z "${W12_REF:-}" ] || git archive "$W12_REF" kernel boot scripts | tar -x -C "$OUT"
[ -z "${L04_REF:-}" ] || git archive "$L04_REF" kernel/arch/x86_64/gdt.c kernel/arch/x86_64/gdt_encode.c kernel/include/ax/gdt.h | tar -x -C "$OUT"
cp "$HERE/tests/qemu/syscall-ring3/main.c" "$OUT/kernel/core/main.c"
cp "$HERE/tests/qemu/syscall-ring3/selftest.c" "$OUT/kernel/core/syscall_ring3_selftest.c"
cd "$OUT"
make -f kernel/Makefile.inc BUILD="$OUT/build" CFLAGS="-DAX_TEST_BUILD${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}" kernel >"$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; exit 1; }
scripts/mkiso.sh BUILD="$OUT/build" >>"$OUT/build.log" 2>&1
timeout 60 scripts/run-qemu.sh --iso "$OUT/build/axiovarn.iso" --serial-file "$OUT/serial.log" --display none || rc=$?
[ -z "$NEG" ] || echo "NEGATIVE CONTROL ($NEG): expect rc=35 and AXV-TEST FAIL"
echo "qemu rc=${rc:-0} (33 = guest passed via isa-debug-exit 0x10, 35 = guest failed)"
echo "build.log warning lines: $(grep -c 'warning:' "$OUT/build.log" || true)"
[ "${KEEP:-0}" = 1 ] || rm -rf "$OUT/build" "$OUT/kernel" "$OUT/boot" "$OUT/scripts"
echo "---- AXV-TEST lines ($OUT/serial.log has the full log) ----"; grep -a 'AXV-TEST\|ring 3\|booted\|getrandom\|rng_seed\|boot ops' "$OUT/serial.log" | tr -d '\033' | sed 's/\[[0-9;?=]*[a-zA-Z]//g'
