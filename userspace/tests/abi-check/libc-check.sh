#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds and runs libc-check.c, then the negative control (-DAX_NEG must FAIL). Scratch under ~/.cache.
cd "$(dirname "$0")/../../.." || exit 2
B=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$B"
D=$(mktemp -d "$B/libc-check.XXXXXX") || exit 2   # private; the only dir this script removes
trap 'rm -rf "$D"' EXIT
CC=${CC:-gcc}; S=userspace/tests/abi-check/libc-check.c
$CC -std=gnu11 -Wall -Wextra -Werror -Ikernel/include -o "$D/libc-check" $S || exit 2
"$D/libc-check"; rc=$?
$CC -std=gnu11 -Wall -Wextra -Werror -DAX_NEG -Ikernel/include -o "$D/libc-check-neg" $S || exit 2
# compile-time negative: mutated constants must be rejected by the glibc static asserts
mkdir -p "$D/neg/ax"; cp kernel/include/ax/*.h "$D/neg/ax/"
sed -i 's/AX_ICANON 02/AX_ICANON 03/; s/AX_SIGTSTP 20/AX_SIGTSTP 21/; s/AX_TIOCGPGRP 0x540F/AX_TIOCGPGRP 0x5499/; s/AX_MS_BIND 4096/AX_MS_BIND 4097/; s/AX_MNT_DETACH 2/AX_MNT_DETACH 3/; s/AX_ST_RELATIME 4096/AX_ST_RELATIME 4097/; s/int64_t f_frsize;/int32_t f_frsize;/; s/AX_POLLHUP 0x0010/AX_POLLHUP 0x0011/; s/AX_CLOCK_MONOTONIC_RAW 4/AX_CLOCK_MONOTONIC_RAW 9/; s/AX_GRND_RANDOM   0x0002/AX_GRND_RANDOM   0x0003/; s/AX_MAP_FIXED_NOREPLACE 0x100000/AX_MAP_FIXED_NOREPLACE 0x100001/; s/int16_t events;/int32_t events;/; s/uint64_t fds_bits\[AX_FD_SETSIZE \/ 64\];/uint64_t fds_bits[AX_FD_SETSIZE \/ 32];/; s/int64_t ru_nivcsw;/int32_t ru_nivcsw;/; s/int64_t ru_maxrss, /int32_t ru_maxrss, /; s/AX_MADV_DONTNEED 4/AX_MADV_DONTNEED 5/; s/AX_MREMAP_FIXED 2/AX_MREMAP_FIXED 8/; s/AX_MSYNC_SYNC 4/AX_MSYNC_SYNC 3/; s/AX_FIONBIO  0x5421/AX_FIONBIO  0x5422/; s/AX_AT_NO_AUTOMOUNT 0x800/AX_AT_NO_AUTOMOUNT 0x801/; s/AX_DT_LNK 10/AX_DT_LNK 11/; s/AX_LOCK_UN 8/AX_LOCK_UN 9/; s/AX_RLIMIT_NOFILE 7/AX_RLIMIT_NOFILE 8/; s/AX_F_DUPFD_CLOEXEC 1030/AX_F_DUPFD_CLOEXEC 1031/; s/AX_MAP_STACK 0x20000/AX_MAP_STACK 0x20001/; s/AX_R_OK 4/AX_R_OK 5/' "$D/neg/ax/abi_types.h"
echo "AXV-TEST BEGIN abi_libc_negative"
if $CC -std=gnu11 -I"$D/neg" -fsyntax-only $S >"$D/neg.out" 2>&1; then echo "AXV-TEST FAIL abi_libc_negative.static_asserts_catch_mutation"; neg2=1
else neg2=0
  for want in 'AX_ICANON vs glibc' 'AX_SIGTSTP vs glibc' 'AX_TIOCGPGRP vs glibc' 'AX_MS_BIND vs glibc' 'AX_MNT_DETACH vs glibc' 'AX_ST_RELATIME vs glibc' 'ax_statfs.f_frsize vs glibc' 'AX_POLLHUP vs glibc' 'AX_CLOCK_MONOTONIC_RAW vs glibc' 'AX_GRND vs glibc' 'AX_MAP_FIXED_NOREPLACE vs glibc' 'pollfd size vs glibc' 'fd_set vs glibc' 'rusage size vs glibc' 'AX_MADV_DONTNEED vs glibc' 'AX_MREMAP_FIXED vs glibc' 'AX_MSYNC_SYNC vs glibc' 'AX_FIO ioctls vs glibc' 'AX_AT_NO_AUTOMOUNT vs glibc' 'AX_DT_LNK vs glibc' 'AX_LOCK vs glibc' 'AX_RLIMIT_NOFILE vs glibc' 'AX_F_DUPFD_CLOEXEC vs glibc' 'AX_MAP_* more flags vs glibc' 'AX_x_OK vs glibc'; do
    if grep -qF "static assertion failed: \"$want\"" "$D/neg.out"; then echo "AXV-TEST PASS abi_libc_negative.caught_$(echo "$want" | tr -c 'A-Za-z0-9\n' '_')"
    else echo "AXV-TEST FAIL abi_libc_negative.caught_$(echo "$want" | tr -c 'A-Za-z0-9\n' '_')"; neg2=$((neg2+1)); fi
  done; fi
# runtime negative: a wrong WTERMSIG mask passes every compile-time assert, so the glibc run must catch it
mkdir -p "$D/neg3/ax"; cp kernel/include/ax/*.h "$D/neg3/ax/"
sed -i 's/#define AX_WTERMSIG(s)    ((s) \& 0x7f)/#define AX_WTERMSIG(s)    ((s) \& 0x3f)/' "$D/neg3/ax/abi_types.h"
if cmp -s kernel/include/ax/abi_types.h "$D/neg3/ax/abi_types.h"; then echo "AXV-TEST FAIL abi_libc_negative.wait_mutation_not_applied"; neg3=1
elif $CC -std=gnu11 -I"$D/neg3" -o "$D/libc-check-neg3" $S >/dev/null 2>&1 && ! "$D/libc-check-neg3" 2>&1 | grep -q "FAIL abi_libc.wait_macros_match_glibc"; then echo "AXV-TEST FAIL abi_libc_negative.wait_macros_mutation_caught"; neg3=1
else echo "AXV-TEST PASS abi_libc_negative.wait_macros_mutation_caught"; neg3=0; fi
rm -rf "$D/neg3" "$D/libc-check-neg3"
if "$D/libc-check-neg" >"$D/neg.out" 2>&1; then echo "AXV-TEST FAIL abi_libc_negative.detects_wrong_minor"; neg=1
else echo "AXV-TEST PASS abi_libc_negative.detects_wrong_minor"; grep FAIL "$D/neg.out" | sed 's/^/  seen: /'; neg=0; fi
echo "AXV-TEST END abi_libc_negative pass=$((27-neg-neg2-neg3)) fail=$((neg+neg2+neg3)) skip=0"
[ $rc -eq 0 ] && [ $neg -eq 0 ] && [ $neg2 -eq 0 ] && [ $neg3 -eq 0 ]
