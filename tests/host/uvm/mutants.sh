#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation proof for tests/host/uvm: each mutant of kernel/mm/uvm.c must make the suite FAIL, and the failing case
# names are printed. Run by hand (not by run-all). Scratch under $AX_TMP via mktemp.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/uvm}}
CC=${CC:-clang}
mkdir -p "$C"; T=$(mktemp -d "$C/uvm_mut.XXXXXX"); trap 'rm -rf "$T"' EXIT
mut() {  # name, python expression old, new
	python3 - "$1" "$2" "$3" <<'PY'
import sys
n,o,w=sys.argv[1:4]
t=open('kernel/mm/uvm.c').read()
assert t.count(o)>=1, "mutation target not found: "+n
open(sys.argv[0] if False else __import__('os').environ['MUT'],'w').write(t.replace(o,w,1))
PY
}
rc=0
try() {
	n=$1; shift
	export MUT="$T/uvm_$n.c"
	mut "$n" "$@"
	"$CC" -std=gnu11 -Wall -Wextra -O1 -g -DAX_HOST_TEST -Ikernel/include -include tests/host/nocore.h \
		tests/host/uvm/test_uvm.c "$MUT" -o "$T/m_$n" 2>"$T/err" || { echo "mutant $n: BUILD ERROR"; cat "$T/err"; rc=1; return; }
	if "$T/m_$n" >"$T/out" 2>&1; then echo "mutant $n: SURVIVED (suite passed) <-- BAD"; rc=1
	else echo "mutant $n: killed by: $(grep '^FAIL' "$T/out" | sed 's/FAIL //' | head -4 | tr '\n' ' ')"; fi
}
try off_by_one_region_end 'return a < b + blen && b < a + alen;' 'return a <= b + blen && b < a + alen;'
try brk_below_start_allowed '|| addr < s->brk_start ||' '||'
try wx_allowed '	if ((prot & AX_PROT_WRITE) && (prot & AX_PROT_EXEC))
		return -AX_EINVAL;
' ''
try rollback_skipped '		if (rc == 0) {
			nx_note();' '		if (1) {
			nx_note();'
try overlap_undetected 'return a < b + blen && b < a + alen;' 'return 0;'
try loader_undetected 'if (ax_translate(as, p, &phys, 0) == 0)' 'if (0 && ax_translate(as, p, &phys, 0) == 0)'
try fork_array_not_copied '	for (i = 0; i < AX_UVM_MAX_REGIONS; i++)
		child->regions[i] = parent->regions[i];' ''
try munmap_leaks_frames 'if (ax_unmap_user(as, ua, ue - ua) != 0) {' 'if (0) {'
try munmap_range_unchecked '	if (!ax_user_range_valid(addr, plen))
		return -AX_EINVAL;
	if (classify' '	if (classify'
try mmap_rounds_before_bound '	if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)   /* before rounding: no wrap */
		return -AX_ENOMEM;
	uint64_t plen = (len + PGM) & ~PGM;' '	uint64_t plen = (len + PGM) & ~PGM;
	if (plen > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)
		return -AX_ENOMEM;'
try prot_narrowed_first 'if (prot & ~(uint64_t)(AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC))' 'prot = (uint32_t)prot; if (prot & ~(uint64_t)(AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC))'
try nx_log_every_time '!__atomic_exchange_n(&nx_logged, 1, __ATOMIC_RELAXED)' '1'
try nx_log_never '!__atomic_exchange_n(&nx_logged, 1, __ATOMIC_RELAXED)' '0'
try brk_gap_removed 'new_top > lo - AX_UVM_BRK_GAP' 'new_top > lo'
try brk_grow_bookkeeping_first '		if (ax_map_alloc(as, old_top, new_top - old_top, AX_MAP_USER | AX_MAP_WRITE) != 0)
			return cur;' '		s->brk_cur = addr;
		if (ax_map_alloc(as, old_top, new_top - old_top, AX_MAP_USER | AX_MAP_WRITE) != 0)
			return cur;'
try brk_limit_uses_regions0 '	for (uint32_t i = 0; i < s->nregions; i++)
		if (s->regions[i].start >= top && s->regions[i].start < lo) {' '	for (uint32_t i = 0; i < s->nregions && s->nregions; i++)
		if (s->regions[i].start < lo) {'
try nx_log_level_info 'ax_log(AX_LOG_WARN, ' 'ax_log(AX_LOG_INFO, '
try cut_rewrites_on_unmap_failure 'bad = 1; tmp[n++] = r; continue;' 'bad = 1;'
try shared_private_accepted ' || (flags & AX_MAP_SHARED))' ' || 0)'
exit $rc
