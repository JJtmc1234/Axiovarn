#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check for xhci_port.c. Every test binary calls prctl(PR_SET_DUMPABLE,0) and turns crash signals into
# exit 99 from a constructor, so a bad mutant never dumps core. ONE=<n> runs only mutant number n (dry run).: each mutant is a one-line change to a copy; run.sh must FAIL on every one.
# Scratch: mktemp -d under ~/.cache/axiovarn/host-tests (AX_CACHE overrides). Never /tmp.
cd "$(dirname "$0")/../../.." || exit 2
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/usbmut.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export AX_CACHE="$T"
SRC=kernel/drivers/usb/xhci_port.c
caught=0; missed=0; bad=0
# name|sed expression
idx=0
while IFS='|' read -r name expr; do
  [ -n "$name" ] || continue
  idx=$((idx+1)); [ -z "${ONE:-}" ] || [ "$ONE" = "$idx" ] || continue
  sed "$expr" "$SRC" > "$T/mut.c"
  if cmp -s "$SRC" "$T/mut.c"; then echo "BAD MUTANT (no change): $name"; bad=$((bad+1)); continue; fi
  BIN_OUT="$T/mutbin" SRC="$T/mut.c" AX_SAN=0 tests/host/usb/run.sh >"$T/out.txt" 2>&1; rc=$?
  if [ "$rc" -eq 0 ]; then
    echo "MISSED:  $name"; missed=$((missed+1))
  elif [ "$rc" -eq 99 ]; then
    rip=$(sed -n 's/.*rip=0x\([0-9a-f]*\).*/\1/p' "$T/out.txt" | head -1)
    where=$(addr2line -f -e "$T/mutbin" "0x$rip" 2>/dev/null | tr '\n' ' ')
    echo "caught:  $name (crash exit 99; $(grep -m1 CRASH "$T/out.txt"); at: $where)"; caught=$((caught+1))
  elif grep -q '  FAIL \|RUNAWAY' "$T/out.txt"; then
    echo "caught:  $name ($(grep -c '  FAIL \|RUNAWAY' "$T/out.txt") failing checks, exit $rc)"; caught=$((caught+1))
  else
    echo "BAD MUTANT (does not build or crashed, not a test failure): $name"; bad=$((bad+1))
  fi
done <<'LIST'
ack mask includes PED (disables the port)|s/#define PORTSC_CHANGE  0x00FE0000u/#define PORTSC_CHANGE  0x00FE0002u/
no wait for PRC after reset|s/if (!xhci_wait32(x, xhci_portsc_off(x, i), PORTSC_PRC, PORTSC_PRC, XHCI_MS(RESET_TIMEOUT_MS)))/if (0)/
PED not required after reset|s/if (!(v \& PORTSC_PED)) {/if (0) {/
link state not required to be U0|s/if (PORTSC_PLS(v) != PLS_U0) {/if (0) {/
speed id not validated|s/if (\*speed < 1 || \*speed > 5) {/if (0) {/
empty port not detected|s/if (!(v \& PORTSC_CCS)) {\n\t\tax_log(AX_LOG_INFO/XX/;0,/if (!(v & PORTSC_CCS)) {/s//if (0) {/
slot id range not checked|s/if (res.slot_id == 0 || res.slot_id > x->max_slots_en) {/if (0) {/
command failures ignored|s/\tif (rc == 0)\n\t\treturn 0;/XX/;s/int rc = xhci_cmd_submit(x, param, 0, control, res, CMD_TIMEOUT_MS);/int rc = (void)xhci_cmd_submit(x, param, 0, control, res, CMD_TIMEOUT_MS), 0;/
no teardown on failure|s/^\trelease(x, pr, slot, slot_enabled);/\t(void)slot_enabled;/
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
bMaxPacketSize0 not validated|s/if (!ok) {/if (0) {/
no Evaluate Context for FS|s/if (want != mps) {/if (0) {/
no reclaim of EP0 ring|s/^\txhci_ring_reclaim(ring);.*$/\t(void)ring;/
LIST
echo "mutants: caught=$caught missed=$missed bad=$bad"
[ "$missed" -eq 0 ] && [ "$bad" -eq 0 ]
