#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# QEMU test for the REAL exec op (ax_exec_op_load): loads small static ELFs from memory images into fresh address spaces, reads the
# result back (segments, W^X, stack/auxv, brk_start, teardown) and refuses 12 malformed ones; then enters ring 3 with the good image
# and lets a probe judge what it sees. Usage: run.sh [--tcg] [--neg-kernel | --neg-ring3] [--keep]
#   --tcg         software emulation (-accel tcg -cpu max) instead of KVM
#   --neg-kernel  negative control: a wrong expectation in a kernel-side check -> expect a FAIL line and rc 35
#   --neg-ring3   negative control: the ring 3 probe is built to fail -> expect its FAIL line and rc 35
# Env: AX_QEMU_MUTATE="file|sed-expr" breaks the loader in the archive to show a check catches it (expect rc 35 + FAIL); AX_QEMU_KEEP=1 keeps the work dir
# Builds `git archive HEAD` of THIS checkout (committed state) in a private dir under ${AX_QEMU_WORK:-~/.cache/axiovarn/exec-op}
# (never /tmp), kernel/core/main.c replaced by tests/qemu/exec-op/main.c, flags -DAX_BOOT_TEST=1 -DAX_SCHED_BOOT -DAX_FIRST_USER_BOOT
# -DAX_EXEC_ENABLE -DAX_EXEC_OP_ENABLE -DAX_EXEC_INSECURE_AT_RANDOM -DAX_SYSCALL_BOOT -DAX_TEST_BUILD. No disk is touched, 60 s timeout.
# VERDICT: exit 0 only for the expected rc (33; 35 for the --neg-* controls) AND the expected serial lines; rc 124 (hang) is a failure.
set -euo pipefail
tcg=0; neg=""; keep=${AX_QEMU_KEEP:-0}
for a in "$@"; do case $a in --tcg) tcg=1;; --neg-kernel) neg=kernel;; --neg-ring3) neg=ring3;; --keep) keep=1;;
  *) sed -n '3,6p' "$0" | sed 's/^# \{0,1\}//'; exit 64;; esac; done
root=$(cd "$(dirname "$0")/../../.." && pwd)
base=${AX_QEMU_WORK:-${AX_CACHE:-$HOME/.cache/axiovarn}/exec-op}
case $base in /tmp/*) echo "run.sh: refusing /tmp" >&2; exit 64;; esac
mkdir -p "$base"; work=$(mktemp -d "$base/run.XXXXXX")
if [ "$keep" = 1 ]; then echo "run.sh: keeping $work" >&2; else trap 'rm -rf "${work:?}"' EXIT; fi
git -C "$root" archive HEAD kernel boot scripts tests/boot/include tests/qemu/exec-op | tar -x -C "$work"
cp "$work/tests/qemu/exec-op/main.c" "$work/kernel/core/main.c"
asmflags=""; [ "$neg" = ring3 ] && asmflags="-DNEG_PROBE"
clang --target=x86_64-none-elf $asmflags -c "$work/tests/qemu/exec-op/user.S" -o "$work/user.o"
llvm-objcopy -O binary -j .text "$work/user.o" "$work/user.bin"
python3 -I "$work/tests/qemu/exec-op/mkelf.py" "$work/user.bin" "$work/kernel/exec/exec_op_test_elfs.c"
# Mutation test of the test: AX_QEMU_MUTATE="kernel/exec/elf.c|s/old/new/" edits a kernel file of the ARCHIVE (never the repo) with sed;
# refuses (exit 70) if the edit changed nothing. Use it to prove a check fails when the loader is broken (expect rc 35 + a FAIL line).
mutated=0
if [ -n "${AX_QEMU_MUTATE:-}" ]; then
  mf=${AX_QEMU_MUTATE%%|*}; me=${AX_QEMU_MUTATE#*|}
  cp "$work/$mf" "$work/mutate.orig"; sed -i -e "$me" "$work/$mf"
  if cmp -s "$work/mutate.orig" "$work/$mf"; then echo "run.sh: AX_QEMU_MUTATE had no effect on $mf" >&2; exit 70; fi
  echo "mutation applied to $mf: $me"; mutated=1
fi
cflags="-DAX_BOOT_TEST=1 -DAX_SCHED_BOOT -DAX_FIRST_USER_BOOT -DAX_EXEC_ENABLE -DAX_EXEC_OP_ENABLE -DAX_EXEC_INSECURE_AT_RANDOM -DAX_SYSCALL_BOOT -DAX_TEST_BUILD"
[ "$neg" = kernel ] && cflags="$cflags -DAX_T_NEG"
cd "$work"
make -f kernel/Makefile.inc BUILD="$work/build" CFLAGS="$cflags" "$work/build/kernel.elf" >"$work/build.log" 2>&1 || { rg -a "error:|undefined|Error" "$work/build.log" | head -15 >&2; echo "run.sh: build failed" >&2; exit 2; }
echo "build.log warning lines: $(rg -c 'warning:' "$work/build.log" || true)"
BUILD="$work/build" BOOT_TIMEOUT=0 scripts/mkiso.sh KERNEL="$work/build/kernel.elf" OUT="$work/build/axiovarn.iso" >/dev/null
extra=(); [ "$tcg" = 1 ] && extra=(--no-kvm)
set +e
start=$(date +%s.%N)
timeout 60 scripts/run-qemu.sh --iso "$work/build/axiovarn.iso" --display none "${extra[@]}" --serial-file "$work/serial.log"
rc=$?
secs=$(echo "$(date +%s.%N) - $start" | bc)
set -e
S=$(sed 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$work/serial.log" | tr -d '\r')
echo "$S" | rg -a '^(AXV-TEST|#|syscall:|first_user|init:|PANIC|EXCEPTION|RIP=|AXIOVARN PANIC|\[WARN|\[ERR)' || true
want=33; [ -n "$neg" ] && want=35; [ "$mutated" = 1 ] && want=35
echo "mode=$([ $tcg = 1 ] && echo tcg || echo kvm) neg=${neg:-none} qemu_rc=$rc want=$want seconds=$secs pass_lines=$(echo "$S" | rg -ac '^AXV-TEST PASS') fail_lines=$(echo "$S" | rg -ac '^AXV-TEST FAIL' || echo 0)"
[ "$rc" = "$want" ] || { echo "RESULT: UNEXPECTED rc"; exit 1; }
if [ -z "$neg" ] && [ "$mutated" = 0 ]; then
  echo "$S" | rg -aq '^AXV-TEST END exec pass=[0-9]+ fail=0 skip=0$' && echo "$S" | rg -aq '^AXV-TEST END exec_ring3 pass=1 fail=0 skip=0$' \
    && ! echo "$S" | rg -aq '^AXV-TEST FAIL' || { echo "RESULT: FAIL (markers)"; exit 1; }
else
  echo "$S" | rg -aq '^AXV-TEST FAIL' || { echo "RESULT: FAIL (negative control/mutation produced no FAIL line)"; exit 1; }
fi
echo "RESULT: OK"
