#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Mutation check for slice S3 (HOST-MODEL), T033, owner L10-W04. Each mutant breaks ONE rule in a private copy of kernel/net (a
# mutant may need several edits, one per layer that enforces the rule; each edit must match exactly once). The S3 test must then FAIL
# BY A CHECK (exit 1 and an "AXV-TEST FAIL" line); a timeout, sanitizer death or build error is BAD. The real tree is never modified.
# Needs the unmutated test to pass first. Scratch: a private mktemp dir under $AX_TMP or ~/.cache/axiovarn.
# Usage: mutations_s3.sh [N]   (only mutant N). Env: CC.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
W=$(mktemp -d "$PARENT/s3mut.XXXXXX") || exit 2
case $W in "$PARENT"/s3mut.*) ;; *) echo "refusing: scratch dir $W is not under $PARENT"; exit 2;; esac
trap 'rm -rf "${W:?}"' EXIT
ulimit -c 0
only=${1:-}
run() { OUTTXT=$(AX_EXTRA_CFLAGS="${2:-}" AX_TMP="$PARENT" "$HERE/s3_build.sh" --src "$1" 2>&1); RC=$?; }
# new_tree: a fresh private copy under $W (nothing is removed here; the one trap removes $W). Sets TREE.
new_tree() { TREE=$(mktemp -d -p "$W" t.XXXXXX) || exit 2; mkdir -p "$TREE/kernel"; cp -r "$REPO/kernel/net" "$TREE/kernel/net"; ln -s "$REPO/kernel/fs" "$TREE/kernel/fs"; ln -s "$REPO/kernel/include" "$TREE/kernel/include"; }
new_tree
run "$TREE"
if [ $RC -ne 0 ]; then echo "baseline does not pass (rc=$RC); refusing to mutate"; echo "$OUTTXT" | tail -5; exit 1; fi
echo "baseline passes: $(echo "$OUTTXT" | grep -c '^AXV-TEST PASS') checks"
bad=0; n=0
# mutant NAME FILE OLD NEW [FILE OLD NEW]...   (OLD must occur exactly once in FILE)
mutant() {
  local name=$1; shift
  n=$((n+1))
  [ -n "$only" ] && [ "$only" != "$n" ] && return
  new_tree
  while [ $# -ge 3 ]; do
    python3 - "$TREE/kernel/net/$1" "$2" "$3" <<'PY' || { echo "BAD   $n $name: pattern did not match exactly once in $1"; bad=$((bad+1)); return; }
import sys
p,old,new=sys.argv[1:4]
s=open(p).read()
if s.count(old)!=1: sys.exit(1)
open(p,'w').write(s.replace(old,new))
PY
    shift 3
  done
  run "$TREE" "-Wno-error"
  if [ $RC -eq 1 ] && echo "$OUTTXT" | grep -q '^AXV-TEST FAIL'; then
    echo "KILLED $n $name ($(echo "$OUTTXT" | grep -c '^AXV-TEST FAIL') checks failed)"
  else echo "BAD   $n $name (rc=$RC, not killed by a check)"; echo "$OUTTXT" | tail -12; bad=$((bad+1)); fi
}
M=sock_msg.c; H=sock_msg.h; R=sock_sendrecv.c
# --- bounds ---
mutant iovlen_cap_1025           $H 'AX_NET_IOV_MAX     1024' 'AX_NET_IOV_MAX     1025'
mutant iov_len_over_ssize_max    $M 'e.iov_len > (uint64_t)AX_NET_SSIZE_MAX || total >' 'total >'
mutant iov_sum_unchecked         $M ' || total > (uint64_t)AX_NET_SSIZE_MAX - e.iov_len' ''
mutant namelen_negative_ok       $M 'k->msg_namelen < 0 || ' ''
mutant namelen_cap_127           $H 'AX_NET_NAME_MAX    128' 'AX_NET_NAME_MAX    127'
mutant namelen_cap_129           $H 'AX_NET_NAME_MAX    128' 'AX_NET_NAME_MAX    129'
mutant controllen_cap_removed    $M 'if (k->msg_controllen > AX_NET_CMSG_MAX)
		return -AX_ENOBUFS;
' '' $M 'if (len > AX_NET_CMSG_MAX)
		return -AX_ENOBUFS;
' ''
# --- range predicate before every copy ---
mutant range_msghdr_skipped      $M 'if (!ax_user_range_valid(umsg, sizeof *kmsg))
		return -AX_EFAULT;
' ''
mutant range_iov_array_skipped   $M 'if (!ax_user_range_valid(uiov, iovlen * sizeof(struct ax_iovec)))
		return -AX_EFAULT;
' ''
mutant range_iov_base_skipped    $M 'if (!ax_user_range_valid(base, k))
				rc = -AX_EFAULT;
			else if (dir == 0)' 'if (dir == 0)'
mutant range_name_skipped        $M 'if (!ax_user_range_valid(uname, (uint64_t)namelen))
		return -AX_EFAULT;
' ''
mutant range_control_skipped     $M 'if (!ax_user_range_valid((uint64_t)(uintptr_t)k->msg_control, k->msg_controllen))
			return -AX_EFAULT;
' '' $M '!uctl || !ax_user_range_valid(uctl, len)' '!uctl'
# --- name ---
mutant stream_name_not_eisconn   $M 'if (sock_type == AX_SOCK_STREAM)
		return -AX_EISCONN;
' ''
mutant dgram_path_not_enoent     $M 'return -AX_ENOENT;' 'return -AX_EINVAL;'
mutant dgram_family_unchecked    $M 'if (family != AX_AF_UNIX || nm->len == sizeof family)' 'if (nm->len == sizeof family)'
mutant sendto_addrlen_unchecked  $R 'if (addrlen < 0 || addrlen > AX_NET_NAME_MAX)' 'if (0)'
# --- cmsg walk ---
mutant cmsg_len_past_buffer      $M 'if (h.cmsg_len < sizeof h || h.cmsg_len > len - off)' 'if (h.cmsg_len < sizeof h)'
mutant cmsg_level_unchecked      $M 'if (h.cmsg_level != AX_SOL_SOCKET || h.cmsg_type != AX_SCM_RIGHTS)' 'if (h.cmsg_type != AX_SCM_RIGHTS)'
mutant cmsg_type_unchecked       $M 'if (h.cmsg_level != AX_SOL_SOCKET || h.cmsg_type != AX_SCM_RIGHTS)' 'if (h.cmsg_level != AX_SOL_SOCKET)'
mutant cmsg_payload_mult4        $M 'if (dlen % 4)' 'if (0)'
mutant cmsg_fd_cap_254           $M 'if (total > AX_SCM_MAX_FD)' 'if (total > AX_SCM_MAX_FD + 1)'
mutant cmsg_align_4              ax_net_compat.h '(((uint64_t)(len) + sizeof(uint64_t) - 1) & ~(sizeof(uint64_t) - 1))' '(((uint64_t)(len) + sizeof(uint32_t) - 1) & ~(sizeof(uint32_t) - 1))'
mutant build_no_ctrunc_no_room   $M '		*flags |= AX_MSG_CTRUNC;
		return;' '		return;'
mutant build_padding_not_zeroed  $M 'mzero(kbuf + *used + cl, span - cl);' ';'
# --- flags ---
mutant send_oob_accepted         $M 'if (flags & AX_MSG_OOB)' 'if (0)'
mutant recv_waitall_accepted     $M 'if (flags & (AX_MSG_OOB | AX_MSG_WAITALL | AX_MSG_TRUNC))' 'if (flags & (AX_MSG_OOB | AX_MSG_TRUNC))'
mutant bit31_accepted            $H '0x80000000u' '0x40000000u'
mutant nosignal_dropped          $H '(AX_MSG_DONTWAIT | AX_MSG_NOSIGNAL)' '(AX_MSG_DONTWAIT)'
mutant peek_dropped              $R 'flags &= AX_MSG_DONTWAIT | AX_MSG_PEEK;' 'flags &= AX_MSG_DONTWAIT;'
mutant user_msg_flags_used       $R 'ret = do_send(s, &iov, &nm, nfds, flags);' 'ret = do_send(s, &iov, &nm, nfds, flags | (unsigned)km.msg_flags);'
# --- single read, write back ---
mutant sendmsg_msghdr_read_twice $R 'if ((rc = ax_net_msg_copy_in(umsg, &km)) < 0)             /* the ONE read of the user msghdr; user msg_flags is never used */' 'if ((rc = ax_net_msg_copy_in(umsg, &km)) < 0 || (rc = ax_net_msg_copy_in(umsg, &km)) < 0)'
mutant recvmsg_msghdr_read_twice $R 'ret = do_recv(s, &iov, flags, &oflags);
	ax_net_iov_free(&iov);' '(void)ax_net_msg_copy_in(umsg, &km);
	ret = do_recv(s, &iov, flags, &oflags);
	ax_net_iov_free(&iov);'
mutant writeback_wrong_offset    $R 'ax_copy_to_user(umsg + __builtin_offsetof(struct ax_msghdr, msg_controllen), &zero64, 8)' 'ax_copy_to_user(umsg + __builtin_offsetof(struct ax_msghdr, msg_control), &zero64, 8)'
mutant writeback_flags_lost      $R 'fl = (int32_t)oflags;' 'fl = 0;'
mutant recv_flags_op_unused      $R 'r = s->tops->recv_flags(s, kbuf, bn, flags, oflags);' 'r = s->tops->recv(s, kbuf, bn, flags);'
# --- data path ---
mutant io_max_not_applied        $R 'uint64_t limit = iov->total < AX_NET_IO_MAX ? iov->total : AX_NET_IO_MAX;' 'uint64_t limit = iov->total;'
mutant fault_partial_lost        $R 'ret = done ? (int64_t)done : got;' 'ret = got;'
mutant dgram_partial_gather_sent $R 'if (got < 0 || (uint64_t)got != iov->total)' 'if (got < 0)'
mutant dgram_emsgsize_late       $R 'if (iov->total > AX_NET_DGRAM_MAX_BYTES)
		return -AX_EMSGSIZE;                    /* checked before anything is allocated or copied */' ''
mutant recv_bounce_1000          $R 'size_t bn = iov->total < AX_NET_DGRAM_MAX_BYTES ? (size_t)iov->total : AX_NET_DGRAM_MAX_BYTES;' 'size_t bn = iov->total < 1000 ? (size_t)iov->total : 1000;'
mutant recvfrom_writes_addrlen_always $R 'if (uaddr && (!ax_user_range_valid(uaddrlen, 4)' 'if ((!ax_user_range_valid(uaddrlen, 4)'
mutant recvfrom_negative_len_ok  $R 'if (alen < 0)
			return -AX_EINVAL;' ''
# --- leaks ---
mutant leak_iov_on_fault         $M 'if (rc < 0) {
			ax_net_iov_free(o);
			return rc;' 'if (rc < 0) {
			return rc;'
mutant leak_iov_heap             $M 'if (o->heap)
		ax_free(o->v);' ';'
mutant leak_control_buffer       $R 'if (ctl)
		ax_free(ctl);' ';'
mutant leak_send_bounce          $R 'out:
	ax_free(kbuf);
	return ret;' 'out:
	return ret;'
mutant leak_recv_bounce          $R 'ax_free(kbuf);
	return r;' 'return r;'
echo "mutants: $n, not killed: $bad"
[ $bad -eq 0 ]
