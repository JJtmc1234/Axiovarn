#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test of kernel/drivers/usb/xhci_core.c. Scratch: mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}.
# Builds with clang -Wall -Wextra -Werror and ASan/UBSan, runs, and removes only its own scratch dir.
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
B=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$B" || exit 2
T=$(mktemp -d "$B/xhci-core.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
$CC -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Ikernel/include -Ikernel/drivers/usb tests/host/xhci/test_xhci_core.c kernel/drivers/usb/xhci_core.c \
    -o "$T/t" || exit 1
ulimit -c 0
"$T/t" || exit 1
# second build: without the port slice's hooks the weak defaults must make bring-up fail loudly
$CC -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -DXHCI_TEST_NOPORT \
    -Ikernel/include -Ikernel/drivers/usb tests/host/xhci/test_xhci_core.c kernel/drivers/usb/xhci_core.c -o "$T/t2" || exit 1
"$T/t2"
