#!/bin/sh
# SPDX-License-Identifier: MIT
# Scratch goes under ~/.cache/axiovarn/host-tests/ (not /tmp) and is deleted on exit.
set -e
cd "$(dirname "$0")/../.."
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C"
T=$(mktemp -d "$C/serial.XXXXXX"); trap 'rm -rf "$T"' EXIT
${CC:-cc} -Wall -Wextra -DAX_SERIAL_HOST_TEST -Ikernel/include \
  tests/serial/host_test.c kernel/arch/x86_64/serial.c -o "$T/t"
"$T/t"
