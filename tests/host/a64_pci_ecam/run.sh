#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# HOST test for kernel/arch/aarch64/pci_ecam.c (ASan+UBSan). Scratch under ${AX_TEST_TMP:-~/.cache/axiovarn}.
# AX_PCI_SRC overrides the source (mutation checks use a scratch copy).
# Not related to tests/host/pci_ecam (T022, kernel/drivers/pci).
set -u
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
base=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$base" || exit 2
tmp=$(mktemp -d -p "$base" a64pci-host.XXXXXX) || exit 2
trap 'case "$tmp" in "$base"/a64pci-host.*) [ -d "$tmp" ] && rm -r -- "$tmp" ;; esac' EXIT
"${CC:-clang}" -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-I"$root/kernel/arch/aarch64" "${AX_PCI_SRC:-$root/kernel/arch/aarch64/pci_ecam.c}" "$here/pci_ecam_test.c" -o "$tmp/t" || exit 2
echo "HOST test (x86-64 host, ASan+UBSan). Not run on AArch64."
"$tmp/t"
