#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/power/power_button_start.c (fake FADT loader, button init, printk). ASAN+UBSAN.
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
# SRC overrides the file under test (mutation runs use a patched copy).
set -e
cd "$(dirname "$0")/../../.."
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
T=$(mktemp -d "$base/pwrstart.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM
${CC:-clang} -g -O1 -Wall -Wextra -Werror -DAX_ARCH_ENABLE_INTERRUPTS=1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Ikernel/include -Ikernel/power tests/host/power_button_start/test_start.c "${SRC:-kernel/power/power_button_start.c}" -o "$T/t"
ulimit -c 0
"$T/t"
