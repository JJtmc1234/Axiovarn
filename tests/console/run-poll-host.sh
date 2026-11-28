#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test of ax_console_poll_input() with a fake UART and a fake i8042.
# HOST TESTED ONLY: not a booted kernel. Exit 0 only if every check passes.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd); B=${AXV_SCRATCH:-$HOME/.cache/axiovarn/console-tests}; mkdir -p "$B"; T=$(mktemp -d -p "$B"); trap 'rm -rf "$T"' EXIT
C=$ROOT/kernel/console
${CC:-gcc} -std=gnu11 -Wall -Wextra -DCONFIG_CONSOLE_SERIAL -DCONFIG_CONSOLE_FB \
  -I"$ROOT/kernel/include" -I"$C" "$ROOT/tests/console/poll_host_stub.c" "$C/console_start.c" \
  "$C/console.c" "$C/inring.c" \
  "$C/kbd_decode.c" "$C/kbd_translate.c" "$C/kbd_keymap_us.c" "$C/kbd_i8042.c" "$C/kbd_conin.c" \
  "$C/kbd_x86_io.c" -o "$T/poll"
echo "# HOST TESTED ONLY (fake UART and fake i8042, not a booted kernel)"
timeout 20 "$T/poll"
