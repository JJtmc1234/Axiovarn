#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK: proves the ACPI power fuzzer's detectors and oracles fire. A fuzzer that cannot fail proves nothing.
#  1. injected faults in the harness (hang by CPU spin, heap overflow) must be caught with exit != 0 and a seed;
#  2. real mutants of kernel/acpi/acpi_fadt.c (one defect each, made with sed on a private copy) must be caught
#     by the oracle named in the table below; a mutant that does not change the file is itself a failure;
#  3. the unmodified parser must pass (control).
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit; never /tmp.
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/acpifzst.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
TMPDIR="$T"; export TMPDIR
SRC=kernel/acpi/acpi_fadt.c
fail=0
build() {  # out, source
  clang -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -DAX_FADT_NO_KERNEL \
    -Ikernel/include -Ikernel/acpi -o "$1" tests/host/acpi_power/fuzz.c "$2" kernel/acpi/acpi_tables.c 2>"$T/cc.err" || { echo "FAIL build"; head -5 "$T/cc.err"; return 1; }
}
run() {  # binary, args -> exit code, output in $T/o
  ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:handle_abort=0:handle_segv=0:handle_sigbus=0:handle_sigill=0:handle_sigfpe=0:exitcode=1 UBSAN_OPTIONS=halt_on_error=1:exitcode=1 timeout 30 "$@" > "$T/o" 2>&1
}
expect() {  # name, want-pattern, binary, args...
  name=$1; want=$2; bin=$3; shift 3
  run "$bin" "$@"; rc=$?
  if [ $rc -ne 0 ] && grep -q -E "$want" "$T/o" && grep -q 'seed' "$T/o"; then
    echo "PASS  $name (exit $rc, saw '$want', seed printed)"
  else
    echo "FAIL  $name (exit $rc, wanted '$want')"; head -4 "$T/o"; fail=1
  fi
}
build "$T/real" "$SRC" || exit 2
# 0. core-dump protection: the binary must have cleared PR_SET_DUMPABLE itself, before main
run "$T/real" --check-dumpable; if [ $? -eq 0 ]; then echo "PASS  dumpable-cleared ($(cat "$T/o"))"; else echo "FAIL  dumpable-cleared ($(cat "$T/o"))"; fail=1; fi
# 1. harness-level injections
expect inject-hang-timer 'HANG' "$T/real" --iters 200 --inject spin
expect inject-oob-asan 'heap-buffer-overflow' "$T/real" --iters 200 --inject oob
# 2. real mutants: name ~ sed expression ~ oracle that must fire (separator is a tilde; the expressions contain pipes)
while IFS='~' read -r name expr want; do
  [ -n "$name" ] || continue
  sed "$expr" "$SRC" > "$T/mut.c"
  if cmp -s "$SRC" "$T/mut.c"; then echo "FAIL  mutant $name did not change the source (stale pattern)"; fail=1; continue; fi
  build "$T/mut" "$T/mut.c" || { fail=1; continue; }
  expect "mutant-$name" "$want" "$T/mut" --iters 20000
  rm -f "$T/mut"
done <<'MUTANTS'
fadt-no-checksum~s/^    if (!sum_ok(buf, tl))$/    if (0)/~accepted a malformed FADT
fadt-no-length-check~s/^    if (tl > len || tl > ACPI_MAX_TABLE_LEN)$/    if (tl > ACPI_MAX_TABLE_LEN)/~accepted a malformed FADT|AddressSanitizer
fadt-no-signature~s/^    if (buf\[0\] != 'F' || buf\[1\] != 'A' || buf\[2\] != 'C' || buf\[3\] != 'P')$/    if (0)/~accepted a malformed FADT
fadt-min-length-36~s/#define FADT_MIN_LEN 116u/#define FADT_MIN_LEN 36u/~accepted a malformed FADT|AddressSanitizer
fadt-x-gas-ignored~s/^    if (xport(b, len, x_off, &p))$/    if (0)/~X_ GAS is I/O
fadt-x-gas-any-space~s/if (off + 12 > len || b\[off\] != 1)/if (off + 12 > len)/~non-I/O X_ GAS gave port
fadt-x-dsdt-ignored~s/if (tl >= 148)/if (tl >= 100000)/~dsdt_phys
fadt-reset-flag-ignored~s/(i.flags & AX_FADT_FLAG_RESET_REG_SUP) != 0 && //~reset_supported without FLAGS bit 10
fadt-hw-reduced-wrong-bit~s/i.hw_reduced = (i.flags & AX_FADT_FLAG_HW_REDUCED) != 0;/i.hw_reduced = (i.flags \& AX_FADT_FLAG_RESET_REG_SUP) != 0;/~hw_reduced != flags bit 20
s5-value-limit-removed~s/va > 7/va > 0xFF/;s/vb > 7/vb > 0xFF/~no spec-valid _S5_|above 7
s5-numelements-check-removed~s/buf\[q\] < 2/buf[q] < 1/~no spec-valid _S5_
s5-package-fit-removed~s/ || pl > tl - q)/)/~no spec-valid _S5_|AddressSanitizer
s5-scan-bound-overrun~s/i + 4 <= tl; i++/i + 4 <= tl + 8; i++/~AddressSanitizer
s5-clobbers-outputs-on-failure~s/^    int saw = 0;$/    *a = 0; int saw = 0;/~outputs modified on failure
s5-word-prefix-rejected~s/case 0x0B: if (avail < 3) return 0; \*val = rd16(p + 1); return 3;/case 0x0B: return 0;/~over-rejection
MUTANTS
# 3. control
run "$T/real" --iters 20000
if [ $? -eq 0 ]; then echo "PASS  control (unmodified parser, exit 0)"; else echo "FAIL  control"; head -5 "$T/o"; fail=1; fi
exit $fail
