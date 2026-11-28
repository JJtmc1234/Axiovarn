#!/bin/sh
# SPDX-License-Identifier: MIT
set -e
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogsmoke.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
${CC:-cc} -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/klog/core_smoke.c kernel/log/klog_core.c -o "$d/core_smoke"
"$d/core_smoke"
