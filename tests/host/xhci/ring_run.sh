#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test of kernel/drivers/usb/xhci_ring.c against a fake xHCI controller.
# Scratch under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests} via mktemp -d, removed on exit. Never /tmp.
# Env: SRC=path to the ring source to test (default kernel/drivers/usb/xhci_ring.c; ring_mutants.sh uses it).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/xhci-ring.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export TMPDIR="$T"        # compiler temporaries stay in our private dir, never /tmp
SRC=${SRC:-kernel/drivers/usb/xhci_ring.c}
SAN=""
echo 'int main(void){return 0;}' > "$T/s.c"
if $CC -fsanitize=address,undefined "$T/s.c" -o "$T/s" 2>/dev/null && "$T/s" 2>/dev/null; then
  SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g"
fi
ulimit -c 0
# ASan/UBSan must not replace the nodump.h handlers (a sanitizer abort can dump core): crashes exit 99
export ASAN_OPTIONS=handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:abort_on_error=0:detect_leaks=0
export UBSAN_OPTIONS=abort_on_error=0:halt_on_error=1
$CC -std=gnu11 -Wall -Wextra -Werror $SAN -Ikernel/include -Ikernel/drivers/usb  -Itests/host/xhci \
    "$SRC" tests/host/xhci/ring_mem.c tests/host/xhci/ring_fake.c tests/host/xhci/test_ring.c -o "$T/test_ring" || exit 3   # 3 = does not build
"$T/test_ring"
