#!/bin/sh
# SPDX-License-Identifier: MIT
# Host build+run of the in-kernel console suite against sibling code. HOST TESTED ONLY.
# Usage: tests/console/run-suite-host.sh <dir with ax/console.h ax/shell.h ax/inring.h ax/ldisc.h console.c shell.c inring.c ldisc.c>
# (Until the units are merged to main, export them from the sibling branches into <dir>.)
set -eu
D=${1:?dir}; ROOT=$(cd "$(dirname "$0")/../.." && pwd); B=${AXV_SCRATCH:-$HOME/.cache/axiovarn/console-tests}; mkdir -p "$B"; T=$(mktemp -d -p "$B"); trap 'rm -rf "$T"' EXIT
cat > "$T/m.c" <<'C'
#include <stdio.h>
#include <ax/console.h>
#include <ax/console_selftest.h>
static void w(struct ax_console_sink *s, const char *b, size_t n) { (void)s; fwrite(b, 1, n, stdout); }
static struct ax_console_sink ser = { .name = "stdout", .write = w };
int main(void) { ax_console_init(); ax_conin_init(); ax_console_register(&ser); return ax_console_suite_run() != 0; }
C
${CC:-gcc} -std=gnu11 -Wall -Wextra -I"$D" -I"$ROOT/kernel/include" "$T/m.c" \
  "$ROOT/kernel/console/selftest/console_suite.c" "$D/console.c" "$D/shell.c" "$D/inring.c" "$D/ldisc.c" -o "$T/suite"
echo "# HOST TESTED ONLY (not a booted kernel)"; "$T/suite"
