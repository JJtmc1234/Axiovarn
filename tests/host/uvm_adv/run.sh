#!/bin/sh
# SPDX-License-Identifier: MIT
# ADVERSARIAL host suite for kernel/mm/uvm.c (T048, L04-W03), independent of tests/host/uvm. Host only: "host-tested, not QEMU-verified".
#   1. the suite must pass against kernel/mm/uvm.c;
#   2. it must FAIL CLOSED: a stub that refuses everything and a stub that accepts everything both fail it;
#   3. every mutant of uvm.c (sed/py copies, the real source is never touched) must make a NAMED case fail or crash it.
# Writes only under $AX_TMP (private dir from run-all.sh). Exit 77 = no compiler.
here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
: "${AX_TMP:?AX_TMP not set (run via tests/host/run-all.sh)}"
CC=${CC:-clang}
TMPDIR=$AX_TMP; export TMPDIR
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
command -v python3 >/dev/null 2>&1 || { echo "python3 not installed"; exit 77; }
SAN=""
echo 'int main(void){return 0;}' > "$AX_TMP/probe.c"
if $CC -fsanitize=address,undefined "$AX_TMP/probe.c" -o "$AX_TMP/probe" 2>/dev/null && "$AX_TMP/probe"; then SAN="-fsanitize=address,undefined"; fi
src="$root/kernel/mm/uvm.c"
build() { # <uvm source> <out> [extra cc flags]
  $CC -std=gnu11 -Wall -Wextra -Werror $3 -O1 -g $SAN -DAX_HOST_TEST -I"$root/kernel/include" -include "$root/tests/host/nocore.h" \
    "$here/test_uvm_adv.c" "$1" -o "$2"
}
build "$src" "$AX_TMP/adv" || exit 1
"$AX_TMP/adv" || { echo "AXV-TEST FAIL host_uvm_adv.suite"; exit 1; }
echo "AXV-TEST PASS host_uvm_adv.suite"

# ---- fail closed ----
cat > "$AX_TMP/stub_deny.c" <<'EOT'
#include <ax/uvm.h>
void ax_uvm_init(struct ax_uvm_state *s, uint64_t b) { (void)b; s->nregions = 0; s->brk_start = 0; s->brk_cur = 0; s->mmap_cursor = 0; }
void ax_uvm_fork(struct ax_uvm_state *c, const struct ax_uvm_state *p) { (void)c; (void)p; }
uint64_t ax_uvm_brk(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t x) { (void)s; (void)a; (void)x; return 0; }
int64_t ax_uvm_mmap(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t h, uint64_t l, uint64_t p, uint64_t f) { (void)s; (void)a; (void)h; (void)l; (void)p; (void)f; return -22; }
int64_t ax_uvm_munmap(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t x, uint64_t l) { (void)s; (void)a; (void)x; (void)l; return -22; }
EOT
cat > "$AX_TMP/stub_allow.c" <<'EOT'
#include <ax/uvm.h>
void ax_uvm_init(struct ax_uvm_state *s, uint64_t b) { s->nregions = 0; s->brk_start = b; s->brk_cur = b; s->mmap_cursor = 0x7000000000ull; }
void ax_uvm_fork(struct ax_uvm_state *c, const struct ax_uvm_state *p) { *c = *p; }
uint64_t ax_uvm_brk(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t x) { (void)a; if (x) s->brk_cur = x; return s->brk_cur; }
int64_t ax_uvm_mmap(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t h, uint64_t l, uint64_t p, uint64_t f) { (void)s; (void)a; (void)l; (void)p; (void)f; return (int64_t)(h ? h : 0x10000000); }
int64_t ax_uvm_munmap(struct ax_uvm_state *s, struct ax_aspace *a, uint64_t x, uint64_t l) { (void)s; (void)a; (void)x; (void)l; return 0; }
EOT
rc=0
for st in deny allow; do
  build "$AX_TMP/stub_$st.c" "$AX_TMP/stub_$st" || { echo "stub $st does not build"; exit 1; }
  if "$AX_TMP/stub_$st" >"$AX_TMP/stub_$st.out" 2>&1; then echo "AXV-TEST FAIL host_uvm_adv.fail_closed_$st (suite PASSED a stub that $st everything)"; rc=1
  else echo "AXV-TEST PASS host_uvm_adv.fail_closed_$st ($(grep -c '^FAIL' "$AX_TMP/stub_$st.out") case(s) failed)"; fi
done

# ---- mutants ----
mutate() { # name old new   (old must occur exactly once)
  python3 - "$src" "$AX_TMP/mut_$1.c" "$2" "$3" <<'PY'
import sys
src, dst, old, new = sys.argv[1:5]
t = open(src).read()
if t.count(old) != 1:
    sys.exit("mutation target for %s found %d times (source drifted)" % (dst, t.count(old)))
open(dst, "w").write(t.replace(old, new, 1))
PY
}
try() { # name old new
  mutate "$1" "$2" "$3" || { echo "AXV-TEST FAIL host_uvm_adv.mutant_$1 (target missing)"; rc=1; return; }
  build "$AX_TMP/mut_$1.c" "$AX_TMP/m_$1" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-function" || { echo "AXV-TEST FAIL host_uvm_adv.mutant_$1 (does not build)"; rc=1; return; }
  if "$AX_TMP/m_$1" >"$AX_TMP/m_$1.out" 2>&1; then echo "AXV-TEST FAIL host_uvm_adv.mutant_$1 (SURVIVED)"; rc=1
  else
    k=$(grep '^FAIL' "$AX_TMP/m_$1.out" | sed 's/^FAIL //' | head -3 | tr '\n' ' ')
    [ -n "$k" ] || k="CRASH in case $(grep '^RUN ' "$AX_TMP/m_$1.out" | tail -1 | sed 's/^RUN //') ($(grep -m1 -oE 'AddressSanitizer: [a-z-]+|runtime error' "$AX_TMP/m_$1.out"))"
    echo "AXV-TEST PASS host_uvm_adv.mutant_$1 (killed by: $k)"
  fi
}
try round_before_check 'if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)   /* before rounding: no wrap */' 'if (((len + PGM) & ~PGM) > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)'
try narrow_prot_first 'if (prot & ~(uint64_t)(AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC))' 'if ((uint32_t)prot & ~(uint32_t)(AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC))'
try munmap_skip_range_validation '
	if (!ax_user_range_valid(addr, plen))
		return -AX_EINVAL;
	if (classify' '
	if (classify'
try skip_rollback '		if (rc == 0) {
			nx_note();' '		insert(s, addr, plen, (uint32_t)prot); s->mmap_cursor = addr;
		if (rc == 0) {
			nx_note();'
try overlap_undetected 'return a < b + blen && b < a + alen;' 'return 0;'
try brk_below_start '|| addr < s->brk_start ||' '||'
try fork_no_region_copy '		child->regions[i] = parent->regions[i];' '		(void)i;'
try brk_shrink_without_unmap 'if (ax_unmap_user(as, new_top, old_top - new_top) != 0)' 'if (0)'
try nx_log_every_time '!__atomic_exchange_n(&nx_logged, 1, __ATOMIC_RELAXED)' '1'
try munmap_loader_allowed '	if (sc.brk || sc.loader)
		return -AX_EINVAL;
	if (sc.split' '	if (0)
		return -AX_EINVAL;
	if (sc.split'
try munmap_split_no_slot_check 'if (sc.split && s->nregions + 1 > AX_UVM_MAX_REGIONS)' 'if (0)'
try fixed_noreplace_ignored 'if (sc.brk || sc.loader || (noreplace && sc.regions))' 'if (sc.brk || sc.loader)'
[ $rc -eq 0 ] || { echo "AXV-TEST FAIL host_uvm_adv"; exit 1; }
echo "AXV-TEST PASS host_uvm_adv"
exit 0
