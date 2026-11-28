#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host check for axt_linux.h (HOST-TOOL: compares with the host's glibc/uapi headers, no QEMU).
# Every "#define AX_NAME value" becomes _Static_assert(AX_NAME == NAME) (NAME from host headers);
# struct sizes/offsets and wait-status macros are checked in the fixed part below.
# --negative: mutates a copy of the header (CLOCK_BOOTTIME, POLLHUP, struct pollfd) and requires failure.
set -u
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
W=$(mktemp -d -p "$AXT_CACHE" chklinux.XXXXXX 2>/dev/null || { mkdir -p "$AXT_CACHE"; mktemp -d -p "$AXT_CACHE" chklinux.XXXXXX; }) || exit 70
trap 'rm -rf "$W"' EXIT
run() { # $1 dir with axt_linux.h ; prints failures, returns count
  local H=$1/axt_linux.h c=$W/chk.c
  {
    echo '#define _GNU_SOURCE'
    for h in poll.h sys/select.h sys/resource.h sys/time.h time.h sys/random.h signal.h sys/wait.h sys/mman.h \
             fcntl.h unistd.h sys/file.h sched.h sys/times.h linux/futex.h asm/prctl.h linux/sched.h; do echo "#include <$h>"; done
    echo "#include \"$H\""
    echo '#define AXC(a,b) _Static_assert((long long)(a)==(long long)(b), #a " != " #b);'
    # glibc names that differ or are unsigned long casts: SA_RESETHAND etc. compare as unsigned.
    sed -n 's/^#define AX_\([A-Z0-9_]*\) .*/\1/p' "$H" | grep -v '^\(WIFEXITED\|WEXITSTATUS\|WIFSIGNALED\|WTERMSIG\|WIFSTOPPED\|WSTOPSIG\|WCOREDUMP\|SA_RESTORER\)$' |
      while read -r n; do echo "AXC((unsigned)AX_$n, (unsigned)$n)"; done
    cat <<'EOT'
_Static_assert(sizeof(struct ax_pollfd)==sizeof(struct pollfd), "pollfd size");
_Static_assert(__builtin_offsetof(struct ax_pollfd,events)==__builtin_offsetof(struct pollfd,events), "pollfd events");
_Static_assert(__builtin_offsetof(struct ax_pollfd,revents)==__builtin_offsetof(struct pollfd,revents), "pollfd revents");
_Static_assert(sizeof(ax_fd_set)==sizeof(fd_set), "fd_set size");
_Static_assert(__builtin_offsetof(ax_fd_set,fds_bits)==0 && sizeof(((ax_fd_set*)0)->fds_bits)==sizeof(((fd_set*)0)->fds_bits), "fd_set fds_bits");
_Static_assert(sizeof(struct ax_rusage)==sizeof(struct rusage), "rusage size");
_Static_assert(__builtin_offsetof(struct ax_rusage,ru_maxrss)==__builtin_offsetof(struct rusage,ru_maxrss), "rusage maxrss");
_Static_assert(__builtin_offsetof(struct ax_rusage,ru_nivcsw)==__builtin_offsetof(struct rusage,ru_nivcsw), "rusage nivcsw");
_Static_assert(sizeof(struct ax_rlimit)==sizeof(struct rlimit), "rlimit size");
_Static_assert(sizeof(struct ax_tms)==sizeof(struct tms), "tms size");
_Static_assert(__builtin_offsetof(struct ax_tms,tms_cstime)==__builtin_offsetof(struct tms,tms_cstime), "tms cstime");
#define WS(s) AXC(AX_WIFEXITED(s),WIFEXITED(s)) AXC(AX_WIFSIGNALED(s),WIFSIGNALED(s)) AXC(AX_WIFSTOPPED(s),WIFSTOPPED(s)) \
  AXC(AX_WEXITSTATUS(s),WEXITSTATUS(s)) AXC(AX_WTERMSIG(s),WTERMSIG(s)) AXC(AX_WSTOPSIG(s),WSTOPSIG(s)) AXC(AX_WCOREDUMP(s),WCOREDUMP(s))
WS(0) WS(0x100) WS(0x2a00) WS(9) WS(15) WS(0x8b) WS(0x137f) WS(0x1b7f)
EOT
  } >"$c"
  # SA_RESTORER is kernel-uapi only (not in glibc <signal.h>): check against asm/signal.h text.
  local sr ar; sr=$(sed -n 's/^#define SA_RESTORER[[:space:]]*\(0x[0-9a-fA-F]*\).*/\1/p' /usr/include/asm/signal.h | head -1)
  ar=$(sed -n 's/^#define AX_SA_RESTORER \(0x[0-9a-fA-F]*\).*/\1/p' "$H")
  if [ -z "$sr" ] || [ "$((sr))" != "$((ar))" ]; then echo "SA_RESTORER mismatch or missing in /usr/include/asm/signal.h"; return 1; fi
  local out; out=$($AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -I "$ROOT/kernel/include" -I "$1" "$c" 2>&1)
  local rc=$?
  [ $rc -eq 0 ] || echo "$out" | grep -m5 'static assertion failed\|error:'
  return $rc
}
if [ "${1:-}" = --negative ]; then
  mkdir "$W/neg"; cp "$FW_DIR/axt_linux.h" "$W/neg/"
  sed -i 's/AX_CLOCK_BOOTTIME 7/AX_CLOCK_BOOTTIME 8/; s/AX_POLLHUP 0x10/AX_POLLHUP 0x11/; s/int16_t events; int16_t revents/int16_t revents; int16_t events/' "$W/neg/axt_linux.h"
  if run "$W/neg"; then echo "FAIL check-linux --negative: mutation NOT detected"; exit 1; fi
  echo "PASS check-linux --negative: mutated header rejected [HOST-TOOL]"; exit 0
fi
if run "$FW_DIR"; then echo "PASS check-linux: axt_linux.h matches host headers [HOST-TOOL]"; else echo "FAIL check-linux"; exit 1; fi
