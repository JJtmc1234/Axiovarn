#!/bin/sh
# SPDX-License-Identifier: MIT
# Shows that test_crosscheck.c (builders vs the REAL parser) detects parser bugs by itself: a few mutants of
# kernel/acpi/acpi_fadt.c (same sed edits as mutate_fadt.sh) must make test_crosscheck FAIL. MOCK, ASan+UBSan.
# Scratch: mktemp -d under ${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}; only that dir is removed.
# (The s5-not-cleared mutant of mutate_fadt.sh lives in the loader, ax_fadt_load_in, which this test does not call.)
# Exit: 0 all killed, 1 a mutant survived or did not apply, 2 setup error.
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/acpi_power_mc.XXXXXX") || exit 2
case "$T" in "$base"/acpi_power_mc.*) ;; *) echo "bad scratch dir"; exit 2;; esac
trap 'rm -rf "$T"' EXIT INT TERM HUP
export TMPDIR="$T"
CC=${CC:-clang}
D=tests/host/acpi_power
FL="-g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -include $D/apm_nodump.h -Ikernel/include -Ikernel/acpi -I$D -DAX_FADT_NO_KERNEL"
ulimit -c 0
build() { $CC $FL $D/test_crosscheck.c "$1" kernel/acpi/acpi_tables.c -o "$2"; }
echo "=== MOCK: does test_crosscheck alone catch parser mutants? ==="
build kernel/acpi/acpi_fadt.c "$T/t" && "$T/t" >/dev/null || { echo "baseline FAILS"; exit 1; }
n=0; bad=0
mut() {
	n=$((n + 1))
	sed "$2" kernel/acpi/acpi_fadt.c > "$T/m.c"
	if cmp -s "$T/m.c" kernel/acpi/acpi_fadt.c; then echo "MUTANT $1: sed did not change the file"; bad=$((bad + 1)); return; fi
	if build "$T/m.c" "$T/m" >/dev/null 2>&1 && "$T/m" >/dev/null 2>&1; then
		echo "MUTANT $1: SURVIVED (cross-check gap)"; bad=$((bad + 1))
	else echo "MUTANT $1: killed"; fi
}
mut fadt-checksum-off      's/!sum_ok(buf, tl))$/0)/'
mut pm1a-cnt-offset        's/pick_port(buf, tl, 64, 172)/pick_port(buf, tl, 60, 172)/'
mut x-gas-space-ignored    's/b\[off\] != 1)/0)/'
mut reset-flag-bit         's/AX_FADT_FLAG_RESET_REG_SUP) != 0 \&\&/AX_FADT_FLAG_HW_REDUCED) != 0 \&\&/'
mut value-limit            's/va > 7/va > 8/'
mut nameop-not-required    's/} else if (prev != 0x08) {/} else if (0) {/'
mut typ-zero-is-absent      's/if (u == 0 || va > 7)/if (u == 0 || va > 7 || va == 0)/'
mut len-vs-buffer          's/if (tl > len || tl > ACPI_MAX_TABLE_LEN)$/if (tl > ACPI_MAX_TABLE_LEN)/'
echo "mutants: $n, survived or broken: $bad"
[ "$bad" -eq 0 ]
