#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK: standalone build+run of the PCI fuzzer (W08's run.sh also builds fuzz.c via its AXSRC line).
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit; never /tmp.
# Args pass through (see fuzz.c usage).
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
cache=$(mktemp -d "$base/pcifuzz.XXXXXX") || exit 2
trap 'rm -rf "$cache"' EXIT INT TERM
TMPDIR="$cache"; export TMPDIR   # clang temp files: never /tmp (RAM)
D=tests/host/pci; K=kernel/drivers/pci
clang -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra \
  -DAX_PCI_LEGACY_MOCK_PORTS -Ikernel/include -I$D -I$K -o "$cache/fuzz" $D/fuzz.c $D/fakebus.c $D/fakebus_ports.c \
  $K/pci_access.c $K/pci_ecam.c $K/pci_mcfg.c $K/pci_enum.c $K/pci_bar.c $K/pci_cap.c $K/pci_init.c $K/pci_legacy.c || exit 2
ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:disable_coredump=1 UBSAN_OPTIONS=halt_on_error=1 timeout 70 "$cache/fuzz" "$@" > "$cache/fuzz.out" 2>&1
status=$?
head -c 1048576 "$cache/fuzz.out"
exit $status
