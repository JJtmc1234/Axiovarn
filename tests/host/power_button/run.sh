#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/power/power_button_core.c (port recorder, no hardware). ASAN+UBSAN.
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -e
cd "$(dirname "$0")/../../.."
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
T=$(mktemp -d "$base/pwrbtn.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM
${CC:-clang} -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Ikernel/include tests/host/power_button/test_power_button.c kernel/power/power_button_core.c kernel/acpi/acpi_fadt.c kernel/acpi/acpi_tables.c -o "$T/t"
ulimit -c 0
"$T/t"
