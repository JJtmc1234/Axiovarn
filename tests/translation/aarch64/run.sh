#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build int01 with host clang + ld.lld (no cross gcc needed) and run it in QEMU, headless.
# Honest scope: this proves the TEST PROGRAM runs on QEMU's own AArch64 TCG. It tests no translator.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
base=${AX_SCRATCH:-$HOME/.cache/axiovarn/translation}
mkdir -p "$base"
out=$(mktemp -d -p "$base" tr-aarch64.XXXXXX)
trap 'rm -rf "$out"' EXIT
cf="--target=aarch64-none-elf -ffreestanding -fno-builtin -nostdlib -O2 -mgeneral-regs-only -fno-stack-protector"
clang $cf -c "$here/start.S" -o "$out/start.o"
clang $cf -c "$here/int01.c" -o "$out/int01.o"
ld.lld -T "$here/link.ld" "$out/start.o" "$out/int01.o" -o "$out/int01.elf"
timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 64 -display none -monitor none \
  -serial file:"$out/serial.log" -kernel "$out/int01.elf" -no-reboot || true
cat "$out/serial.log"
grep -q "^TR int01 PASS" "$out/serial.log"
