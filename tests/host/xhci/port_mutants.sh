#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check for xhci_port.c: each mutant is a one-line change to a copy; port_fx_run.sh must FAIL on every one.
# Every test binary has nodump.h (no core dumps; crash = exit 99, counted as killed and reported with the crash site
# when the binary prints one). ONE=<n> runs only mutant n. Scratch: mktemp -d under ~/.cache/axiovarn/host-tests.
cd "$(dirname "$0")/../../.." || exit 2
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/xhci-pmut.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export AX_CACHE="$T"
SRC=kernel/drivers/usb/xhci_port.c
killed=0; crashed=0; missed=0; known=0; bad=0; idx=0
# Survivors we understand. Anything else that survives is a failure. Reasons are printed with each.
why() { case "$1" in
  'slot id range not checked') echo 'equivalent ONLY WHILE the W06 xhci_cmd rejects slot ids outside 1..max_slots (XHCI_E_PROTO); if that gate goes, this mutant must be killed by a test' ;;
  'short 8-byte header accepted') echo 'equivalent while the descriptor buffer is zeroed: bMaxPacketSize0 then reads 0 and is rejected anyway' ;;
  'no reclaim of EP0 ring') echo 'not observable through the public API: 6 TRBs of a 64-TRB ring are used per device' ;;
  *) return 1 ;; esac; }
while IFS='|' read -r name expr; do
  [ -n "$name" ] || continue
  idx=$((idx+1)); [ -z "${ONE:-}" ] || [ "$ONE" = "$idx" ] || continue
  sed "$expr" "$SRC" > "$T/mut.c"
  if cmp -s "$SRC" "$T/mut.c"; then echo "BAD MUTANT (no change): $name"; bad=$((bad+1)); continue; fi
  SRC="$T/mut.c" AX_SAN=0 tests/host/xhci/port_fx_run.sh >"$T/out.txt" 2>&1; rc=$?
  if [ "$rc" -eq 0 ]; then
    if r=$(why "$name"); then echo "survived (known): $name -- $r"; known=$((known+1)); else echo "MISSED:  $name"; missed=$((missed+1)); fi
  elif [ "$rc" -eq 3 ]; then echo "BAD MUTANT (does not build): $name"; bad=$((bad+1))
  elif [ "$rc" -eq 99 ]; then echo "killed by crash (exit 99): $name  [$(grep -m1 CRASH "$T/out.txt")]"; crashed=$((crashed+1))
  else echo "killed:  $name ($(grep -c '  FAIL ' "$T/out.txt") failing checks)"; killed=$((killed+1)); fi
done <<'LIST'
PED written together with PR (disables the port)|s/xhci_portsc_update(x, i, rst, 0);/xhci_portsc_update(x, i, rst | PORTSC_PED, 0);/
no wait for PRC after reset|s/if (!xhci_wait32(x, xhci_portsc_off(x, i), PORTSC_PRC, PORTSC_PRC, XHCI_MS(RESET_TIMEOUT_MS)))/if (0)/
PED not required after reset|s/if (!(v \& PORTSC_PED)) {/if (0) {/
link state not required to be U0|s/if (PORTSC_PLS(v) != PLS_U0) {/if (0) {/
speed id not validated|s/if (\*speed < 1 || \*speed > 5) {/if (0) {/
empty port not detected|0,/if (!(v & PORTSC_CCS)) {/s//if (0) {/
slot id range not checked|s/if (res.slot_id == 0 || res.slot_id > x->max_slots_en) {/if (0) {/
command failures ignored|s/^\tif (rc == 0)$/\tif (1)/
no teardown on failure|s/^\trelease(x, pr, slot, slot_enabled);/\tif (0) release(x, pr, slot, slot_enabled);/
short 18-byte descriptor accepted|s/if (got < 18 || d\[0\] < 18 || d\[1\] != 1) {/if (0) {/
short 8-byte header accepted|s/if (got < 8 || d\[1\] != 1 || d\[0\] < 8) {/if (0) {/
DCS bit missing in TR dequeue|s/ep0\[2\] = lo32(ring_phys) | 1u;/ep0[2] = lo32(ring_phys);/
root hub port number off by one|s/slot\[1\] = ((u32)(port0 + 1) << 16);/slot[1] = ((u32)port0 << 16);/
context size hardcoded to 32|s/cs = x->ctx_size/cs = 32u/
speed field missing in slot context|s/slot\[0\] = (speed << 20) | (1u << 27);/slot[0] = (1u << 27);/
EP0 type wrong|s/(4u << 3) | (mps << 16)/(2u << 3) | (mps << 16)/
transfer cc not checked|s/if (r->cc != CC_SUCCESS \&\& !(allow_short \&\& r->cc == CC_SHORT)) {/if (0) {/
event TRB not matched|s/if (r->trb_phys != want_trb) {/if (0) {/
residual not bounded|s/if (r.residual > len) {/if (0) {/
bMaxPacketSize0 not validated|s/if (!ok) {/if (!ok \&\& 0) {/
no Evaluate Context for FS|s/if (want != mps) {/if (0) {/
no reclaim of EP0 ring|s/^\txhci_ring_reclaim(ring);.*$/\t(void)ring;/
no health check before each command|s/^\tif (!ctrl_alive(x, what))$/\tif (0)/
no health check before the EP0 doorbell|s/^\tif (!ctrl_alive(x, "ringing the EP0 doorbell"))$/\tif (0)/
no health check before each port|s/^\t\tif (g_wedged || !ctrl_alive(x, "scanning the port"))$/\t\tif (g_wedged)/
Disable Slot sent to a dead controller|s/^\t\tif (!ctrl_dead(x) \&\&$/\t\tif (1 \&\&/
failed device not counted|s/failed += enumerate_one(x, i);/(void)enumerate_one(x, i);/
empty port counted as failure|s/return rc > 0 ? 0 : 1;/return 1;/
command abort skipped after a timeout|s/^\t\tab = abort_pending(x, port);$/\t\tab = 0;/
command counted as completed after an abort|s/^\t\tab = abort_pending(x, port);$/\t\tab = abort_pending(x, port); return 0;/
no log line for the possible slot leak|s/^\t\t\t\tax_log(AX_LOG_WARN,$/\t\t\t\tif (0) ax_log(AX_LOG_WARN,/
completed-at-abort result ignored (port failed)|s/if (ab == XHCI_ABORT_COMPLETED \&\& xhci_cmd_late_result/if (0 \&\& xhci_cmd_late_result/
error completion at abort counted as success|s/^\t\t\tif (res->cc == XHCI_CC_SUCCESS)$/\t\t\tif (1)/
scan continues after a failed abort|s/^\tg_wedged = true;$/\t(void)0;/
scan continues after a wedged ring|s/if (g_wedged || !ctrl_alive(x, "scanning the port"))/if (!ctrl_alive(x, "scanning the port"))/
contexts allocated without AX_DMA_32BIT|s/x->ac64 ? 0u : AX_DMA_32BIT/0u/
no CCS settle wait|s/^\txhci_delay_us(x, CCS_SETTLE_MS \* 1000u);.*$/\t(void)0;/
CCS settle too short|s/#define CCS_SETTLE_MS     100u/#define CCS_SETTLE_MS     50u/
DCBAA cleared before Disable Slot|s/^\t\tif (!ctrl_dead(x) \&\&$/\t\tx->dcbaa[slot] = 0; if (!ctrl_dead(x) \&\&/
dev_info returns -2 for no device|s/!out || !g_port\[n\].info.valid)/!out) return -1; if (!g_port[n].info.valid) return -2; if (0)/
LIST
echo "mutants: killed=$killed killed_by_crash=$crashed survived_known=$known missed=$missed bad=$bad"
[ "$missed" -eq 0 ] && [ "$bad" -eq 0 ]
