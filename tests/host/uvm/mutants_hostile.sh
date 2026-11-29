#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation proof for tests/host/uvm/test_uvm_hostile.c: each mutant of kernel/mm/uvm.c must make the hostile suite FAIL.
# Run by hand. Scratch under $AX_TMP / ~/.cache/axiovarn. Host only.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/uvm}}
CC=${CC:-gcc}
mkdir -p "$C"; T=$(mktemp -d "$C/uvmh_mut.XXXXXX"); trap 'rm -rf "$T"' EXIT
rc=0
try() {
	n=$1; o=$2; w=$3; o2=${4:-}; w2=${5:-}
	MUT="$T/uvm_$n.c" python3 - "$o" "$w" "$o2" "$w2" <<'PY'
import sys, os
o, w, o2, w2 = sys.argv[1:5]
t = open('kernel/mm/uvm.c').read()
assert t.count(o) >= 1, "mutation target not found"
t = t.replace(o, w, 1)
if o2:
    assert t.count(o2) >= 1, "second mutation target not found"
    t = t.replace(o2, w2, 1)
open(os.environ['MUT'], 'w').write(t)
PY
	"$CC" -std=gnu11 -Wall -Wextra -O1 -g -DAX_HOST_TEST -Ikernel/include -include tests/host/nocore.h \
		tests/host/uvm/test_uvm_hostile.c "$T/uvm_$n.c" -o "$T/m_$n" 2>"$T/err" || { echo "mutant $n: BUILD ERROR"; cat "$T/err"; rc=1; return; }
	if "$T/m_$n" >"$T/out" 2>&1; then echo "mutant $n: SURVIVED <-- BAD"; rc=1
	else echo "mutant $n: killed by: $(grep '^FAIL' "$T/out" | sed 's/FAIL //' | head -4 | tr '\n' ' ')"; fi
}
try mmap_len_bound_removed 'if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)   /* before rounding: no wrap */' 'if (0)'
try munmap_len_bound_removed '	if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)
		return -AX_EINVAL;
	uint64_t plen' '	uint64_t plen'
try region_cap_nonfixed_removed '	if (s->nregions >= AX_UVM_MAX_REGIONS)
		return -AX_ENOMEM;
	uint64_t lo' '	uint64_t lo'
try fixed_replace_needs_one_slot 's->nregions + 2 > AX_UVM_MAX_REGIONS' 's->nregions + 1 > AX_UVM_MAX_REGIONS'
try munmap_ignores_loader '	if (sc.brk || sc.loader)
		return -AX_EINVAL;' '	if (sc.brk)
		return -AX_EINVAL;'
try fixed_allowed_over_brk 'if (sc.brk || sc.loader || (noreplace && sc.regions))' 'if (sc.loader || (noreplace && sc.regions))'
try brk_below_start_allowed '|| addr < s->brk_start ||' '||'
try brk_gap_removed 'new_top > lo - AX_UVM_BRK_GAP' 'new_top > lo'
try failed_unmap_forgets_region '			tmp[n++] = r;   /* the map layer refused: keep tracking the region whole, never forget mapped pages */
			continue;' '			/* forget */'
try shared_accepted ' || (flags & AX_MAP_SHARED))' ')'
try hole_budget_off_by_one '(next - p) / PG > budget' '(next - p) / PG >= budget'
try hole_budget_persists_across_calls 'uint64_t p = a, budget = AX_UVM_HOLE_SCAN_MAX;' 'static uint64_t persist = AX_UVM_HOLE_SCAN_MAX; uint64_t p = a, budget = persist;' 'budget -= (next - p) / PG;' 'budget -= (next - p) / PG; persist = budget;'
exit $rc
