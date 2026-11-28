#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Mutation check for slice S2 (HOST-MODEL). Each mutant breaks ONE rule in a private copy of kernel/net; the S1 test must then
# FAIL BY A CHECK (exit 1 and an "AXV-TEST FAIL" line); a timeout, sanitizer death or build error is reported as BAD and counts as a failure
# of the mutation run. The pattern must match exactly once. The real tree is never modified. Needs the unmutated test to pass first.
# Env: S2_STUB (optional dir of stopgap headers/harness, until S0 is on main), NETHOST (harness source), CC.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
mkdir -p "$HOME/.cache/axiovarn"
W=$(mktemp -d "$HOME/.cache/axiovarn/s2mut.XXXXXX")
trap 'rm -rf "${W:?}"' EXIT
run() { # run SRC -> sets OUTTXT, RC
  OUTTXT=$("$HERE/s2_build.sh" --src "$1" ${S2_STUB:+--stub "$S2_STUB"} 2>&1); RC=$?; }
mkdir -p "$W/base/kernel"; cp -r "$REPO/kernel/net" "$W/base/kernel/net"
ln -s "$REPO/kernel/fs" "$W/base/kernel/fs"; ln -s "$REPO/kernel/include" "$W/base/kernel/include"
run "$W/base"
if [ $RC -ne 0 ]; then echo "baseline does not pass (rc=$RC); refusing to mutate"; echo "$OUTTXT" | tail -5; exit 1; fi
echo "baseline passes"
bad=0; n=0
# mutant NAME FILE 'exact old text' 'new text'
mutant() {
  n=$((n+1)); local name=$1 file=$2 old=$3 new=$4
  rm -rf "$W/m"; mkdir -p "$W/m/kernel"; cp -r "$REPO/kernel/net" "$W/m/kernel/net"
  ln -s "$REPO/kernel/fs" "$W/m/kernel/fs"; ln -s "$REPO/kernel/include" "$W/m/kernel/include"
  python3 - "$W/m/kernel/net/$file" "$old" "$new" <<'PY' || { echo "BAD   $name: pattern did not match exactly once"; bad=$((bad+1)); return; }
import sys
p,old,new=sys.argv[1:4]
s=open(p).read()
if s.count(old)!=1: sys.exit(1)
open(p,'w').write(s.replace(old,new))
PY
  run "$W/m"
  if [ $RC -eq 1 ] && echo "$OUTTXT" | grep -q '^AXV-TEST FAIL'; then
    echo "KILLED $name ($(echo "$OUTTXT" | grep -c '^AXV-TEST FAIL') checks failed)"
  else echo "BAD   $name (rc=$RC, not killed by a check)"; echo "$OUTTXT" | tail -3; bad=$((bad+1)); fi
}
mutant lifo_order            sock_dgram.c 'if (pq->tail) pq->tail->next = m; else pq->head = m;
            pq->tail = m;' 'm->next = pq->head; pq->head = m; if (!pq->tail) pq->tail = m;'
mutant msg_len_short           sock_dgram.c 'm->len = (uint32_t)n;' 'm->len = n ? (uint32_t)n - 1 : 0;'
mutant zero_len_dropped      sock_dgram.c 'if (n > AX_NET_DGRAM_MAX_BYTES) return -AX_EMSGSIZE;' 'if (n > AX_NET_DGRAM_MAX_BYTES) return -AX_EMSGSIZE;
    if (n == 0) return 0;'
mutant zero_len_no_slot      sock_dgram.c 'AXN_STORE(s->tx_space, s->tx_space - 1);' 'AXN_STORE(s->tx_space, s->tx_space - (n ? 1 : 0));'
mutant trunc_flag_never      sock_dgram.c 'if (m->len > n) *out_flags |= AX_MSG_TRUNC;
            ax_free(m);' 'ax_free(m);'
mutant trunc_on_exact_fit    sock_dgram.c 'if (m->len > n) *out_flags |= AX_MSG_TRUNC;
            ax_free(m);' 'if (m->len >= n) *out_flags |= AX_MSG_TRUNC;
            ax_free(m);'
mutant peek_no_trunc_flag    sock_dgram.c 'if (m->len > n) *out_flags |= AX_MSG_TRUNC;     /* m is still queued: read it only under the lock */' ';'
mutant peek_consumes         sock_dgram.c 'if (m && peek) {' 'if (m && peek && 0) {'
mutant n0_not_consumed       sock_dgram.c 'if (m && peek) {' 'if (m && (peek || n == 0)) {'
mutant outflags_not_cleared  sock_dgram.c '    *out_flags = 0;
' '    ;
'
mutant queue_17_accepted     sock_dgram.c 's->tx_space = AX_NET_DGRAM_MAX_MSGS;' 's->tx_space = AX_NET_DGRAM_MAX_MSGS + 1;'
mutant max_msg_rejected      sock_dgram.c 'dq_of(s)->peer_free_bytes >= n)' 'dq_of(s)->peer_free_bytes > n)'
mutant bytes_limit_ignored   sock_dgram.c 's->tx_space > 0 && dq_of(s)->peer_free_bytes >= n)' 's->tx_space > 0)'
mutant emsgsize_off_by_one   sock_dgram.c 'if (n > AX_NET_DGRAM_MAX_BYTES) return -AX_EMSGSIZE;' 'if (n > AX_NET_DGRAM_MAX_BYTES + 1) return -AX_EMSGSIZE;'
mutant slot_not_returned     sock_dgram.c 'AXN_STORE(peer->tx_space, peer->tx_space + 1);' ';'
mutant bytes_not_returned    sock_dgram.c 'AXN_STORE(dq_of(peer)->peer_free_bytes, dq_of(peer)->peer_free_bytes + m->len);' ';'
mutant econnrefused_is_epipe sock_dgram.c 'rc = -AX_ECONNREFUSED;' 'rc = -AX_EPIPE;'
mutant sigpipe_for_dgram     sock_dgram.c 'rc = -AX_ECONNREFUSED;' 'rc = -AX_ECONNREFUSED; ax_net_raise_sigpipe();'
mutant tx_closed_ignored     sock_dgram.c '} else if (s->tx_closed) {' '} else if (0) {'
mutant queued_lost_on_close  sock_dgram.c 'm = q->head;
        if (m && peek)' 'm = s->rx_eof ? NULL : q->head;
        if (m && peek)'
mutant eof_zero_after_close  sock_dgram.c 'if (nb) return -AX_EAGAIN;                            /* also after the peer closed (EXACT) */' 'if (nb) return s->rx_eof ? 0 : -AX_EAGAIN;'
mutant blocking_acts_nonblock sock_dgram.c 'int nb = s->nonblock || (in_flags & AX_MSG_DONTWAIT);' 'int nb = 1;'
mutant dontwait_ignored_send sock_dgram.c 'int nb = s->nonblock || (msg_flags & AX_MSG_DONTWAIT);' 'int nb = s->nonblock; (void)msg_flags;'
mutant nonblock_ignored_recv sock_dgram.c 'int nb = s->nonblock || (in_flags & AX_MSG_DONTWAIT);' 'int nb = (in_flags & AX_MSG_DONTWAIT) != 0;'
mutant no_wake_after_send    sock_dgram.c 'ax_wake(&s->pair->rchan[1 - s->side]);            /* after unlock (design 4.4) */' ';'
mutant no_wake_after_recv    sock_dgram.c 'ax_wake(&s->pair->wchan[1 - s->side]);            /* after unlock (design 4.4) */' ';'
mutant send_wait_ignores_close sock_dgram.c 'return AXN_LOAD(s->tx_closed) ||
           (AXN_LOAD(s->tx_space) > 0' 'return (AXN_LOAD(s->tx_space) > 0'
mutant leak_queue_on_release sock_dgram.c '        q->head = m->next;
        ax_free(m);
    }
    ax_free(q);' '        q->head = m->next;
    }
    ax_free(q);'
mutant leak_queue_struct      sock_dgram.c '    ax_free(q);
    s->type_priv = NULL;' '    s->type_priv = NULL;'
mutant leak_node_on_eagain   sock_dgram.c '        if (nb) {
            ax_free(m);
            return -AX_EAGAIN;' '        if (nb) {
            return -AX_EAGAIN;'
mutant leak_node_on_refused  sock_dgram.c '        if (rc) {
            ax_free(m);
            return rc;' '        if (rc) {
            return rc;'
mutant send_enomem_wrong     sock_dgram.c 'if (!m) return -AX_ENOMEM;' 'if (!m) return -AX_EAGAIN;'
mutant dgram_ops_dropped     sockfs.c 'if (type == AX_SOCK_DGRAM && ax_sock_dgram_ops.init) return &ax_sock_dgram_ops;' 'if (type == AX_SOCK_DGRAM) return NULL;'
mutant recv_flags_missing    sock_dgram.c '.recv = dgram_recv, .recv_flags = dgram_recv_flags,' '.recv = dgram_recv, .recv_flags = NULL,'
echo "mutants: $n, not killed: $bad"
[ $bad -eq 0 ]
