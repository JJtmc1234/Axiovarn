#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host check (HOST-TOOL) of docs/SOCKET-ABI-PROPOSAL.md: extracts the proposed syscall list and the proposed header block,
# compares every value, struct size/offset and the AX_CMSG_* arithmetic with the host (glibc + kernel uapi) headers.
# Proves values and layouts equal Linux x86-64. Proves nothing about kernel behaviour.
# --negative: applies mutations to a copy of the extracted text, one at a time, and requires each to be rejected.
set -u
. "$(dirname "${BASH_SOURCE[0]}")/../framework/common.sh"
DOC=$ROOT/docs/SOCKET-ABI-PROPOSAL.md
SYSH=$ROOT/kernel/include/ax/syscall.h
mkdir -p "$AXT_CACHE" || exit 70
W=$(mktemp -d -p "$AXT_CACHE" chksock.XXXXXX) || exit 70
case $W in "$AXT_CACHE"/*) trap 'rm -rf "$W"' EXIT ;; *) echo "refusing: $W is not a private mktemp dir under $AXT_CACHE" >&2; exit 70 ;; esac

# $1 = fence tag, $2 = output file
extract() { awk -v tag="$1" '$0=="```c " tag {on=1; next} on && $0=="```" {exit} on {print}' "$DOC" >"$2"; [ -s "$2" ] || { echo "FAIL: no \`\`\`c $1 block in $DOC"; return 1; }; }

ERRNOS="ENOTSOCK EMSGSIZE EPROTONOSUPPORT EAFNOSUPPORT ENOTCONN EPIPE EDESTADDRREQ EPROTOTYPE ENOPROTOOPT EOPNOTSUPP EADDRINUSE ENOBUFS EISCONN ECONNREFUSED EINPROGRESS"

# $1 = dir holding sys.h (syscall block) and abi.h (header block). Prints failures, returns number of failing parts.
run() {
  local D=$1 bad=0 n nr
  # 1. syscall numbers: host SYS_ value, and absent from main's table (positive control: X(read, 0) must be found)
  grep -q 'X(read, 0)' "$SYSH" || { echo "FAIL: cannot parse $SYSH (X(read, 0) not found)"; return 1; }
  local c=$D/sys.c
  { echo '#define _GNU_SOURCE'; echo '#include <sys/syscall.h>'
    sed -n 's/^[[:space:]]*X(\([a-z0-9_]*\), \([0-9]*\)).*/\1 \2/p' "$D/sys.h" | while read -r n nr; do
      echo "_Static_assert(SYS_$n == $nr, \"SYS_$n != $nr\");"
      if grep -Eq "X\\($n, [0-9]+\\)" "$SYSH"; then echo "#error \"$n already in main's syscall table\""; fi
      if grep -Eq "X\\([a-z0-9_]+, $nr\\)" "$SYSH"; then echo "#error \"number $nr already in main's syscall table\""; fi
    done; } >"$c"
  [ "$(grep -c '^_Static_assert' "$c")" = 16 ] || { echo "FAIL: expected 16 syscall entries in the proposal, parsed $(grep -c '^_Static_assert' "$c")"; return 1; }
  $AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only "$c" 2>&1 | grep -m5 'error' && bad=$((bad+1))
  # 2. errnos: host value, and main either lacks the name or has the same value
  c=$D/errno.c
  # include ours, then main's header: a redefinition of the same name with another value is an error, then host values are asserted
  { echo '#include <errno.h>'; echo "#include \"$D/errno.h\""; echo "#include \"$SYSH\""
    sed -n 's/^#define AX_\(E[A-Z0-9]*\)[[:space:]]\{1,\}[0-9].*/\1/p' "$D/errno.h" | while read -r n; do echo "_Static_assert(AX_$n == $n, \"AX_$n != $n\");"; done; } >"$c"
  [ "$(grep -c '^_Static_assert' "$c")" = 16 ] || { echo "FAIL: expected 16 errnos in the proposal, parsed $(grep -c '^_Static_assert' "$c")"; bad=$((bad+1)); }
  $AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only "$c" 2>&1 | grep -m5 'error\|redefined' && bad=$((bad+1))
  # 3. constants, structs, macros
  c=$D/abi.c
  { echo '#define _GNU_SOURCE'
    for h in sys/socket.h sys/un.h sys/types.h unistd.h; do echo "#include <$h>"; done
    echo "#include <ax/abi_types.h>"
    echo "#include \"$D/abi.h\""
    echo '#define AXC(a,b) _Static_assert((long long)(a)==(long long)(b), #a " != " #b);'
    # every numeric #define AX_NAME is compared with host NAME, unguarded: a missing host name is a build error
    sed -n 's/^#define AX_\([A-Z0-9_]*\)[[:space:]]\{1,\}[0-9A-Za-z(].*/\1/p' "$D/abi.h" | grep -v '^\(SOCK_TYPE_MASK\|UNIX_PATH_MAX\|SOCKET_SYSCALLS\)$' |
      sort -u | while read -r n; do echo "AXC(AX_$n, $n)"; done
    cat <<'EOT'
AXC(AX_UNIX_PATH_MAX, sizeof(((struct sockaddr_un *)0)->sun_path))
AXC(sizeof(struct ax_sockaddr), sizeof(struct sockaddr))
AXC(sizeof(struct ax_sockaddr_un), sizeof(struct sockaddr_un))
AXC(__builtin_offsetof(struct ax_sockaddr_un, sun_path), __builtin_offsetof(struct sockaddr_un, sun_path))
AXC(sizeof(struct ax_msghdr), sizeof(struct msghdr))
AXC(__builtin_offsetof(struct ax_msghdr, msg_name), __builtin_offsetof(struct msghdr, msg_name))
AXC(__builtin_offsetof(struct ax_msghdr, msg_namelen), __builtin_offsetof(struct msghdr, msg_namelen))
AXC(__builtin_offsetof(struct ax_msghdr, msg_iov), __builtin_offsetof(struct msghdr, msg_iov))
AXC(__builtin_offsetof(struct ax_msghdr, msg_iovlen), __builtin_offsetof(struct msghdr, msg_iovlen))
AXC(__builtin_offsetof(struct ax_msghdr, msg_control), __builtin_offsetof(struct msghdr, msg_control))
AXC(__builtin_offsetof(struct ax_msghdr, msg_controllen), __builtin_offsetof(struct msghdr, msg_controllen))
AXC(__builtin_offsetof(struct ax_msghdr, msg_flags), __builtin_offsetof(struct msghdr, msg_flags))
AXC(sizeof(struct ax_cmsghdr), sizeof(struct cmsghdr))
AXC(__builtin_offsetof(struct ax_cmsghdr, cmsg_len), __builtin_offsetof(struct cmsghdr, cmsg_len))
AXC(__builtin_offsetof(struct ax_cmsghdr, cmsg_level), __builtin_offsetof(struct cmsghdr, cmsg_level))
AXC(__builtin_offsetof(struct ax_cmsghdr, cmsg_type), __builtin_offsetof(struct cmsghdr, cmsg_type))
AXC(sizeof(struct ax_ucred), sizeof(struct ucred))
AXC(__builtin_offsetof(struct ax_ucred, pid), __builtin_offsetof(struct ucred, pid))
AXC(__builtin_offsetof(struct ax_ucred, uid), __builtin_offsetof(struct ucred, uid))
AXC(__builtin_offsetof(struct ax_ucred, gid), __builtin_offsetof(struct ucred, gid))
AXC(sizeof(struct ax_linger), sizeof(struct linger))
AXC(__builtin_offsetof(struct ax_linger, l_linger), __builtin_offsetof(struct linger, l_linger))
AXC(sizeof(struct ax_iovec), sizeof(struct iovec))
AXC(sizeof(ax_socklen_t), sizeof(socklen_t))
AXC(sizeof(ax_sa_family_t), sizeof(sa_family_t))
EOT
  } >"$c"
  $AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -I "$ROOT/kernel/include" "$c" 2>&1 | grep -m5 'error' && bad=$((bad+1))
  # SOCK_TYPE_MASK is kernel-internal (not in any host header): only checked for consistency, NOT against the host.
  c=$D/mask.c
  { echo '#define _GNU_SOURCE'; echo '#include <sys/socket.h>'; echo "#include <ax/abi_types.h>"; echo "#include \"$D/abi.h\""
    cat <<'EOT'
_Static_assert((AX_SOCK_STREAM & AX_SOCK_TYPE_MASK) == AX_SOCK_STREAM && (AX_SOCK_DGRAM & AX_SOCK_TYPE_MASK) == AX_SOCK_DGRAM &&
               (AX_SOCK_SEQPACKET & AX_SOCK_TYPE_MASK) == AX_SOCK_SEQPACKET && SOCK_PACKET <= AX_SOCK_TYPE_MASK, "type values fit the mask");
_Static_assert(((AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC) & AX_SOCK_TYPE_MASK) == 0, "flags do not overlap the mask");
_Static_assert(AX_SOCK_TYPE_MASK == 0xf, "mask is 0xf");
EOT
  } >"$c"
  $AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -I "$ROOT/kernel/include" "$c" 2>&1 | grep -m5 'error' && bad=$((bad+1))
  # 3b. clone flags against the kernel uapi header. Two modes per name, decided by main's abi_types.h:
  #  - main already defines AX_<name> (the proposal was absorbed): main's value must equal BOTH the host kernel-uapi value and the
  #    proposal's value (the literal in clone.h), so main drifting from either is caught;
  #  - main does not define it yet: the proposal's value is defined here and checked against the host value.
  # A name defined in main with a different value than the proposal, or a proposal value that differs from the host, fails.
  c=$D/clone.c
  { echo '#include <linux/sched.h>'; echo "#include <ax/abi_types.h>"
    sed -n 's/^#define AX_\([A-Z0-9_]*\)[[:space:]]\{1,\}\(0x[0-9A-Fa-f]*\|[0-9][0-9]*\).*/\1 \2/p' "$D/clone.h" | sort -u | while read -r n v; do
      if grep -Eq "^#define[[:space:]]+AX_$n[[:space:]]" "$ROOT/kernel/include/ax/abi_types.h"; then
        echo "#ifndef AX_$n"; echo "#error \"AX_$n is defined in main abi_types.h by the textual check but not visible to the compiler\""; echo "#endif"
        echo "_Static_assert((long long)AX_$n == (long long)$v, \"main AX_$n != proposal $v\");"
      else
        echo "#ifdef AX_$n"; echo "#error \"AX_$n is defined in main in a form the textual check does not see\""; echo "#endif"
        echo "#define AX_$n $v"
      fi
      echo "_Static_assert((long long)AX_$n == (long long)$n, \"AX_$n != $n\");"
    done
    echo '_Static_assert(AX_CLONE_SYSVSEM == 0x40000 && AX_CLONE_DETACHED == 0x400000, "expected clone values");'
  } >"$c"
  $AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -I "$ROOT/kernel/include" "$c" 2>&1 | grep -m5 'error' && bad=$((bad+1))
  # 4. CMSG arithmetic, run on the host: AX_CMSG_* against glibc CMSG_*
  c=$D/cmsg.c
  { echo '#define _GNU_SOURCE'; echo '#include <sys/socket.h>'; echo '#include <stdio.h>'; echo '#include <string.h>'; echo '#include <sys/prctl.h>'
    echo "#include <ax/abi_types.h>"; echo "#include \"$D/abi.h\""
    cat <<'EOT'
int main(void)
{
    int fails = 0;
    prctl(PR_SET_DUMPABLE, 0);   /* no core dump (and no systemd-coredump popup) even if this test program ever crashes */
    for (unsigned long l = 0; l <= 64; l++) {
        if (AX_CMSG_ALIGN(l) != CMSG_ALIGN(l) || AX_CMSG_SPACE(l) != CMSG_SPACE(l) || AX_CMSG_LEN(l) != CMSG_LEN(l)) {
            printf("len %lu: align %lu/%lu space %lu/%lu len %lu/%lu\n", l, (unsigned long)AX_CMSG_ALIGN(l), (unsigned long)CMSG_ALIGN(l),
                   (unsigned long)AX_CMSG_SPACE(l), (unsigned long)CMSG_SPACE(l), (unsigned long)AX_CMSG_LEN(l), (unsigned long)CMSG_LEN(l));
            fails++;
        }
    }
    /* buffer with two messages (4 and 12 data bytes) plus slack, then walk it with both implementations */
    _Alignas(8) unsigned char buf[256];
    for (unsigned long total = 0; total <= sizeof buf; total += 4) {
        memset(buf, 0, sizeof buf);
        struct cmsghdr *g = (struct cmsghdr *)buf;
        if (total >= CMSG_SPACE(4)) { g->cmsg_len = CMSG_LEN(4); g->cmsg_level = SOL_SOCKET; g->cmsg_type = SCM_RIGHTS; }
        struct cmsghdr *g2 = (struct cmsghdr *)(buf + CMSG_SPACE(4));
        if (total >= CMSG_SPACE(4) + CMSG_SPACE(12)) { g2->cmsg_len = CMSG_LEN(12); g2->cmsg_level = SOL_SOCKET; g2->cmsg_type = SCM_CREDENTIALS; }
        struct msghdr gm; memset(&gm, 0, sizeof gm); gm.msg_control = buf; gm.msg_controllen = total;
        struct ax_msghdr am; memset(&am, 0, sizeof am); am.msg_control = buf; am.msg_controllen = total;
        struct cmsghdr *a = CMSG_FIRSTHDR(&gm);
        struct ax_cmsghdr *b = AX_CMSG_FIRSTHDR(&am);
        for (int i = 0; i < 4; i++) {
            if ((void *)a != (void *)b) { printf("total %lu step %d: ptr %p vs %p\n", total, i, (void *)a, (void *)b); fails++; break; }
            if (!a) break;
            if ((void *)CMSG_DATA(a) != (void *)AX_CMSG_DATA(b)) { printf("total %lu step %d: data ptr differs\n", total, i); fails++; }
            a = CMSG_NXTHDR(&gm, a);
            b = AX_CMSG_NXTHDR(&am, b);
        }
    }
    if (fails) { printf("cmsg: %d mismatches\n", fails); return 1; }
    return 0;
}
EOT
  } >"$c"
  if $AXT_CC -std=gnu11 -Wall -Wextra -Werror -O1 -I "$ROOT/kernel/include" "$c" -o "$D/cmsg" 2>&1 | grep -m5 'error'; then bad=$((bad+1))
  elif ! "$D/cmsg"; then bad=$((bad+1)); fi
  return $bad
}

mkdir -p "$W/ok" || exit 70
extract ax-socket-syscalls "$W/ok/sys.h" && extract ax-socket-abi "$W/ok/abi.h" && extract ax-clone-abi "$W/ok/clone.h" && extract ax-socket-errno "$W/ok/errno.h" || exit 1
if [ "${1:-}" = --negative ]; then
  # each line: file|sed expression. Every mutation must change the text and must be rejected.
  muts='abi.h|s/define AX_AF_UNIX 1$/define AX_AF_UNIX 2/
abi.h|s/define AX_SOCK_SEQPACKET 5/define AX_SOCK_SEQPACKET 6/
abi.h|s/define AX_SO_PEERCRED 17/define AX_SO_PEERCRED 18/
abi.h|s/define AX_MSG_PEEK 0x2/define AX_MSG_PEEK 0x3/
abi.h|s/define AX_MSG_NOSIGNAL 0x4000/define AX_MSG_NOSIGNAL 0x8000/
abi.h|s/define AX_UNIX_PATH_MAX 108/define AX_UNIX_PATH_MAX 107/
abi.h|s/int32_t msg_flags;/int64_t msg_flags;/
sys.h|s/X(accept4, 288)/X(accept4, 289)/
errno.h|s/AX_ETOOMANYREFS 109/AX_ETOOMANYREFS 110/
abi.h|s/int32_t msg_namelen;/uint32_t msg_namelen;/
clone.h|s/AX_CLONE_SYSVSEM 0x00040000/AX_CLONE_SYSVSEM 0x00080000/
clone.h|s/AX_CLONE_DETACHED 0x00400000/AX_CLONE_DETACHED 0x00800000/'
  run "$W/ok" >/dev/null 2>&1 || { echo "FAIL --negative: unmutated baseline does not pass, mutations prove nothing"; run "$W/ok"; exit 1; }
  n=0; fail=0
  while IFS='|' read -r f e; do
    n=$((n+1)); d=$W/neg$n; mkdir -p "$d"; cp "$W/ok/sys.h" "$W/ok/abi.h" "$W/ok/clone.h" "$W/ok/errno.h" "$d/"
    sed -i "$e" "$d/$f"
    if cmp -s "$W/ok/$f" "$d/$f"; then echo "FAIL --negative: mutation $n did not change $f"; fail=1; continue; fi
    if run "$d" >/dev/null 2>&1; then echo "FAIL --negative: mutation $n NOT detected ($e)"; fail=1; fi
  done <<<"$muts"
  [ $fail = 0 ] || exit 1
  echo "PASS check-socket-abi --negative: $n mutations rejected [HOST-TOOL]"; exit 0
fi
out=$(run "$W/ok" 2>&1); rc=$?
if [ $rc -eq 0 ]; then echo "PASS check-socket-abi: proposal matches host headers [HOST-TOOL]"; else echo "$out"; echo "FAIL check-socket-abi ($rc parts failed)"; exit 1; fi
