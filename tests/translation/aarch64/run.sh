#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the AArch64 tests with host clang + ld.lld (no cross gcc needed) and run them headless.
#   int01: self-checking, prints "TR int01 PASS"   (bare metal on qemu-system-aarch64 -M virt)
#   sys01: Linux syscall ABI errno oracle, user mode only ("TR sys01 USER PASS|FAIL"), vs sys01.expect
#   int02, fp01: print "V <case> <value>" lines; compared against <name>.expect
#     "TR <name> PASS|FAIL"       bare metal, qemu-system-aarch64
#     "TR <name> USER PASS|FAIL"  same source as a static Linux binary, qemu-aarch64 user mode
# Honest scope: this tests QEMU's own AArch64 TCG and our harness. It tests no Axiovarn translator.
# Exit status is nonzero if any line is FAIL. Scratch is a private mktemp dir, removed on exit.
# A user-mode guest exit status is recorded, never retried: 124 prints "(timeout)", 128 or more prints
# "(guest signal N)", any other nonzero prints "(exit status N)"; all are FAIL. AX_QEMU_USER swaps the
# runner (harness tests use a stub that exits 139 or sends itself SIGTERM, never a real fault).
# AX_TEST_TIMEOUT (seconds, default 20) shortens the user-mode timeout for the same purpose.
# AX_SCRATCH may override the base dir but run.sh refuses one that resolves under /tmp (exit 2).
set -u
ulimit -c 0
here=$(cd "$(dirname "$0")" && pwd)
base=${AX_SCRATCH:-$HOME/.cache/axiovarn/translation}
base=$(realpath -m "$base")   # resolve //tmp and symlinks before the /tmp check (and before mkdir)
case $base in /tmp|/tmp/*) echo "run.sh: refusing a scratch dir under /tmp (RAM-backed): $base" >&2; exit 2;; esac
mkdir -p "$base"
out=$(mktemp -d -p "$base" tr-aarch64.XXXXXX)
trap 'rm -rf "$out"' EXIT
rc=0
qemu_user=${AX_QEMU_USER:-qemu-aarch64}   # override only to test the harness with a stub runner
common="-ffreestanding -fno-builtin -nostdlib -O2 -fno-stack-protector"
sysf="--target=aarch64-none-elf $common"
usrf="--target=aarch64-linux-gnu $common -DTR_USER"
fail() { echo "TR $1 FAIL${2:+ ($2)}"; rc=1; }
strip_log() { tr -d '\r' < "$1" | grep -E '^(V |S |END )' || true; }
compare() {   # compare <label> <log> <name>
  local want="$out/$3.want" got="$out/$3.got.$$"
  grep -v '^#' "$here/$3.expect" > "$want"
  strip_log "$2" > "$got"
  if diff -u "$want" "$got" > "$out/$3.diff.$$"; then echo "TR $1 PASS"
  else echo "TR $1 FAIL"; sed -n '1,20p' "$out/$3.diff.$$"; rc=1; fi
}

# --- int01 (self-checking)
clang $sysf -mgeneral-regs-only -c "$here/start.S" -o "$out/start.o"
clang $sysf -mgeneral-regs-only -c "$here/int01.c" -o "$out/int01.o"
ld.lld -T "$here/link.ld" "$out/start.o" "$out/int01.o" -o "$out/int01.elf"
timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 64 -display none -monitor none \
  -serial file:"$out/int01.log" -kernel "$out/int01.elf" -no-reboot || true
cat "$out/int01.log"
grep -q "^TR int01 PASS" "$out/int01.log" || { echo "TR int01 FAIL"; rc=1; }

# --- int02 and fp01
clang $usrf -c "$here/start-user.S" -o "$out/start-user.o"
for t in int02 fp01; do
  extra=""; [ "$t" = int02 ] && extra="-mgeneral-regs-only"
  clang $sysf $extra -c "$here/$t.c" -o "$out/$t.o"
  ld.lld -T "$here/link.ld" "$out/start.o" "$out/$t.o" -o "$out/$t.elf"
  timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 64 -display none -monitor none \
    -serial file:"$out/$t.log" -kernel "$out/$t.elf" -no-reboot || true
  compare "$t" "$out/$t.log" "$t"
  if command -v "$qemu_user" >/dev/null 2>&1; then
    clang $usrf $extra -c "$here/$t.c" -o "$out/$t-u.o"
    ld.lld -static -e _start "$out/start-user.o" "$out/$t-u.o" -o "$out/$t-user.elf"
    timeout ${AX_TEST_TIMEOUT:-20} "$qemu_user" "$out/$t-user.elf" > "$out/$t-user.log" 2>&1
    ust=$?                                  # recorded, never retried
    if   [ "$ust" -eq 124 ]; then fail "$t USER" "timeout"
    elif [ "$ust" -ge 128 ]; then fail "$t USER" "guest signal $((ust - 128))"
    elif [ "$ust" -ne 0 ];   then fail "$t USER" "exit status $ust"
    else compare "$t USER" "$out/$t-user.log" "$t"; fi
  else
    echo "TR $t USER SKIP ($qemu_user not found)"
  fi
done
# --- sys01 (user mode only: raw Linux syscalls, no bare-metal flavour)
if command -v "$qemu_user" >/dev/null 2>&1; then
  clang $usrf -c "$here/sys01.c" -o "$out/sys01.o"
  ld.lld -static -e _start "$out/start-user.o" "$out/sys01.o" -o "$out/sys01-user.elf"
  timeout ${AX_TEST_TIMEOUT:-20} "$qemu_user" "$out/sys01-user.elf" > "$out/sys01-user.log" 2>&1
  ust=$?                                  # recorded, never retried
  if   [ "$ust" -eq 124 ]; then fail "sys01 USER" "timeout"
  elif [ "$ust" -ge 128 ]; then fail "sys01 USER" "guest signal $((ust - 128))"
  elif [ "$ust" -ne 0 ];   then fail "sys01 USER" "exit status $ust"
  else compare "sys01 USER" "$out/sys01-user.log" "sys01"; fi
else
  echo "TR sys01 USER SKIP ($qemu_user not found)"
fi
exit $rc
