#!/bin/sh
# SPDX-License-Identifier: MIT
# NOT to be run unattended: ask L01 first (core-dump rule). Binaries use nodump.h; crashes exit 99.
# Mutation check for xhci_ring.c: each mutant breaks one rule (wrong cycle bit, missing toggle, ...) and the
# MOCK test must FAIL on it (exit 1). A mutant that builds but passes is a hole in the test. Exit 0 = all killed.
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/xhci-mut.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
SRC=kernel/drivers/usb/xhci_ring.c
survived=0; killed=0; crashed=0; broken=0
ONLY=$1            # optional: run only the mutant with this name
# name@old text@new text@(optional) which occurrence; "\n" and "\t" in the text are newline/tab; first occurrence is replaced
while IFS='@' read -r name old new nth; do
  [ -n "$name" ] || continue
  [ -z "$ONLY" ] || [ "$ONLY" = "$name" ] || continue
  case $name in inject-*) [ "$ONLY" = "$name" ] || continue ;; esac   # crash probe: only when asked by name
  python3 -I - "$SRC" "$T/m.c" "$old" "$new" "${nth:-1}" <<'PY' || { echo "MUTANT-SETUP-FAIL $name (pattern not found)"; broken=$((broken+1)); continue; }
import sys
src, dst, old, new, nth = sys.argv[1:6]
s = open(src).read()
old = old.replace('\\n', '\n').replace('\\t', '\t'); new = new.replace('\\n', '\n').replace('\\t', '\t')
idx = -1
for _ in range(int(nth)):
    idx = s.find(old, idx + 1)
    if idx < 0: sys.exit(1)
open(dst, 'w').write(s[:idx] + new + s[idx + len(old):])
PY
  SRC="$T/m.c" sh tests/host/xhci/ring_run.sh >"$T/out" 2>&1
  rc=$?
  case $rc in
    0) echo "SURVIVED  $name"; survived=$((survived+1)) ;;
    3) echo "NOBUILD   $name"; broken=$((broken+1)) ;;
    99) echo "CRASHED   $name (fatal signal, exit 99, no core): a FINDING, not a clean kill"; crashed=$((crashed+1)) ;;
    *) echo "killed    $name"; killed=$((killed+1)) ;;
  esac
done <<'LIST'
cycle-bit-inverted@vwr32(&t->control, (control & ~XHCI_TRB_CYCLE) | (r->pcs ? XHCI_TRB_CYCLE : 0u));@vwr32(&t->control, (control & ~XHCI_TRB_CYCLE) | (r->pcs ? 0u : XHCI_TRB_CYCLE));
no-cycle-toggle-at-wrap@r->enq = 0;\n\t\tr->pcs ^= 1u;@r->enq = 0;
link-tc-flag-missing@vwr32(&lk->control, XHCI_TRB_MK(XHCI_TRB_LINK, XHCI_TRB_LINK_TC) | (r->pcs ? XHCI_TRB_CYCLE : 0u));@vwr32(&lk->control, XHCI_TRB_MK(XHCI_TRB_LINK, 0) | (r->pcs ? XHCI_TRB_CYCLE : 0u));
link-cycle-not-published@vwr32(&lk->control, XHCI_TRB_MK(XHCI_TRB_LINK, XHCI_TRB_LINK_TC) | (r->pcs ? XHCI_TRB_CYCLE : 0u));@(void)lk;
event-ccs-not-toggled@r->ev_ccs ^= 1u;@
erdp-ehb-missing@(r->ev_phys + (u64)r->ev_deq * XHCI_TRB_SIZE) | ERDP_EHB@(r->ev_phys + (u64)r->ev_deq * XHCI_TRB_SIZE)
event-cycle-ignored@if ((ctl & XHCI_TRB_CYCLE) != r->ev_ccs)@if (0)
erstsz-not-written@xhci_wr32(x, x->rt_off + IR_ERSTSZ, 1);@
crcr-rcs-missing@xhci_ring_phys(r->cmd) | CRCR_RCS@xhci_ring_phys(r->cmd)
timeout-reports-success@return XHCI_E_TIMEOUT;@return 0;
completion-code-ignored@int err = xhci_cc_to_err(cc);@int err = 0;
ring-full-not-checked@if (r->used >= r->n - 1)@if (0)
boundary-rule-removed@|| ((b & 0xFFFFu) + size) > 0x10000u@
misaligned-pointer-accepted@if (!r->cmd || (p & 15u))@if (!r->cmd)
link-trb-accepted-as-completion@(u64)(r->cmd->n - 1) * XHCI_TRB_SIZE@(u64)(r->cmd->n) * XHCI_TRB_SIZE
enable-slot-range-unchecked@if (slot == 0 || slot > x->max_slots_en) {\n\t\t\tr->n_cmd_fail++;@if (0) {\n\t\t\tr->n_cmd_fail++;
late-completion-not-cleared-in-route@r->cmd_pending_phys = 0;               /* late completion of a timed-out command */@
pending-not-cleared-on-success@r->cmd_pending_phys = 0;\n\tif (completion)@if (completion)
busy-check-removed@if (r->cmd_pending_phys) {@if (0) {
bad-slot-transfer-stashed@if (slot == 0 || slot > x->max_slots_en) {\n\t\t\tif (++r->n_bad_slot@if (0) {\n\t\t\tif (++r->n_bad_slot
stash-overflow-unchecked@if (r->xfer_count >= XHCI_STASH_XFER) {@if (0) {
wedged-waits-full-timeout@poll_for(x, 0, match_cmd, &r->cmd_pending_phys, &ev)@poll_for(x, r->cmd_timeout_us, match_cmd, &r->cmd_pending_phys, &ev)
bus-address-not-used@uint64_t b = ax_phys_to_bus(p);@uint64_t b = p;
port-bound-removed@if (port == 0 || port > x->max_ports) {@if (port == 0) {
poll-cap-20s@#define POLL_MAX_ITERS 3100000u@#define POLL_MAX_ITERS 1000000u
free-leaves-regs@if (xhci_rd32(x, x->op_off + XHCI_OP_USBSTS) & XHCI_STS_HCH) {@if (0) {
abort-no-ca-write@xhci_wr32(x, x->op_off + OP_CRCR, CRCR_CA);@(void)0;
abort-no-align@	ring_align_enq(r->cmd);@	(void)ring_align_enq;
abort-skipped-slot-left-zero@vwr32(&t->control, XHCI_TRB_MK(XHCI_CMD_NOOP, 0) | (r->pcs ? XHCI_TRB_CYCLE : 0u));@vwr32(&t->control, 0);
abort-restart-cycle-lost@| (xhci_ring_cycle(r->cmd) ? CRCR_RCS : 0));@| 0);
abort-crr-wait-skipped@if (!(lo & CRCR_CRR)) {@if (1) {
abort-timeout-returns-ok@return XHCI_E_TIMEOUT;                 /* still wedged */@return 0;
abort-ends-on-cc25@return cc != XHCI_CC_CMD_ABORTED && (((u64)ev->param_hi << 32) | ev->param_lo) == *(const u64 *)arg;@return (((u64)ev->param_hi << 32) | ev->param_lo) == *(const u64 *)arg;
abort-wedge-log-kept@	r->busy_logged = false;\n	xhci_ring_reclaim(r->cmd);@	xhci_ring_reclaim(r->cmd);
abort-pending-kept@	r->cmd_pending_phys = 0;\n	r->busy_logged = false;@	r->busy_logged = false;
abort-no-early-look@	if (pr > 0) {\n		save_late(r, &ev);@	if (0) {\n		save_late(r, &ev);
abort-late-not-saved@static void save_late(struct xhci_rings *r, const struct xhci_trb *ev)\n{@static void save_late(struct xhci_rings *r, const struct xhci_trb *ev)\n{\n\treturn;
abort-completed-returns-zero@\t\trc = XHCI_ABORT_COMPLETED;@\t\trc = 0;
abort-early-completed-returns-zero@return XHCI_ABORT_COMPLETED;@return 0;
abort-idle-waits-full-timeout@pr = poll_for(x, idle ? ABORT_IDLE_GRACE_US : ABORT_TIMEOUT_US,@pr = poll_for(x, ABORT_TIMEOUT_US,
abort-idle-ca-not-written@\txhci_wr32(x, x->op_off + OP_CRCR, CRCR_CA);\n\tbool stopped = idle;@\tif (!idle) xhci_wr32(x, x->op_off + OP_CRCR, CRCR_CA);\n\tbool stopped = idle;
abort-idle-no-restart@\tif (pr == 0 && idle) {                         /* nothing came: the completion was lost for good */\n\t\tr->n_idle_restarts++;\n\t\tcmd_ring_restart(x, r);\n\t\treturn 0;@\tif (pr == 0 && idle) {\n\t\treturn 0;
abort-dead-in-wait-ignored@\t\tif (lo == 0xFFFFFFFFu || sts_dead(xhci_rd32(x, x->op_off + XHCI_OP_USBSTS))) {\n\t\t\txhci_ctrl_check(x, "waiting for the command ring to stop");\n\t\t\treturn XHCI_E_DEAD;\n\t\t}@
abort-idle-no-recheck@\t\t\tif (lo & CRCR_CRR && lo != 0xFFFFFFFFu) {@\t\t\tif (0) {
dead-check-before-doorbell-removed@if (xhci_ctrl_check(x, "ringing the command doorbell"))@if (0)
dead-check-in-poll-removed@		if (sts_dead(xhci_rd32(x, x->op_off + XHCI_OP_USBSTS)))\n			return XHCI_E_DEAD;\n@
dead-log-every-time@if (r && !r->dead_logged) {@if (r) {
dead-never-rearmed@r->dead_logged = false;              /* alive again: a later death is news */@(void)0;
dead-ignores-hse@(s & (XHCI_STS_HCH | XHCI_STS_HSE)) != 0@(s & XHCI_STS_HCH) != 0
doorbell-not-rung@xhci_ring_doorbell(x, 0, 0);@
inject-crash-NULL-store@r->n_events++;@*(volatile int *)0 = 0;   /* deliberate, only to prove exit 99 and no core */
LIST
echo "mutants: $killed caught by failing checks, $crashed caught by crash (exit 99), $survived missed, $broken did not apply/build"
[ "$survived" = 0 ] && [ "$broken" = 0 ] && [ "$crashed" = 0 ]
