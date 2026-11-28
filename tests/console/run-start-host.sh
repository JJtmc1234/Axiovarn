#!/bin/sh
# SPDX-License-Identifier: MIT
# Host end-to-end of ax_console_start() with fake hardware: HOST TESTED ONLY (not a kernel).
# Runs the console suite, then the shell, fed by TWO sources: a fake UART (serial RX via
# ax_serial_console_rx_service) and a fake i8042 (keyboard scancodes via ax_kbd_poll).
# Uses the real console core, ring, ldisc, shell and keyboard code from the repo.
# Ctrl-D on an empty line (serial) must not kill the console: "back" is typed after it.
# Exit 1 unless the typed commands produce their output and the suite is 15/15.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd); B=${AXV_SCRATCH:-$HOME/.cache/axiovarn/console-tests}; mkdir -p "$B"; T=$(mktemp -d -p "$B"); trap 'rm -rf "$T"' EXIT
C=$ROOT/kernel/console
echo 'void ax_console_start(void); int main(void){ax_console_start();return 0;}' > "$T/m.c"
${CC:-gcc} -std=gnu11 -Wall -Wextra -DCONFIG_CONSOLE_SELFTEST -DCONFIG_CONSOLE_SHELL \
  -DCONFIG_CONSOLE_SERIAL -DCONFIG_CONSOLE_FB \
  -I"$ROOT/kernel/include" -I"$C" "$T/m.c" "$ROOT/tests/console/host_serial_stub.c" \
  "$C/console_start.c" "$C/selftest/console_suite.c" \
  "$C/console.c" "$C/shell.c" "$C/inring.c" "$C/ldisc/ldisc.c" "$C/shell_console.c" "$C/shell_ldisc.c" \
  "$C/kbd_decode.c" "$C/kbd_translate.c" "$C/kbd_keymap_us.c" "$C/kbd_i8042.c" "$C/kbd_conin.c" \
  "$C/kbd_x86_io.c" -o "$T/e2e"
echo "# HOST TESTED ONLY (fake UART and fake i8042, not a booted kernel)"
timeout 20 "$T/e2e" | tr -d '\r' | tee "$T/out"
grep -qF "AXV-TEST END console pass=15 fail=0 skip=0" "$T/out" || { echo "MISSING: suite 15/15" >&2; exit 1; }
# claim test: while claimed the fake tty must get its bytes and the shell must not run them.
grep -qF 'claimer received "claimme$"' "$T/out" || { echo "MISSING: claimer did not receive its bytes" >&2; exit 1; }
if grep -q 'claimme: command not found' "$T/out"; then echo "FAIL: shell consumed claimed input" >&2; exit 1; fi
for want in ser back after kb; do
  grep -qx -- "$want" "$T/out" || { echo "MISSING output line from $want source" >&2; exit 1; }
done
