#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK: build and run the ACPI power fuzzer (T031 slice A). Hostile in-memory tables, not firmware.
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit; never /tmp.
# Args pass through (see fuzz.c usage). Exit status is the fuzzer's own (not head's).
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
cache=$(mktemp -d "$base/acpifuzz.XXXXXX") || exit 2
trap 'rm -rf "$cache"' EXIT INT TERM
TMPDIR="$cache"; export TMPDIR   # clang temp files: never /tmp (RAM)
SRC=${FUZZ_ACPI_SRC:-kernel/acpi/acpi_fadt.c}   # selftest points this at a mutated copy
clang -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra \
  -DAX_FADT_NO_KERNEL -Ikernel/include -Ikernel/acpi -o "$cache/fuzz" tests/host/acpi_power/fuzz.c \
  "$SRC" kernel/acpi/acpi_tables.c || exit 2
ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:handle_abort=0:handle_segv=0:handle_sigbus=0:handle_sigill=0:handle_sigfpe=0:exitcode=1 UBSAN_OPTIONS=halt_on_error=1:exitcode=1 timeout 70 "$cache/fuzz" "$@" > "$cache/fuzz.out" 2>&1
status=$?
head -c 1048576 "$cache/fuzz.out"
exit $status
