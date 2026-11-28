#!/bin/bash
# SPDX-License-Identifier: MIT
# QEMU evidence run for entropy_hw.c. Usage: run.sh tcg|kvm
# Copies the tree to ~/.cache/axiovarn/entropy-hw-tests/, hooks entropy_hw_probe() after arch_init(),
# builds an ISO with -DAX_ENTHW_PROBE=1 -DAX_BOOT_TEST=1, boots it headless with a serial log
# (kept under $ENTHW_TEST_OUT/boot.*/logs/). Never touches a disk. Exit 0 if the probe lines
# were printed and the guest exited 33 (pass).
# Contract: exit 0 pass, 77 skip (no qemu/xorriso/limine, or no /dev/kvm in kvm mode), else fail.
# Scratch under ~/.cache/axiovarn/entropy-hw-tests only (never /tmp); scratch tree is removed on exit,
# serial logs are kept in logs/. Each QEMU run has a 90 s timeout.
set -u
MODE=${1:-tcg}
RUNS=${2:-1}
ulimit -c 0   # never leave core files
cd "$(dirname "$0")/../../.." || exit 2
for t in qemu-system-x86_64 xorriso limine clang; do
  command -v $t >/dev/null 2>&1 || { echo "SKIP: $t not found"; exit 77; }
done
[ "$MODE" = kvm ] && ! [ -w /dev/kvm ] && { echo "SKIP: /dev/kvm not usable"; exit 77; }
R=$PWD
B=${ENTHW_TEST_OUT:-$HOME/.cache/axiovarn/entropy-hw-tests}
mkdir -p "$B" || exit 2
C=$(mktemp -d -p "$B" boot.XXXXXX) || exit 2
S=$C/scratch-$MODE
mkdir -p "$S" "$C/logs"; trap 'rm -rf "$S"' EXIT
git ls-files -z | xargs -0 cp --parents -t "$S"
cp kernel/arch/x86_64/entropy_hw.c "$S/kernel/arch/x86_64/entropy_hw.c"
cp kernel/include/ax/entropy_hw.h "$S/kernel/include/ax/"
cd "$S" || exit 2
sed -i 's|\tarch_init();|\tarch_init();\n\t{ extern void entropy_hw_probe(void); entropy_hw_probe(); }|' kernel/core/main.c
make defconfig >"$C/logs/defconfig-$MODE.log" 2>&1 && make iso CFLAGS="-DAX_BOOT_TEST=1 -DAX_ENTHW_PROBE=1" >"$C/logs/build-$MODE.log" 2>&1 || { echo "build failed, see $C/logs/build-$MODE.log"; exit 3; }
CPU=qemu64; EXTRA=()
[ "$MODE" = kvm ] && { CPU=host; } || EXTRA=(--no-kvm)
bad=0
for i in $(seq 1 "$RUNS"); do
  LOG=$C/logs/serial-$MODE-$i.log
  timeout 90 scripts/run-qemu.sh --serial-file "$LOG" "${EXTRA[@]}" -- -cpu "$CPU" -no-reboot >/dev/null 2>&1
  rc=$?
  echo "run $i qemu exit=$rc log=$LOG"
  grep -E 'ENTHW (worked|result)|SEGV|ABRT|panic' "$LOG"
  { grep -q 'ENTHW result' "$LOG" && ! grep -Eq 'SEGV|ABRT|panic' "$LOG" && [ "$rc" = 33 ]; } || bad=$((bad+1))
done
echo "summary: $RUNS runs, $bad bad"
[ "$bad" = 0 ]
