#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host tests for the ACPI power slice (T031-A): synthetic FADT/DSDT builders, port recorder, and every
# other test_*.c in this directory (W01 parser, W02 shutdown/reboot, W03 power button).
#
# A test_*.c may carry, anywhere in its first 20 lines:
#   /* AXSRC: kernel/acpi/foo.c kernel/power/bar.c */   kernel sources linked into the test
#   /* AXFLAGS: -DSOMETHING */                           extra compiler flags
# Every test also gets apm_nodump.h force-included (clears the dumpable flag: no core dumps, no desktop popups).
# Build: clang -g -O1 -Wall -Wextra -Werror, ASan + UBSan, -Ikernel/include -Itests/host/acpi_power.
# Usage: run.sh [test_name ...]     (no args = all test_*.c). Every test prints MOCK.
# Scratch: mktemp -d under ${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}; only that dir is removed.
# Exit: 0 all passed, 1 a test failed, 77 no compiler (skip), 2 setup error.
# Env: CC (default clang), AXP_DIR (test dir to use, default tests/host/acpi_power; mutate.sh sets it).
cd "$(dirname "$0")/../../.." || exit 2
ROOT=$(pwd -P)
D=${AXP_DIR:-tests/host/acpi_power}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "SKIP: no $CC"; exit 77; }
base=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/acpi_power.XXXXXX") || exit 2
case "$T" in "$base"/acpi_power.*) ;; *) echo "bad scratch dir"; exit 2;; esac
trap 'rm -rf "$T"' EXIT INT TERM HUP
ulimit -c 0
export TMPDIR="$T"   # compiler temporaries (assembler/linker .o files) stay out of the RAM-backed /tmp

if [ $# -gt 0 ]; then tests=$*; else tests=$(cd "$D" && ls test_*.c 2>/dev/null | sed 's/\.c$//'); fi
[ -n "$tests" ] || { echo "no tests found in $D"; exit 2; }

echo "=== MOCK ACPI power host tests (synthetic tables, recorded ports; not firmware, not hardware) ==="
pass=0; fail=0
for t in $tests; do
	src="$D/$t.c"
	[ -f "$src" ] || { echo "FAIL  $t (no such test)"; fail=$((fail+1)); continue; }
	axsrc=$(head -20 "$src" | sed -n 's/.*AXSRC:[[:space:]]*\(.*[^[:space:]*/]\)[[:space:]]*\*\/.*/\1/p' | head -1)
	axflags=$(head -20 "$src" | sed -n 's/.*AXFLAGS:[[:space:]]*\(.*[^[:space:]*/]\)[[:space:]]*\*\/.*/\1/p' | head -1)
	# shellcheck disable=SC2086
	if ! $CC -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
		-include "$D/apm_nodump.h" -Ikernel/include -I"$D" $axflags "$src" $axsrc -o "$T/$t" >"$T/$t.build" 2>&1; then
		echo "FAIL  $t (build)"; sed 's/^/    /' "$T/$t.build"; fail=$((fail+1)); continue
	fi
	if "$T/$t" >"$T/$t.out" 2>&1; then
		echo "PASS  $t  ($(tail -1 "$T/$t.out"))"; pass=$((pass+1))
	else
		echo "FAIL  $t"; sed 's/^/    /' "$T/$t.out" | tail -30; fail=$((fail+1))
	fi
done
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
