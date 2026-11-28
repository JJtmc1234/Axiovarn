#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for pci_mcfg.c / pci_ecam.c. Built with ASAN+UBSAN.
# Scratch: a private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -e
cd "$(dirname "$0")/../../.."
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
T=$(mktemp -d "$base/ecam.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM
${CC:-clang} -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Ikernel/include \
  tests/host/pci_ecam/test_ecam.c kernel/drivers/pci/pci_mcfg.c kernel/drivers/pci/pci_ecam.c -o "$T/t"
ulimit -c 0
"$T/t"
