#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host check (HOST-TOOL): compares <ax/abi_types.h> names and layouts with the host headers; axt_linux.h is only a shim now. Needs an abi_types.h with merge13 (ax_rlimit, ax_tms, ax_stack_t).
# Every "#define AX_NAME value" becomes _Static_assert(AX_NAME == NAME) (NAME from host headers);
# struct sizes/offsets and wait-status macros are checked in the fixed part below.
# --negative: mutates a copy of the header (CLOCK_BOOTTIME, POLLHUP, struct pollfd) and requires failure.
set -u
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
W=$(mktemp -d -p "$AXT_CACHE" chklinux.XXXXXX 2>/dev/null || { mkdir -p "$AXT_CACHE"; mktemp -d -p "$AXT_CACHE" chklinux.XXXXXX; }) || exit 70
case $W in "$AXT_CACHE"/*) trap 'rm -rf "$W"' EXIT ;; *) echo "refusing: $W is not a private mktemp dir under $AXT_CACHE" >&2; exit 70 ;; esac
run() { # $1 dir with axt_linux.h ; prints failures, returns count
  local H=$1/axt_linux.h c=$W/chk.c ABI=$ROOT/kernel/include/ax/abi_types.h
  [ -f "$1/ax/abi_types.h" ] && ABI=$1/ax/abi_types.h
  {
    echo '#define _GNU_SOURCE'
    for h in poll.h sys/select.h sys/resource.h sys/time.h time.h sys/random.h signal.h sys/wait.h sys/mman.h \
             fcntl.h dirent.h unistd.h sys/file.h sched.h sys/times.h linux/futex.h asm/prctl.h linux/sched.h; do echo "#include <$h>"; done
    echo "#include \"$H\""
    echo '#define AXC(a,b) _Static_assert((long long)(a)==(long long)(b), #a " != " #b);'
    # glibc names that differ or are unsigned long casts: SA_RESETHAND etc. compare as unsigned.
    # names from the stopgap header AND from the real <ax/abi_types.h> (if the host defines NAME too)
    { sed -n 's/^#define AX_\([A-Z0-9_]*\) .*/\1/p' "$H"; sed -n 's/^#define AX_\([A-Z0-9_]*\)[[:space:]]\{1,\}[-(0-9].*/\1/p' "$ABI"; } | sort -u | grep -v '^\(WIFEXITED\|WEXITSTATUS\|WIFSIGNALED\|WTERMSIG\|WIFSTOPPED\|WSTOPSIG\|WCOREDUMP\|SA_RESTORER\|NSIG\|SIG_DFL\|SIG_IGN\|SIG_ERR\|SIGRTMIN\|SIGRTMAX\|MINSIGSTKSZ\)$' |
      while read -r n; do printf '#if defined(%s) && defined(AX_%s)\nAXC((unsigned)AX_%s, (unsigned)%s)\n#endif\n' "$n" "$n" "$n" "$n"; done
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
_Static_assert(__builtin_offsetof(struct ax_rlimit,rlim_cur)==__builtin_offsetof(struct rlimit,rlim_cur) && __builtin_offsetof(struct ax_rlimit,rlim_max)==__builtin_offsetof(struct rlimit,rlim_max), "rlimit offsets");
_Static_assert(sizeof(struct ax_rlimit)==16 && sizeof(struct ax_tms)==32, "rlimit/tms fixed sizes");
_Static_assert(sizeof(struct ax_stack_t)==sizeof(stack_t) && __builtin_offsetof(struct ax_stack_t,ss_flags)==__builtin_offsetof(stack_t,ss_flags) && __builtin_offsetof(struct ax_stack_t,ss_size)==__builtin_offsetof(stack_t,ss_size), "stack_t layout");
_Static_assert(sizeof(struct ax_tms)==sizeof(struct tms), "tms size");
_Static_assert(__builtin_offsetof(struct ax_tms,tms_cstime)==__builtin_offsetof(struct tms,tms_cstime), "tms cstime");
#define WS(s) AXC(AX_WIFEXITED(s),WIFEXITED(s)) AXC(AX_WIFSIGNALED(s),WIFSIGNALED(s)) AXC(AX_WIFSTOPPED(s),WIFSTOPPED(s)) \
  AXC(AX_WEXITSTATUS(s),WEXITSTATUS(s)) AXC(AX_WTERMSIG(s),WTERMSIG(s)) AXC(AX_WSTOPSIG(s),WSTOPSIG(s)) AXC(AX_WCOREDUMP(s),WCOREDUMP(s))
WS(0) WS(0x100) WS(0x2a00) WS(9) WS(15) WS(0x8b) WS(0x137f) WS(0x1b7f)
EOT
  } >"$c"
  # SA_RESTORER is kernel-uapi only (not in glibc <signal.h>): check against asm/signal.h text.
  local sr ar; sr=$(sed -n 's/^#define SA_RESTORER[[:space:]]*\(0x[0-9a-fA-F]*\).*/\1/p' /usr/include/asm/signal.h | head -1)
  ar=$(sed -n 's/^#define AX_SA_RESTORER[[:space:]]\{1,\}\(0x[0-9a-fA-F]*\).*/\1/p' "$H" "$ABI" | head -1)
  if [ -z "$sr" ] || [ "$((sr))" != "$((ar))" ]; then echo "SA_RESTORER mismatch or missing in /usr/include/asm/signal.h"; return 1; fi
  # MINSIGSTKSZ is not a constant in glibc (sysconf): compare with the kernel uapi header text.
  local ms am; ms=$(sed -n 's/^#define MINSIGSTKSZ[[:space:]]\{1,\}\([0-9]\{1,\}\).*/\1/p' /usr/include/asm/signal.h | head -1)
  am=$(sed -n 's/^#define AX_MINSIGSTKSZ[[:space:]]\{1,\}\([0-9]\{1,\}\).*/\1/p' "$ABI" | head -1)
  if [ -n "$am" ] && [ "$am" != "$ms" ]; then echo "MINSIGSTKSZ mismatch: AX=$am host=$ms"; return 1; fi
  local out; out=$($AXT_CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -I "$1" -I "$ROOT/kernel/include" "$c" 2>&1)
  local rc=$?
  [ $rc -eq 0 ] || echo "$out" | grep -m5 'static assertion failed\|error:'
  return $rc
}
if [ "${1:-}" = --negative ]; then
  mkdir -p "$W/neg/ax"; cp "$FW_DIR/axt_linux.h" "$W/neg/"; cp "$ROOT"/kernel/include/ax/*.h "$W/neg/ax/"
  # mutate stopgap items (constant + struct size) and real abi_types.h items (constant + struct layout)
  sed -i 's/define AX_POLLHUP\([[:space:]]*\)0x10/define AX_POLLHUP\10x11/; s/define AX_CLOCK_BOOTTIME\([[:space:]]*\)7/define AX_CLOCK_BOOTTIME\18/; s/int16_t events;/int32_t events;/; s/define AX_FUTEX_WAKE\([[:space:]]*\)1/define AX_FUTEX_WAKE\12/; s/define AX_LOCK_NB\([[:space:]]*\)4/define AX_LOCK_NB\15/; s/uint64_t rlim_max;//' "$W/neg/ax/abi_types.h"
  cmp -s "$ROOT/kernel/include/ax/abi_types.h" "$W/neg/ax/abi_types.h" && { echo "FAIL --negative: abi_types mutation did not apply"; exit 1; }
  if run "$W/neg"; then echo "FAIL check-linux --negative: mutation NOT detected"; exit 1; fi
  echo "PASS check-linux --negative: mutated stopgap and abi_types.h rejected [HOST-TOOL]"; exit 0
fi
if run "$FW_DIR"; then echo "PASS check-linux: axt_linux.h matches host headers [HOST-TOOL]"; else echo "FAIL check-linux"; exit 1; fi
