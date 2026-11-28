#!/bin/sh
# SPDX-License-Identifier: MIT
# NOTE: a raw `make -f kernel/Makefile.inc` build does NOT define CONFIG_CONSOLE_SERIAL/CONFIG_CONSOLE_FB, so it has no serial sink and
# never doubles; this script therefore builds through the top-level Makefile with a defconfig (CONFIG=<scratch>/config, the repo .config is untouched).
# QEMU test: the exception dump must reach the serial line exactly once per character (T034 follow-up, L04-W02).
# A #UD is raised in ring 0 after console_bringup (serial + framebuffer sinks attached). Passing = the header
# "EXCEPTION #UD" appears once and no doubled letters ("EEXXCCEEPPTTIIOONN") appear. Scratch: mktemp under $AX_TMP or ~/.cache/axiovarn, removed on exit.
#   tests/qemu/panicdup.sh              expect SINGLE text      (needs ax_console_emergency_write_nonserial in the tree)
#   tests/qemu/panicdup.sh --expect-doubled   expect the OLD doubled text (a tree without the nonserial writer: the "before" repro / negative control)
set -eu
cd "$(dirname "$0")/../.."
want=single; [ "${1:-}" = --expect-doubled ] && want=doubled
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
B=$(mktemp -d "$ROOT/panicdup.XXXXXX")
trap 'rm -rf "$B"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
# The default config (CONFIG_CONSOLE_SERIAL, CONFIG_CONSOLE_FB) decides whether a serial sink exists at all; kernel/Makefile.inc alone builds without it.
make -s CONFIG="$B/config" defconfig >/dev/null
make -s CONFIG="$B/config" BUILD="$B" CFLAGS="-DAX_PANICDUP_TEST" LDFLAGS="--wrap=bootcheck_finish" "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0
TMPDIR="$B" ISO="$B/axiovarn.iso" BUILD="$B" timeout ${QEMU_TIMEOUT:-30} scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed -E 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$B/serial.log" | tr -d '\r' > "$B/clean.log"
rg -a -n "console: attached|EXCEPTION|EEXX|AAXX|PANIC|PPAA" "$B/clean.log" | head -12 || true
single=$(rg -a -c "EXCEPTION #UD" "$B/clean.log" || true)
dbl=$(rg -a -c "EEXXCCEEPPTTIIOONN" "$B/clean.log" || true)
echo "qemu rc=$rc  single_header_lines=${single:-0} doubled_header_lines=${dbl:-0}"
if [ "$want" = single ]; then
  [ "${single:-0}" -ge 1 ] && [ "${dbl:-0}" = 0 ] && echo "PASS: each character once" || { echo "FAIL: doubled or missing dump"; exit 1; }
else
  [ "${dbl:-0}" -ge 1 ] && echo "REPRO OK: doubled dump present" || { echo "NOT REPRODUCED"; exit 1; }
fi
