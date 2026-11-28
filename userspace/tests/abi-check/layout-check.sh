#!/bin/sh
# SPDX-License-Identifier: MIT
# Layout check: ax/abi_types.h vs host Linux uapi headers. AXV-TEST output. Run from anywhere.
# Negative mode: layout-check.sh --negative mutates a copy of the header and expects failure.
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-gcc}; INC=kernel/include
check() { # $1 include dir; prints failures
  fail=0
  for f in layout-check layout-check-dirent; do
    if out=$($CC -std=gnu11 -Wall -Wextra -Werror -I"$1" -fsyntax-only userspace/tests/abi-check/$f.c 2>&1); then
      echo "AXV-TEST PASS abi_layout.$f"
    else
      echo "AXV-TEST FAIL abi_layout.$f # $(echo "$out" | grep -m1 'static assertion failed\|error:')"; fail=$((fail+1))
    fi
  done
  return $fail
}
if [ "$1" = "--negative" ]; then
  D=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$D"; T=$(mktemp -d "$D/neg.XXXXXX"); mkdir -p "$T/ax"; cp $INC/ax/*.h "$T/ax/"
  sed -i 's/int32_t si_code;/int16_t si_code;/; s/uint64_t st_ino;/uint32_t st_ino;/; s/#define AX_TCGETS     0x5401/#define AX_TCGETS     0x5499/; s/AX_O_NOFOLLOW  0400000/AX_O_NOFOLLOW  0400001/; s/AX_O_SYNC      04010000/AX_O_SYNC      04000000/; s/AX_TIOCSPGRP 0x5410/AX_TIOCSPGRP 0x5411/; s/AX_ICANON 02/AX_ICANON 03/; s/AX_SIGTSTP 20/AX_SIGTSTP 21/; s/AX_SA_RESTORER 0x4000000/AX_SA_RESTORER 0x4000001/; s/AX_VMIN 6/AX_VMIN 7/; s/AX_MS_RELATIME 2097152/AX_MS_RELATIME 2097153/; s/int64_t f_namelen;/int32_t f_namelen;/; s/AX_FAT_IOCTL_GET_ATTRIBUTES 0x80047210/AX_FAT_IOCTL_GET_ATTRIBUTES 0x40047210/; s/AX_FAT_ATTR_HIDDEN 0x02/AX_FAT_ATTR_HIDDEN 0x04/; s/AX_FS_IOC_SETFLAGS 0x40086602/AX_FS_IOC_SETFLAGS 0x40046602/; s/AX_POLLRDHUP 0x2000/AX_POLLRDHUP 0x4000/; s/AX_CLOCK_BOOTTIME 7/AX_CLOCK_BOOTTIME 8/; s/AX_GRND_INSECURE 0x0004/AX_GRND_INSECURE 0x0008/; s/AX_MAP_FIXED_NOREPLACE 0x100000/AX_MAP_FIXED_NOREPLACE 0x200000/; s/AX_RUSAGE_THREAD   1/AX_RUSAGE_THREAD   2/; s/int16_t revents;/int32_t revents;/; s/uint64_t fds_bits\[AX_FD_SETSIZE \/ 64\];/uint64_t fds_bits[AX_FD_SETSIZE \/ 32];/; s/int64_t ru_maxrss, /int32_t ru_maxrss, /; s/AX_MADV_DONTNEED 4/AX_MADV_DONTNEED 5/; s/AX_MREMAP_FIXED 2/AX_MREMAP_FIXED 8/; s/AX_MSYNC_SYNC 4/AX_MSYNC_SYNC 3/; s/AX_FIOCLEX  0x5451/AX_FIOCLEX  0x5452/; s/AX_TCGETS2 0x802C542A/AX_TCGETS2 0x802C542B/; s/uint32_t c_ospeed;/uint16_t c_ospeed;/; s/AX_AT_EMPTY_PATH 0x1000/AX_AT_EMPTY_PATH 0x2000/; s/AX_AT_REMOVEDIR 0x200/AX_AT_REMOVEDIR 0x0400/; s/AX_FUTEX_PRIVATE_FLAG 128/AX_FUTEX_PRIVATE_FLAG 64/; s/AX_ARCH_SET_FS 0x1002/AX_ARCH_SET_FS 0x1005/; s/AX_RLIMIT_NOFILE 7/AX_RLIMIT_NOFILE 8/; s/AX_SS_DISABLE 2/AX_SS_DISABLE 4/; s/AX_CLONE_THREAD 0x00010000/AX_CLONE_THREAD 0x00020000/; s/AX_TIMER_ABSTIME 1/AX_TIMER_ABSTIME 2/; s/AX_MINSIGSTKSZ 2048/AX_MINSIGSTKSZ 4096/; s/uint64_t ss_size;/uint32_t ss_size;/; s/int64_t tms_cstime;/int32_t tms_cstime;/; s/uint64_t rlim_max;/uint32_t rlim_max;/' "$T/ax/abi_types.h"; printf '#define AX_MS_SYNC 4\n' >> "$T/ax/abi_types.h"
  sed -i '/int64_t f_bfree;/{N;s/\(.*\)\n\(.*\)/\2\n\1/}' "$T/ax/abi_types.h"
  echo "AXV-TEST BEGIN abi_layout_negative"
  # Every mutation must be caught by its own assertion (not just "something failed").
  out=$($CC -std=gnu11 -I"$T" -fsyntax-only userspace/tests/abi-check/layout-check.c 2>&1)
  pass=0; fail=0
  for want in 'sizeof member struct ax_stat.st_ino' 'sizeof member struct ax_siginfo.si_code' 'AX_TCGETS' 'AX_O_NOFOLLOW' 'AX_O_SYNC' \
              'AX_TIOCSPGRP' 'AX_ICANON' 'AX_SIGTSTP' 'AX_SA_RESTORER' 'AX_VMIN' 'AX_MS_RELATIME' \
              'sizeof member struct ax_statfs.f_namelen' 'offsetof struct ax_statfs.f_bfree' 'offsetof struct ax_statfs.f_bavail' \
              'AX_FAT_IOCTL_GET_ATTRIBUTES' 'AX_FAT_ATTR_HIDDEN' 'AX_FS_IOC_SETFLAGS' \
              'AX_POLLRDHUP' 'AX_CLOCK_BOOTTIME' 'AX_GRND_INSECURE' 'AX_MAP_FIXED_NOREPLACE' 'AX_RUSAGE_THREAD' 'sizeof struct ax_pollfd' 'sizeof ax_fd_set' 'sizeof member struct ax_rusage.ru_maxrss' \
              'AX_MADV_DONTNEED' 'AX_MREMAP_FIXED' 'AX_MSYNC_SYNC' 'AX_FIOCLEX' 'AX_TCGETS2' 'sizeof member struct ax_termios2.c_ospeed' 'AX_AT_EMPTY_PATH' 'AX_AT_REMOVEDIR' 'AX_FUTEX_PRIVATE_FLAG' 'AX_ARCH_SET_FS' 'AX_RLIMIT_NOFILE' 'AX_SS_DISABLE' 'AX_CLONE_THREAD' 'AX_TIMER_ABSTIME' 'AX_MINSIGSTKSZ' 'sizeof member struct ax_stack_t.ss_size' 'sizeof member struct ax_tms.tms_cstime' 'sizeof member struct ax_rlimit.rlim_max' 'AX_MS_ASYNC/INVALIDATE/SYNC must not exist: msync flags are AX_MSYNC_*'; do
    if echo "$out" | grep -qF "static assertion failed: \"$want\""; then echo "AXV-TEST PASS abi_layout_negative.caught_$(echo "$want" | tr -c 'A-Za-z0-9\n' '_')"; pass=$((pass+1))
    else echo "AXV-TEST FAIL abi_layout_negative.caught_$(echo "$want" | tr -c 'A-Za-z0-9\n' '_')"; fail=$((fail+1)); fi
  done
  rm -rf "$T"
  echo "AXV-TEST END abi_layout_negative pass=$pass fail=$fail skip=0"
  [ "$fail" -eq 0 ]; exit $?
fi
echo "AXV-TEST BEGIN abi_layout"
check $INC; n=$?
echo "AXV-TEST END abi_layout pass=$((2-n)) fail=$n skip=0"
exit $n
