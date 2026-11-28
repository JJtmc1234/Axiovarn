#!/bin/sh
# SPDX-License-Identifier: MIT
# Build and run L04-W08's host tests (copy, kstack, mm_copy suite). Host only, not QEMU.
# Scratch: $AX_TMP (run-all) else ~/.cache/axiovarn/L04-W08, removed afterwards. Every binary links tests/host/nocore.h (no core dumps).
# Exit 0 pass, 77 skip (no sanitizer-capable compiler), else fail.
set -e
cd "$(dirname "$0")/../../.."
T=${AX_TMP:-${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/L04-W08/host}
mkdir -p "$T"; [ -n "${AX_TMP:-}" ] || trap 'rm -rf "$T"' EXIT
command -v "${CC:-gcc}" >/dev/null 2>&1 || { echo "no C compiler"; exit 77; }
CC=${CC:-gcc}; F="-Wall -Wextra -g -fsanitize=address,undefined -include tests/host/nocore.h -I kernel/include"
MM="kernel/mm/map.c kernel/mm/walk.c kernel/mm/pte.c"
$CC $F -o $T/copy tests/host/mm_w08/w08_copy_test.c kernel/mm/copy.c
$T/copy
for mode in "" "-DEXHAUST"; do
  $CC $F -DAX_HOST_TEST -DARENA_PAGES=64 -DAX_KSTACK_TEST_SIZE='(64ull*4096)' $mode \
      -o $T/kstack tests/host/mm_w08/w08_kstack_test.c kernel/mm/kstack.c $MM
  $T/kstack | grep -v '^PASS '
done
# in-kernel mm_kstack suite: type check only. It needs real stack memory, so QEMU runs it.
# NOTE: neither gcc nor clang warns on array==array (the st1.free_pages == st0.free_pages bug
# W13's QEMU run found), so w08_kstack_test.c checks the same memcmp pattern on the real
# struct ax_pmm_stats instead.
$CC -fsyntax-only -Wall -Wextra -DAXV_SELFTEST=1 -I kernel/include -I tests/host/mm_w08/shim/mm kernel/mm/test_mm_kstack.c
# the real test_axv.h pokes COM1 (inb/outb): predefine its guard and force-include the stdio shim instead
$CC $F -DAXV_SELFTEST=1 -DAX_ARCH_X86_64_TEST_AXV_H -include tests/host/mm_w08/shim/arch/x86_64/test_axv.h -I tests/host/mm_w08/shim/mm -o $T/suite \
    tests/host/mm_w08/w08_mm_copy_suite_host.c kernel/mm/test_mm_copy.c kernel/mm/copy.c $MM
ASAN_OPTIONS=detect_leaks=0 $T/suite | grep -v 'PASS mm_copy\.'
