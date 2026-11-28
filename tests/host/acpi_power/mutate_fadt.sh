#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/acpi/acpi_fadt.c, plus mutants that must make it fail. ASAN+UBSAN.
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -e
cd "$(dirname "$0")/../../.."
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
T=$(mktemp -d "$base/acpi_power.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM
CC=${CC:-clang}
FL="-g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ikernel/include -Ikernel/acpi -DAX_FADT_NO_KERNEL"
ulimit -c 0
export TMPDIR="$T"   # compiler temporaries stay out of /tmp
build() { $CC $FL tests/host/acpi_power/test_fadt_parser.c "$1" kernel/acpi/acpi_tables.c -o "$2"; }
build kernel/acpi/acpi_fadt.c "$T/t"
"$T/t"
# Mutants: each edit must be detected (test exits non-zero or the build fails). A mutant that passes = test gap.
n=0; bad=0
mut() {   # name, sed expression
    n=$((n + 1))
    sed "$2" kernel/acpi/acpi_fadt.c > "$T/m.c"
    if cmp -s "$T/m.c" kernel/acpi/acpi_fadt.c; then echo "MUTANT $1: sed did not change the file"; bad=$((bad + 1)); return; fi
    if build "$T/m.c" "$T/m" >/dev/null 2>&1 && "$T/m" >/dev/null 2>&1; then
        echo "MUTANT $1: SURVIVED (test gap)"; bad=$((bad + 1))
    else echo "MUTANT $1: killed"; fi
}
mut fadt-checksum-off      's/!sum_ok(buf, tl))$/0)/'
mut pm1a-cnt-offset        's/pick_port(buf, tl, 64, 172)/pick_port(buf, tl, 60, 172)/'
mut x-gas-space-ignored    's/b\[off\] != 1)/0)/'
mut reset-flag-bit         's/AX_FADT_FLAG_RESET_REG_SUP) != 0 \&\&/AX_FADT_FLAG_HW_REDUCED) != 0 \&\&/'
mut value-limit            's/va > 7/va > 8/'
mut second-value-limit     's/vb > 7/vb > 8/'
mut nameop-not-required    's/} else if (prev != 0x08) {/} else if (0) {/'
mut pkglen-bound           's/|| pl > tl - q)/)/'
mut elements-min           's/buf\[q\] < 2)/buf[q] < 1)/'
mut len-vs-buffer          's/if (tl > len || tl > ACPI_MAX_TABLE_LEN)$/if (tl > ACPI_MAX_TABLE_LEN)/'
mut dsdt-cap               's/tl <= cap \&\&/1 \&\&/'
mut s5-not-cleared         's/i.slp_typa = i.slp_typb = 0;//'
echo "mutants: $n, survived or broken: $bad"
[ "$bad" -eq 0 ]
