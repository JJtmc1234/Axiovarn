#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/aarch64/run.sh: AArch64 bring-up proof (T041). Builds kernel/arch/aarch64 plus four shared files and
# boots it under qemu-system-aarch64 -M virt (TCG) with -kernel (flat arm64 Image, x0 = DTB, no firmware).
# Claim when it passes: "boots to a DTB-derived banner under TCG" and nothing more.
#
#   tests/aarch64/run.sh [--build-only] [--case=boot|el2] [--negative=n1|n2|n3] [--mem=MB]
#
# Exit: 0 pass (or negative control behaved), 1 test failed, 64 usage, 70 harness error (including a
#   rejection by tests/boot/guard.py), 77 qemu-system-aarch64 missing (skip). QEMU rc must be 0 (PSCI SYSTEM_OFF).
# Verdict = serial AXV-TEST markers AND rc 0. Timeout (124), kill or any other rc is FAIL.
# Case el2 (aarch64-el2-drop) is SEPARATE and non-blocking: -M virt,virtualization=on, entered at EL2, drops to EL1.
# Negative controls (each must make the verdict FAIL, and print NEGATIVE CONTROL OK):
#   n1  DTB with the pl011 base changed to 0x0a000000: banner must NOT appear on the real UART
#       (proves the address comes from the DTB). Needs QEMU to honour -dtb with -kernel (checked at run time).
#   (n1b, a DTB with broken magic, was tried and dropped: QEMU itself rejects it with rc 1 before the kernel runs.)
#   n2  kernel built with AX_A64_TEST_NO_BANNER: no PASS line.
#   n3  kernel built with AX_A64_TEST_HANG: runs into the timeout.
# Scratch: ${AX_TEST_TMP:-$HOME/.cache/axiovarn}/a64.XXXXXX (mktemp -d, never /tmp), removed by trap, only that dir.
# Build output: $BUILD (default <repo>/build/aarch64; absolute, under <repo>/build or ~/.cache/axiovarn).
set -u
cd "$(dirname "$0")/../.." || exit 70
REPO=$PWD
die() { echo "$(basename "$0"): error: $*" >&2; exit 70; }
usage() { sed -n '3,9p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 64; }

BUILD_ONLY=0; CASE=boot; NEG=""; MEM=128
for a in "$@"; do
  case "$a" in
    --build-only) BUILD_ONLY=1 ;;
    --case=boot|--case=el2) CASE=${a#--case=} ;;
    --negative=n1|--negative=n2|--negative=n3) NEG=${a#--negative=} ;;
    --mem=*) MEM=${a#--mem=}; case "$MEM" in ''|*[!0-9]*) usage ;; esac ;;
    *) usage ;;
  esac
done
[ "$CASE" = el2 ] && [ -n "$NEG" ] && usage

CLANG=${CLANG:-clang}; LLD=${LLD:-ld.lld}; OBJCOPY=${OBJCOPY:-llvm-objcopy}; OBJDUMP=${OBJDUMP:-llvm-objdump}
QEMU=${QEMU:-qemu-system-aarch64}
for t in "$CLANG" "$LLD" "$OBJCOPY" "$OBJDUMP"; do command -v "$t" >/dev/null 2>&1 || die "missing tool: $t"; done
if [ "$BUILD_ONLY" = 0 ]; then
  command -v "$QEMU" >/dev/null 2>&1 || { echo "SKIP: $QEMU not installed"; exit 77; }
  command -v python3 >/dev/null 2>&1 || die "missing tool: python3"
fi

B=${BUILD:-$REPO/build/aarch64}
case "$B" in /*) ;; *) die "BUILD must be absolute (got '$B')" ;; esac
case "$B" in "$REPO"/build/*|"$HOME"/.cache/axiovarn/*) ;; *) die "BUILD must be under $REPO/build or ~/.cache/axiovarn" ;; esac
case "$B" in *..*) die "BUILD must not contain .." ;; esac

SRCS="kernel/arch/aarch64/main.c kernel/arch/aarch64/pl011.c kernel/arch/aarch64/fdt.c
kernel/core/printk.c kernel/lib/string.c kernel/log/klog_core.c kernel/log/klog_fmt.c"
# build NAME DEFS...  -> $B/NAME/Image ; DEFS are -D flags
build() {
  local name=$1; shift; local out=$B/$name f o objs=""
  mkdir -p "$out/obj" || die "cannot create $out"
  local cf=(--target=aarch64-none-elf -std=gnu11 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie
            -mgeneral-regs-only -mstrict-align -O2 -g -Wall -Wextra -Werror -Ikernel/include -Ikernel/arch/aarch64 "$@")
  for f in kernel/arch/aarch64/start.S $SRCS; do
    o=$out/obj/$(echo "$f" | tr / _).o
    case "$f" in *.S) "$CLANG" "${cf[@]}" -x assembler-with-cpp -D__ASSEMBLY__ -c "$f" -o "$o" ;;
                 *)   "$CLANG" "${cf[@]}" -c "$f" -o "$o" ;; esac || die "compile failed: $f"
    objs="$objs $o"
  done
  # shellcheck disable=SC2086
  "$LLD" -nostdlib -static --fatal-warnings -T kernel/arch/aarch64/linker.ld $objs -o "$out/kernel.elf" || die "link failed"
  "$OBJDUMP" -f "$out/kernel.elf" | grep -q 'file format elf64-littleaarch64' || die "kernel.elf is not elf64-littleaarch64"
  "$OBJCOPY" -O binary "$out/kernel.elf" "$out/Image" || die "objcopy failed"
  echo "built $out/Image ($(wc -c <"$out/Image") bytes)"
}

DEFS=(); NAME=boot
[ "$CASE" = el2 ] && { DEFS=(-DAX_A64_CASE_EL2); NAME=el2; }
case "$NEG" in
  n2) DEFS=(-DAX_A64_TEST_NO_BANNER); NAME=neg-n2 ;;
  n3) DEFS=(-DAX_A64_TEST_HANG); NAME=neg-n3 ;;
esac
build "$NAME" "${DEFS[@]}"
[ "$BUILD_ONLY" = 1 ] && exit 0

SB=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$SB" || die "cannot create $SB"
d=$(mktemp -d "$SB/a64.XXXXXX") || die "mktemp failed"
case "$d" in "$SB"/a64.*) ;; *) die "unexpected scratch dir $d" ;; esac
trap 'rm -rf -- "$d"' EXIT
GUARD=tests/boot/guard.py; [ -f "$GUARD" ] || die "$GUARD not found"
FT="python3 -I tests/aarch64/fdt_tool.py"

# Fixed argv, no caller pass-through. -dtb added only for n1/n1b. Always through guard.py.
qrun() {  # qrun SERIALLOG [extra argv...] -> sets RC
  local log=$1; shift
  local machine=virt; [ "$CASE" = el2 ] && machine=virt,virtualization=on
  local argv=("$QEMU" -M "$machine" -cpu cortex-a57 -m "${MEM}M" -display none -monitor none -no-reboot
              -serial "file:$log" -kernel "$B/$NAME/Image" "$@")
  case " ${argv[*]} " in *semihosting*) die "semihosting must never be used" ;; esac
  python3 -I "$GUARD" -- "${argv[@]}" 2>"$d/guard.err" || { cat "$d/guard.err" >&2; die "guard.py rejected the QEMU argv"; }
  RC=0; timeout 60 "${argv[@]}" >/dev/null 2>"$d/qemu.err" </dev/null || RC=$?
}

# 1. DTB QEMU generates for this exact machine and memory size; independent parse of the UART base.
DUMP=("$QEMU" -M "virt$([ "$CASE" = el2 ] && echo ,virtualization=on),dumpdtb=$d/virt.dtb" -cpu cortex-a57 -m "${MEM}M" -display none -nodefaults)
python3 -I "$GUARD" -- "${DUMP[@]}" 2>"$d/guard.err" || { cat "$d/guard.err" >&2; die "guard.py rejected the dumpdtb argv"; }
"${DUMP[@]}" >/dev/null 2>&1 || die "qemu dumpdtb failed"
EXPECT=$($FT pl011 "$d/virt.dtb") || die "cannot read pl011 base from the dumped DTB"

EXTRA=()
case "$NEG" in
  n1)  $FT patch "$d/virt.dtb" "$d/bad.dtb" 0x0a000000 || die "patch failed"; EXTRA=(-dtb "$d/bad.dtb") ;;
esac

LOG=$d/serial.log; : >"$LOG"
qrun "$LOG" "${EXTRA[@]}"
sed 's/\r//' "$LOG" | grep -a 'AXV-TEST' || true
echo "qemu exit code: $RC (0 = PSCI off; 124 = timeout), DTB uart base expected: $EXPECT, case=$CASE neg=${NEG:-none} mem=${MEM}M (TCG)"

CN=aarch64-boot; [ "$CASE" = el2 ] && CN=aarch64-el2-drop
verdict_ok() {
  [ "$RC" = 0 ] || return 1
  grep -aq "AXV-TEST BEGIN $CN" "$LOG" || return 1
  grep -aq "AXV-TEST END $CN" "$LOG" || return 1
  grep -aq 'AXV-TEST FAIL' "$LOG" && return 1
  grep -aq "AXV-TEST PASS $CN.uart-from-dtb base=$EXPECT\$" <(sed 's/\r//' "$LOG") || return 1
  return 0
}

if [ -n "$NEG" ]; then
  case "$NEG" in
    n1) # must produce NO banner on the real UART; the kernel must still have run (rc 0 = it reached PSCI off)
      [ "$RC" = 0 ] || { echo "NEGATIVE CONTROL INVALID (n1): QEMU rc=$RC, the kernel did not run to power-off"; exit 1; }
      if grep -aq 'AXV-TEST' "$LOG"; then
        echo "NEGATIVE CONTROL FAILED ($NEG): a banner still appeared on the real UART (kernel not reading the DTB, or QEMU ignored -dtb)"; exit 1
      fi ;;
  esac
  if verdict_ok; then echo "NEGATIVE CONTROL FAILED ($NEG): test passed but must fail"; exit 1; fi
  echo "NEGATIVE CONTROL OK ($NEG detected: verdict FAIL as required)"; exit 0
fi
if verdict_ok; then echo "AXV-TEST RESULT $CN PASS"; exit 0; fi
echo "AXV-TEST RESULT $CN FAIL (rc=$RC)"; exit 1
