#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test of kernel/drivers/usb/xhci_port.c on the real xhci_core.c and xhci_ring.c over W08's fakexhci.
# Scratch: mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}; only that dir is removed. Never /tmp.
# Env: SRC=<xhci_port.c copy to test> (port_mutants.sh), AX_SAN=0 disables ASan/UBSan, BIN_OUT=<file> keeps the binary.
# Exit: 0 pass, 1 test failure, 3 does not build, 99 crashed (nodump.h turns signals into exit 99, no core dump).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/xhci-port.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export TMPDIR="$T"
SRC=${SRC:-kernel/drivers/usb/xhci_port.c}
SAN=""
if [ "${AX_SAN:-1}" != 0 ]; then
  echo 'int main(void){return 0;}' > "$T/s.c"
  if $CC -fsanitize=address,undefined "$T/s.c" -o "$T/s" 2>/dev/null && "$T/s" 2>/dev/null; then
    SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g"
  fi
fi
export ASAN_OPTIONS=handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:abort_on_error=0:detect_leaks=0
export UBSAN_OPTIONS=abort_on_error=0:halt_on_error=1
D=tests/host/xhci
$CC -std=gnu11 -Wall -Wextra -Wno-unused-parameter $SAN -Ikernel/include -Ikernel/drivers/usb -I$D -Itests/host/dma -Itests/host/pci \
    $D/test_port_fx.c $D/fakexhci.c tests/host/dma/fake_phys.c kernel/drivers/usb/xhci_core.c kernel/drivers/usb/xhci_ring.c "$SRC" -Wl,--wrap=xhci_cmd_submit -Wl,--wrap=xhci_cmd_abort \
    -o "$T/t" || exit 3
[ -z "${BIN_OUT:-}" ] || cp "$T/t" "$BIN_OUT"
ulimit -c 0
"$T/t"
