#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/drivers/usb/xhci_port.c. Scratch: mktemp -d under ~/.cache/axiovarn/host-tests (AX_CACHE
# overrides), only that dir is removed. Never /tmp. Env: SRC=<xhci_port.c copy to test> (used by mutate.sh),
# AX_SAN=0 disables ASan/UBSan, CC (default clang).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/usb.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export TMPDIR="$T"
SRC=${SRC:-kernel/drivers/usb/xhci_port.c}
SAN=""
if [ "${AX_SAN:-1}" != 0 ]; then
  echo 'int main(void){return 0;}' > "$T/san.c"
  if $CC -fsanitize=address,undefined "$T/san.c" -o "$T/san" 2>/dev/null && "$T/san" 2>/dev/null; then
    SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
  fi
fi
# Real kernel headers win over the stubs when present (quoted includes also find kernel/drivers/usb first).
INC="-Ikernel/include -Ikernel/drivers/usb -Itests/host/usb/stubs"
# xhci_port.c's own directory is searched first for quoted includes; when SRC is a copy, add the real dir explicitly.
$CC -std=gnu11 -g -O1 -fno-pie -no-pie -Wall -Wextra -Werror -Wno-unused-parameter $SAN $INC -o "$T/test_port" tests/host/usb/test_port.c "$SRC" || exit 1
ulimit -c 0
[ -z "${BIN_OUT:-}" ] || cp "$T/test_port" "$BIN_OUT"
# The mock keeps successful devices' rings/contexts between scenarios on purpose; leak accounting is done by live_dma/live_rings checks.
export ASAN_OPTIONS=detect_leaks=0:handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigill=0:handle_sigfpe=0
"$T/test_port"
