#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/acpi/acpi_tables.c (L01-W03). ASAN+UBSAN. Scratch under ~/.cache/axiovarn/L01-W03/, deleted on exit.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_CACHE:-$HOME/.cache/axiovarn/L01-W03}
mkdir -p "$C"
T=$(mktemp -d "$C/acpi.XXXXXX"); trap 'rm -rf "$T"' EXIT
${CC:-clang} -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Ikernel/include tests/host/acpi/test_acpi.c kernel/acpi/acpi_tables.c -o "$T/t"
ulimit -c 0
"$T/t"
