#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Mutation check for slice S1 (HOST-MODEL). Each mutant breaks ONE rule in a private copy of kernel/net; the S1 test must then
# FAIL BY A CHECK (exit 1 and an "AXV-TEST FAIL" line); a timeout, sanitizer death or build error is reported as BAD and counts as a failure
# of the mutation run. The pattern must match exactly once. The real tree is never modified. Needs the unmutated test to pass first.
# Env: S1_STUB (optional dir of stopgap headers/harness, until S0 is on main), NETHOST (harness source), CC.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
mkdir -p "$HOME/.cache/axiovarn"
W=$(mktemp -d "$HOME/.cache/axiovarn/s1mut.XXXXXX")
trap 'rm -rf "${W:?}"' EXIT
run() { # run SRC -> sets OUTTXT, RC
  OUTTXT=$("$HERE/s1_build.sh" --src "$1" ${S1_STUB:+--stub "$S1_STUB"} 2>&1); RC=$?; }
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
mutant eof_before_data        sock_stream.c 'if (s->rcount) {
            size_t k = n < s->rcount' 'if (s->rcount && !s->rx_eof) {
            size_t k = n < s->rcount'
mutant no_epipe               sock_stream.c '            return -AX_EPIPE;
' '            return 0;
'
mutant no_econnreset          sockfs.c 'if (s->type == AX_SOCK_STREAM && s->rcount) AXN_STORE(q->err, AX_ECONNRESET);' ';'
mutant reset_when_clean       sockfs.c 'if (s->type == AX_SOCK_STREAM && s->rcount) AXN_STORE' 'if (s->type == AX_SOCK_STREAM) AXN_STORE'
mutant no_wake_after_send     sock_stream.c 'ax_wake(&s->pair->rchan[1 - s->side]);   /* after unlock (design 4.4) */' ';'
mutant send_partial_lost      sock_stream.c 'if (nb) return done ? (int64_t)done : -AX_EAGAIN;' 'if (nb) return -AX_EAGAIN;'
mutant peek_consumes          sock_stream.c 'if (!peek) {' '(void)peek; if (1) {'
mutant no_sigpipe             sock_stream.c 'if (!(msg_flags & AX_MSG_NOSIGNAL)) ax_net_raise_sigpipe();' ';'
mutant nosignal_ignored       sock_stream.c 'if (!(msg_flags & AX_MSG_NOSIGNAL)) ax_net_raise_sigpipe();' 'ax_net_raise_sigpipe();'
mutant leak_pair              sockfs.c '== 0) ax_free(p);' '== 0) { }'
mutant cloexec_one_end        sockfs.c 'ax_fd_set_cloexec(t, fd1, 1);' ';'
mutant nonblock_not_stored    sockfs.c 's->nonblock = nb;' '(void)nb; s->nonblock = 0;'
mutant setflags_ignored       sockfs.c 's->nonblock = (flags & AX_O_NONBLOCK) != 0;' '(void)flags;'
mutant no_rollback_close      sockfs.c 'ax_fd_close(t, fd0);
        return fd1;' 'return fd1;'
mutant eof_not_sticky         sock_stream.c '} else if (s->rx_eof) {
            ret = 0;' '} else if (s->rx_eof) {
            ret = -AX_EAGAIN;'
mutant no_wake_after_drain     sock_stream.c 'if (wake) ax_wake(&s->pair->wchan[1 - s->side]);' '(void)wake;'
mutant sendspace_not_returned sock_stream.c 'AXN_STORE(s->peer->tx_space, s->peer->tx_space + (uint32_t)k);' '(void)k;'
mutant dgram_accepted         sockfs.c 'if (type == AX_SOCK_DGRAM && ax_sock_dgram_ops.init) return &ax_sock_dgram_ops;' 'if (type == AX_SOCK_DGRAM) return &ax_sock_stream_ops;'
mutant bad_domain_accepted    sockfs.c 'if (domain != AX_AF_UNIX) return -AX_EAFNOSUPPORT;' '(void)domain;'
mutant protocol_ignored       sockfs.c 'if (protocol != 0) return -AX_EPROTONOSUPPORT;' '(void)protocol;'
echo "mutants: $n, not killed: $bad"
[ $bad -eq 0 ]
