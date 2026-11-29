#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# QEMU spike for T013 phase 2B: build probe.c in four modes and report the QEMU exit status of each.
# Headless, TCG, guarded by tests/boot/guard.py. Scratch under ${AX_TEST_TMP:-~/.cache/axiovarn}.
# Output lines: "RESULT mode=<n> <name> qemu_rc=<rc> serial=<lines joined by |>"; the last two cases drop -no-reboot. Evidence class: QEMU (TCG, one host).
set -u
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
base=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$base" || exit 70
tmp=$(mktemp -d -p "$base" pvpanic.XXXXXX) || exit 70
trap 'case "$tmp" in "$base"/pvpanic.*) [ -d "$tmp" ] && rm -r -- "$tmp" ;; esac' EXIT
command -v qemu-system-aarch64 >/dev/null || { echo "SKIPPED: qemu-system-aarch64 not found"; exit 77; }
A=$root/kernel/arch/aarch64
cflags=(--target=aarch64-none-elf -ffreestanding -fno-pic -mgeneral-regs-only -O2 -Wall -Wextra -Werror "-I$A")
build() { # build <mode>
  local m=$1 o=$tmp/m$1; mkdir -p "$o"
  for f in "$here/probe.c" "$A/fdt.c" "$A/pci_ecam.c"; do clang "${cflags[@]}" -DPROBE_MODE="$m" -c "$f" -o "$o/$(basename "$f").o" || return 1; done
  clang "${cflags[@]}" -c "$A/start.S" -o "$o/start.o" || return 1
  ld.lld -nostdlib -static -T "$A/linker.ld" "$o"/*.o -o "$o/k.elf" || return 1
  llvm-objcopy -O binary "$o/k.elf" "$o/Image"
}
nr=(-no-reboot); bad=0
run_case() { # run_case <mode> <name> <expected qemu rc> <extra qemu args...>
  local m=$1 n=$2 want=$3; shift 3; local o=$tmp/m$m rc=0
  local argv=(qemu-system-aarch64 -M virt -cpu cortex-a57 -m 128 -display none -nodefaults -serial "file:$o/serial.log" "${nr[@]}" "$@" -kernel "$o/Image")
  python3 "$root/tests/boot/guard.py" -- "${argv[@]}" 2>"$o/guard.err" || { echo "RESULT mode=$m $n GUARD-REJECTED $(head -c 200 "$o/guard.err")"; return; }
  timeout 20 "${argv[@]}" >/dev/null 2>"$o/qemu.err" </dev/null || rc=$?
  if [ "$rc" = "$want" ]; then verdict=as-measured; else verdict="UNEXPECTED(want $want)"; bad=1; fi
  echo "RESULT mode=$m $n qemu_rc=$rc $verdict serial=$(sed 's/\r//' "$o/serial.log" 2>/dev/null | tr '\n' '|')"
}
for m in 1 2 3 4; do build $m || { echo "build failed mode $m"; exit 70; }; done
run_case 2 psci-system-off 0
run_case 3 psci-system-reset-no-reboot 0
run_case 4 spin-timeout 124
run_case 1 pvpanic-no-action-flag 0 -device pvpanic-pci
run_case 1 pvpanic-exit-failure 1 -device pvpanic-pci -action panic=exit-failure
run_case 1 pvpanic-events-panicked 1 -device pvpanic-pci,events=1 -action panic=exit-failure
run_case 1 no-pvpanic-device-exit-failure 0 -action panic=exit-failure
nr=()
run_case 1 pvpanic-exit-failure-without-no-reboot 1 -device pvpanic-pci -action panic=exit-failure
run_case 1 pvpanic-default-action-without-no-reboot 0 -device pvpanic-pci
exit "$bad"
