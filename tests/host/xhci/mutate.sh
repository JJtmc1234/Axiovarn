#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check of the fake xHCI model (MOCK): every mutant of fakexhci.c must make test_fakexhci fail.
# Run from anywhere; needs a clean tests/host/xhci/fakexhci.c (restored with git checkout after each mutant).
# Crash safety: every binary links nodump.h (exit 99 on a fatal signal, no core dump). The script brackets the run with
# `coredumpctl list --since <start>` and reports the number of entries; it must be 0.
cd "$(dirname "$0")/../../.." || exit 2
f=tests/host/xhci/fakexhci.c
git diff --quiet "$f" || { echo "$f has uncommitted changes, commit first" >&2; exit 2; }
start=$(date '+%Y-%m-%d %H:%M:%S')
i=0; killed=0; surv=0; noop=0
while IFS= read -r m; do
  [ -z "$m" ] && continue
  i=$((i+1))
  sed -i "$m" "$f"
  if git diff --quiet "$f"; then echo "m$i NOOP (sed did not match): $m"; noop=$((noop+1)); continue; fi
  if ./tests/host/xhci/run.sh test_fakexhci >/dev/null 2>&1; then echo "m$i SURVIVED: $m"; surv=$((surv+1)); else echo "m$i killed"; killed=$((killed+1)); fi
  git checkout -q "$f"
done <<'LIST'
s/if (v \& 0x3F) viol(fx, "DCBAAP written/if (0) viol(fx, "DCBAAP written/
s/if (v \& 0x3F) viol(fx, "ERSTBA written/if (0) viol(fx, "ERSTBA written/
s/if (o == FX_CRCR \&\& (v \& 0x30))/if (0)/
s/if (s\[i\].base \& 0x3F) viol/if (0) viol/
s/if (s\[i\].size < 16 || s\[i\].size > 4096) viol/if (0) viol/
s/if (fx->c.enforce_ac64 \&\& !fx->c.ac64 \&\& (phys >> 32))/if (0)/
s/if (fx->c.enforce_ac64 \&\& !fx->c.ac64/if (fx->c.enforce_ac64 \&\& fx->c.ac64/
s/if (!arr) { viol(fx, "R\/S set but DCBAA\[0\]/if (!arr) { if (0) viol(fx, "R\/S set but DCBAA[0]/
s/if (arr \& 0x3F) viol/if (0) viol/
s/if (pg \& (page - 1)) viol/if (0) viol/
s/if (!pg) { viol(fx, "scratchpad buffer %u pointer is 0/if (!pg) { if (0) viol(fx, "scratchpad buffer %u pointer is 0/
s/if (e\[j\] == pg) { viol/if (0) { viol/
s/uint64_t page = 4096ull << __builtin_ctz(ps);/uint64_t page = 1;/
s/if (!fx->lo_seen\[1\]) viol/if (0) viol/
s/if (!fx->lo_seen\[2\]) viol/if (0) viol/
s/if (!fx->lo_seen\[3\]) viol/if (0) viol/
s/if (!fx->lo_seen\[0\]) viol/if (0) viol/
s/if (fx->c.strict_order) fx->lo_seen\[1\] = 1;/;/
s/return fx->c.xecp_layout == 1 ? 0x3010 : 0x3000;/return 0x3000;/
s/case 0: return 2u | (fx->c.xecp_layout == 1 ? (4u << 8) : 0)/case 0: return 2u | 0/
s/has_xecp(fx) ? (0x3000u \/ 4) << 16 : 0)/(fx->c.legacy_handoff ? (0x3000u \/ 4) << 16 : 0))/
s/if (tmp.speed != p->speed)/if (0)/
s/p->speed == FX_SPEED_SUPER \&\& tmp.max_packet != 512/0/
s/if (!(fx->usbsts \& FX_STS_HCH))$/if (0)/
s/if (ca) post_cmd_event(fx, at, FX_CC_CMD_ABORTED, 0);/if (0) post_cmd_event(fx, at, FX_CC_CMD_ABORTED, 0);/
s/post_cmd_event(fx, at, FX_CC_CMD_RING_STOPPED, 0);/;/
s/if (take_fault(fx, FX_F_CMD_STUCK, NULL)) {/if (0) {/
s/if (fx->stuck) return;/if (0) return;/
s/fx->crr = 0; fx->stuck = 0; fx->st.cmd_aborts++;/fx->crr = 0; fx->stuck = 0;/
s/fx->st.ca_idle++;/;/
s/viol(fx, "CRCR written while CRR=1 (and neither CA nor CS)");/;/
s/int ca = (v \& (uint32_t)FX_CRCR_CA) != 0;/int ca = 1;/
s/uint64_t at = fx->stuck_at;/uint64_t at = fx->cmd_deq + 16;/
s/^\t\t\t\tif (fx->crr) {$/\t\t\t\tif (1) {/
s/if (fx->held_valid) {                        \/\* the race/if (0) {                        \/* the race/
s/ev_write(fx, fx->held, 0);/;/
s/if (is_cmd \&\& !fx->held_valid \&\& take_fault/if (0 \&\& take_fault/
s/return;          \/\* CA\/CS with an idle ring/;          \/* CA\/CS with an idle ring/
LIST
end=$(date '+%Y-%m-%d %H:%M:%S')
echo "mutants: $i, killed $killed, survived $surv, no-op $noop"
n=$(coredumpctl list --since "$start" --no-pager 2>/dev/null | rg -c 'test_fakexhci' || true)
echo "coredumps for test_fakexhci between '$start' and '$end': ${n:-0}"
[ "$surv" -eq 0 ] && [ "$noop" -eq 0 ]
