#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK: proves the fuzzer's detectors fire. Each case injects a deliberate fault (--inject) and must
# exit non-zero with the expected message and a seed. A fuzzer that cannot fail proves nothing.
cd "$(dirname "$0")/../../.." || exit 2
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit; never /tmp.
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
cache=$(mktemp -d "$base/pcifuzzst.XXXXXX") || exit 2
trap 'rm -rf "$cache"' EXIT INT TERM
TMPDIR="$cache"; export TMPDIR   # clang temp files: never /tmp (RAM)
D=tests/host/pci; K=kernel/drivers/pci
clang -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra \
  -DAX_PCI_LEGACY_MOCK_PORTS -Ikernel/include -I$D -I$K -o "$cache/fuzz_st" $D/fuzz.c $D/fakebus.c $D/fakebus_ports.c \
  $K/pci_access.c $K/pci_ecam.c $K/pci_mcfg.c $K/pci_enum.c $K/pci_bar.c $K/pci_cap.c $K/pci_init.c $K/pci_legacy.c || exit 2
fail=0
check() {  # name, expected-text, args...
  name=$1; want=$2; shift 2
  ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:disable_coredump=1 UBSAN_OPTIONS=halt_on_error=1 timeout 30 "$cache/fuzz_st" "$@" > "$cache/st.out" 2>&1; rc=$?
  if [ $rc -ne 0 ] && grep -q "$want" "$cache/st.out" && grep -q 'seed' "$cache/st.out"; then
    echo "PASS  $name (exit $rc, saw '$want', seed printed)"
  else
    echo "FAIL  $name (exit $rc, wanted '$want')"; head -5 "$cache/st.out"; fail=1
  fi
}
# core-dump protection: the binary must clear PR_SET_DUMPABLE itself, before main
if out=$("$cache/fuzz_st" --check-dumpable 2>&1); then echo "PASS  dumpable-cleared ($out)"; else echo "FAIL  dumpable-cleared ($out)"; fail=1; fi
check hang-budget   'BUG HANG'                 --iters 200 --inject hang
check hang-alarm    'HANG/TIMEOUT'             --iters 200 --inject spin --wall 3
check oob-asan      'heap-buffer-overflow'     --iters 200 --inject oob
check legacy-limit 'above 0xFF over legacy view' --iters 200 --inject legacy
# f1 oracle itself: a synthetic wrapped region must make the fuzz fail even though the real code is fixed
check f1-oracle 'BUG synthetic region' --iters 200 --inject wrap
check f1-mmio-oracle 'ax_mmio_map phys=fffffffffff00000' --iters 200 --inject wrap
check contract-oob  'out of range or misaligned' --iters 200 --inject badop
# control: without injection the same seeds must be clean
ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:disable_coredump=1 UBSAN_OPTIONS=halt_on_error=1 timeout 30 "$cache/fuzz_st" --iters 200 > "$cache/st.out" 2>&1 && echo "PASS  control (no injection, exit 0)" || { echo "FAIL  control"; fail=1; }
exit $fail
