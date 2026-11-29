#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/aarch64/run.sh: AArch64 bring-up proof (T041). Builds kernel/arch/aarch64 plus four shared files and
# boots it under qemu-system-aarch64 -M virt (TCG) with -kernel (flat arm64 Image, x0 = DTB, no firmware).
# Claim when it passes: "boots to a DTB-derived banner under TCG" and nothing more.
#
#   tests/aarch64/run.sh [--build-only | --dry-run | --judge LOG] [--case=boot|el2|fault] [--negative=n1|n2|n3|nofault] [--mem=MB]
#   --build-only  build only (make aarch64). --dry-run  print the one-line QEMU argv, run it through guard.py, start nothing (70 if refused).
#   --judge LOG   judge a serial log without QEMU: 0 only if AXV-TEST BEGIN, then PASS, then END appear in that order and no FAIL.
#
# Exit: 0 pass (or negative control behaved), 1 test failed, 64 usage, 70 harness error (including a
#   rejection by tests/boot/guard.py), 77 qemu-system-aarch64 missing (skip). QEMU rc must be 0 (PSCI SYSTEM_OFF).
# Verdict = serial AXV-TEST markers AND rc 0. Timeout (124), kill or any other rc is FAIL.
# Case fault (aarch64-fault): a test-only build (-DAX_A64_CASE_FAULT -DAX_A64_TEST_FAULT, default OFF) executes `brk #0` once;
#   the vector handler prints AXV-FAULT vec=... esr/elr/far on the DTB-derived PL011 and PSCI-offs. PASS only if vec=sync_cur_spx,
#   EC=0x3c and ELR == the brk site. Inside the guest, so no host signal and no host core dump.
# Case el2 (aarch64-el2-drop) is SEPARATE and non-blocking: -M virt,virtualization=on, entered at EL2, drops to EL1.
# Negative controls (each must make the verdict FAIL, and print NEGATIVE CONTROL OK):
#   n1  DTB with the pl011 base changed to 0x0a000000: banner must NOT appear on the real UART
#       (proves the address comes from the DTB). Needs QEMU to honour -dtb with -kernel (checked at run time).
#   nofault (with --case=fault) kernel built WITHOUT the fault trigger: no fault banner, no PASS, verdict FAIL.
#   (n1b, a DTB with broken magic, was tried and dropped: QEMU itself rejects it with rc 1 before the kernel runs.)
#   n2  kernel built with AX_A64_TEST_NO_BANNER: no PASS line.
#   n3  kernel built with AX_A64_TEST_HANG: runs into the timeout.
# Scratch: ${AX_TEST_TMP:-$HOME/.cache/axiovarn}/a64.XXXXXX (mktemp -d, never /tmp), removed by trap, only that dir.
# Build output: $AARCH64_BUILD (set by make/aarch64.mk), else $BUILD/aarch64, else <repo>/build/aarch64; absolute, under <repo>/build or ~/.cache/axiovarn.
# Build engine: kernel/Makefile.inc with KARCH=aarch64, KARCH_CFLAGS, and an explicit KSRC/KASM list (command line beats the glob).
set -u
cd "$(dirname "$0")/../.." || exit 70
REPO=$PWD
die() { echo "$(basename "$0"): error: $*" >&2; exit 70; }
usage() { sed -n '3,9p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 64; }

BUILD_ONLY=0; DRY=0; JUDGE=""; CASE=boot; NEG=""; MEM=128; WANT_JUDGE=0
for a in "$@"; do
  if [ "$WANT_JUDGE" = 1 ]; then JUDGE=$a; WANT_JUDGE=0; continue; fi
  case "$a" in
    --build-only) BUILD_ONLY=1 ;;
    --dry-run) DRY=1 ;;
    --judge) WANT_JUDGE=1 ;;
    --case=boot|--case=el2|--case=fault) CASE=${a#--case=} ;;
    --negative=n1|--negative=n2|--negative=n3|--negative=nofault) NEG=${a#--negative=} ;;
    --mem=*) MEM=${a#--mem=}; case "$MEM" in ''|*[!0-9]*) usage ;; esac ;;
    *) usage ;;
  esac
done
[ "$WANT_JUDGE" = 1 ] && usage
[ "$CASE" != boot ] && [ -n "$NEG" ] && [ "$NEG" != nofault ] && usage
[ "$NEG" = nofault ] && [ "$CASE" != fault ] && usage
CN=aarch64-boot; PASSN=aarch64.uart-from-dtb
[ "$CASE" = el2 ] && { CN=aarch64-el2-drop; PASSN=aarch64-el2-drop.uart-from-dtb; }
[ "$CASE" = fault ] && { CN=aarch64-fault; PASSN=aarch64-fault.fault-banner; }
# judge_log LOG [EXPECTED_BASE]: BEGIN, then PASS, then END in order; no FAIL. 0 = complete pass.
judge_log() {
  [ -r "$1" ] || return 1
  # fault case: a banner line AXV-FAULT vec=sync_cur_spx esr=0x...f2000000 (EC 0x3c, BRK) elr=0x<16 hex> far=0x<16 hex>
  # must sit between BEGIN and PASS.
  sed 's/\r//' "$1" | awk -v cn="$CN" -v pn="$PASSN" -v base="${2:-}" -v fault="$([ "$CASE" = fault ] && echo 1 || echo 0)" '
    /AXV-TEST FAIL/ { bad = 1 }
    st == 1 && fault == 1 && $0 ~ /^AXV-FAULT vec=sync_cur_spx esr=0x00000000f2000000 elr=0x[0-9a-f]{16} far=0x[0-9a-f]{16}$/ { fl = 1; next }
    $0 == "AXV-TEST BEGIN " cn && st == 0 { st = 1; next }
    st == 1 && index($0, "AXV-TEST PASS " pn " base=") == 1 {
      if ((base == "" || $0 == "AXV-TEST PASS " pn " base=" base) && (fault == 0 || fl == 1)) { st = 2 } ; next }
    st == 2 && $0 == "AXV-TEST END " cn { st = 3 }
    END { exit (st == 3 && !bad) ? 0 : 1 }'
}
if [ -n "$JUDGE" ]; then judge_log "$JUDGE"; exit $?; fi

CLANG=${CLANG:-clang}; LLD=${LLD:-ld.lld}; OBJCOPY=${OBJCOPY:-llvm-objcopy}; OBJDUMP=${OBJDUMP:-llvm-objdump}
QEMU=${QEMU:-qemu-system-aarch64}
for t in "$CLANG" "$LLD" "$OBJCOPY" "$OBJDUMP"; do command -v "$t" >/dev/null 2>&1 || die "missing tool: $t"; done
if [ "$BUILD_ONLY" = 0 ] && [ "$DRY" = 0 ]; then
  command -v "$QEMU" >/dev/null 2>&1 || { echo "SKIP: $QEMU not installed"; exit 77; }
  command -v python3 >/dev/null 2>&1 || die "missing tool: python3"
fi

B=${AARCH64_BUILD:-${BUILD:+$BUILD/aarch64}}; B=${B:-$REPO/build/aarch64}
case "$B" in /*) ;; *) die "BUILD must be absolute (got '$B')" ;; esac
case "$B" in "$REPO"/build/*|"$HOME"/.cache/axiovarn/*) ;; *) die "BUILD must be under $REPO/build or ~/.cache/axiovarn" ;; esac
case "$B" in *..*) die "BUILD must not contain .." ;; esac

SRCS="kernel/arch/aarch64/main.c kernel/arch/aarch64/pl011.c kernel/arch/aarch64/fdt.c
kernel/core/printk.c kernel/lib/string.c kernel/log/klog_core.c kernel/log/klog_fmt.c"
# build NAME DEFS...  -> $B/NAME/kernel.elf and Image. kernel/Makefile.inc is the engine: KARCH picks
# kernel/arch/aarch64/linker.ld and drops the other arch dirs; KARCH_CFLAGS carries the aarch64 flags.
# Command-line KSRC/KASM beat the file's find lists, which gives the explicit source list.
build() {
  local name=$1; shift; local out=$B/$name
  mkdir -p "$out" || die "cannot create $out"
  # shellcheck disable=SC2086
  make -s -f kernel/Makefile.inc BUILD="$out" KERNEL="$out/kernel.elf" KARCH=aarch64 \
       KTARGET=aarch64-none-elf KARCH_CFLAGS='-mgeneral-regs-only -mstrict-align' \
       KSRC="$(echo $SRCS)" KASM=kernel/arch/aarch64/start.S CC="$CLANG" LD="$LLD" \
       CFLAGS="-Werror -Ikernel/arch/aarch64 $*" kernel || die "kernel build failed (make -f kernel/Makefile.inc KARCH=aarch64)"
  "$OBJDUMP" -f "$out/kernel.elf" | grep -q 'file format elf64-littleaarch64' || die "kernel.elf is not elf64-littleaarch64"
  "$OBJCOPY" -O binary "$out/kernel.elf" "$out/Image" || die "objcopy failed"
  echo "built $out/Image ($(wc -c <"$out/Image") bytes)"
}

DEFS=(); NAME=boot
[ "$CASE" = fault ] && { DEFS=(-DAX_A64_CASE_FAULT -DAX_A64_TEST_FAULT); NAME=fault; }
[ "$CASE" = el2 ] && { DEFS=(-DAX_A64_CASE_EL2); NAME=el2; }
case "$NEG" in
  n2) DEFS=(-DAX_A64_TEST_NO_BANNER); NAME=neg-n2 ;;
  n3) DEFS=(-DAX_A64_TEST_HANG); NAME=neg-n3 ;;
  nofault) DEFS=(-DAX_A64_CASE_FAULT); NAME=neg-nofault ;;   # case fault, trigger OFF: no fault, no PASS
esac
if [ "$DRY" = 0 ]; then
  build "$NAME" "${DEFS[@]}"
  [ "$BUILD_ONLY" = 1 ] && exit 0
fi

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
  if [ "$DRY" = 1 ]; then echo "${argv[*]}"; exit 0; fi
  RC=0; timeout 60 "${argv[@]}" >/dev/null 2>"$d/qemu.err" </dev/null || RC=$?
}

if [ "$DRY" = 1 ]; then qrun "$d/serial.log"; fi   # prints the argv and exits 0, or exits 70 if guard.py refuses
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
sed 's/\r//' "$LOG" | grep -a 'AXV-' || true
echo "qemu exit code: $RC (0 = PSCI off; 124 = timeout), DTB uart base expected: $EXPECT, case=$CASE neg=${NEG:-none} mem=${MEM}M (TCG)"

verdict_ok() { [ "$RC" = 0 ] && judge_log "$LOG" "$EXPECT"; }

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
