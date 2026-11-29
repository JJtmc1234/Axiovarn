#!/bin/bash
# SPDX-License-Identifier: MIT
# QEMU test (T034/T042 follow-up, L04-W03): hardened panic output (AX_PANIC_HARDENED).
#   tests/qemu/panic-hardened.sh [--baseline DIR]
# For each deliberate kernel fault (AX_PANIC_TEST_FAULT=1: #PF, =2: #UD) it builds two ISOs, switch OFF (default dev output) and ON
# (-DAX_PANIC_HARDENED=1), boots them in QEMU/KVM (-display none, serial file), and checks the panic text:
#   ON : RIP=kimg+0x..., CR3=<phys>, stack lines as sp+0x.., and NO kernel-half address literal anywhere in the panic text
#   OFF: the same leak checker MUST report a leak (negative control: proves the checker can see raw addresses) and RIP is raw
# With --baseline DIR (a tree = main + only the AX_PANIC_TEST_FAULT probe commit) it also builds the baseline and requires, for the
# OFF build, an IDENTICAL panic text and an identical sha256 of the debug-stripped kernel.elf (default dev output byte-identical).
# Private mktemp -d under ~/.cache/axiovarn (AX_TMP overrides the parent), removed on exit. Never /tmp. QEMU only; real hardware UNVERIFIED.
set -u
cd "$(dirname "$0")/../.." || exit 2
BASE=""; [ "${1:-}" = "--baseline" ] && BASE=$(cd "${2:?--baseline needs a dir}" && pwd -P)
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT" || exit 2
T=$(mktemp -d "$ROOT/panic-hardened.XXXXXX") || exit 2
trap 'rm -rf "${T:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
export TMPDIR="$T"
rc=0
fail() { echo "FAIL: $*"; rc=1; }
STRIP=$(command -v llvm-objcopy || command -v objcopy)
build() { # name srcdir extra-cflags
  local B="$T/b-$1"; mkdir -p "$B"
  ( cd "$2" && make defconfig BUILD="$B" CONFIG="$B/.config" >/dev/null 2>&1 &&
    make iso BUILD="$B" CONFIG="$B/.config" -j8 CFLAGS="$3" >"$T/build-$1.log" 2>&1 ) || { tail -5 "$T/build-$1.log"; return 1; }
}
boot() { # name -> $T/serial-name.txt (panic section, CR stripped)
  local W="$T/w-$1"; mkdir -p "$W"; cp /usr/share/edk2/x64/OVMF_VARS.4m.fd "$W/v.fd"
  qemu-system-x86_64 -machine q35,accel=kvm,kernel_irqchip=split -m 256M -cpu host -smp 1 \
    -drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd -drive if=pflash,format=raw,unit=1,file="$W/v.fd" \
    -display none -monitor none -no-reboot -serial file:"$W/s.log" -nic none \
    -drive if=none,id=b,media=cdrom,format=raw,readonly=on,file="$T/b-$1/axiovarn.iso" -device ide-cd,drive=b,bootindex=0 >/dev/null 2>&1 &
  local q=$! i
  for i in $(seq 40); do sleep 1; grep -aq 'KERNEL PANIC' "$W/s.log" 2>/dev/null && { sleep 2; break; }; done
  kill "$q" 2>/dev/null; wait "$q" 2>/dev/null
  tr -d '\r' <"$W/s.log" | sed -n '/AXIOVARN KERNEL PANIC/,$p' >"$T/serial-$1.txt"
}
# leak = a 16-digit hex value in the kernel half (ffff8... .. ffffffff...), bare or with 0x. Lines of the klog replay that the panic path
# prints after the dump ("[    0.000000] info ...") are boot-log text owned by printk/L06 (e.g. the hhdm= boot line, parked decision), not part of this
# switch: they are excluded from the check and counted in a NOTE instead.
klogstrip() { grep -avE '^\[ *[0-9]+\.[0-9]+\]' "$1"; }
leak() { klogstrip "$1" | grep -aEq '(^|[^0-9a-f])(0x)?ffff[89a-f][0-9a-f]{11}([^0-9a-f]|$)'; }
strip_sha() { "$STRIP" --strip-debug "$T/b-$1/kernel.elf" "$T/stripped-$1.elf" 2>/dev/null && sha256sum "$T/stripped-$1.elf" | cut -d' ' -f1; }
for k in 1 2; do
  F="-DAX_PANIC_TEST_FAULT=$k"
  build off$k . "$F" || { fail "build off$k"; continue; }
  build on$k . "$F -DAX_PANIC_HARDENED=1" || { fail "build on$k"; continue; }
  boot off$k; boot on$k
  for v in off$k on$k; do [ -s "$T/serial-$v.txt" ] || fail "$v: no panic text captured"; done
  # ON
  grep -aq 'RIP=kimg+0x' "$T/serial-on$k.txt" || fail "on$k: RIP not rendered as kimg+0x"
  grep -aq 'CR3=<phys>' "$T/serial-on$k.txt" || fail "on$k: CR3 not masked"
  grep -aq 'sp+0x00: ' "$T/serial-on$k.txt" || fail "on$k: stack dump not in offset form"
  if [ $k = 1 ]; then grep -aq 'at rip=kimg+0x' "$T/serial-on$k.txt" || fail "on$k: panic message rip not rendered"
                      grep -aq 'page fault at 0x0000000000001000' "$T/serial-on$k.txt" || fail "on$k: user-half CR2 should stay raw"; fi
  leak "$T/serial-on$k.txt" && { fail "on$k: kernel address literal in the hardened panic text:"; klogstrip "$T/serial-on$k.txt" | grep -aE '(0x)?ffff[89a-f][0-9a-f]{11}' | head -3; }
  n=$(grep -aE '^\[ *[0-9]+\.[0-9]+\]' "$T/serial-on$k.txt" | grep -acE 'ffff[89a-f][0-9a-f]{11}'); echo "NOTE fault=$k: $n klog-replay line(s) still carry a kernel address (boot log text, parked: printk/hhdm= decision)"
  # OFF = negative control for the leak checker, and raw output as before
  leak "$T/serial-off$k.txt" || fail "off$k: NEGATIVE CONTROL: the leak checker did not see raw addresses in the default output"
  grep -aq 'RIP=ffffffff8' "$T/serial-off$k.txt" || fail "off$k: default output no longer raw"
  echo "panic-hardened fault=$k: ON masked, OFF raw (leak checker saw it: control OK)"
  if [ -n "$BASE" ]; then
    build base$k "$BASE" "$F" || { fail "build base$k"; continue; }
    boot base$k
    if diff -q "$T/serial-base$k.txt" "$T/serial-off$k.txt" >/dev/null; then echo "panic-hardened fault=$k: OFF panic text IDENTICAL to baseline ($(wc -l <"$T/serial-off$k.txt") lines)"
    else fail "off$k: panic text differs from baseline"; diff "$T/serial-base$k.txt" "$T/serial-off$k.txt" | head -6; fi
    a=$(strip_sha base$k); b=$(strip_sha off$k)
    if [ -n "$a" ] && [ "$a" = "$b" ]; then echo "panic-hardened fault=$k: stripped kernel.elf identical to baseline sha256=$a"
    else echo "NOTE fault=$k: stripped kernel.elf differs from baseline ($a vs $b)"; rc=1; fi
  fi
done
[ $rc -eq 0 ] && echo "AXV-TEST PASS panic_hardened" || echo "AXV-TEST FAIL panic_hardened"
exit $rc
