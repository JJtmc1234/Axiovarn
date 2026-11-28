#!/bin/sh
# SPDX-License-Identifier: MIT
# Host check: musl's x86_64 arch layer agrees with the Axiovarn syscall ABI header.
# Usage: check-abi.sh <ax/syscall.h> [musl-src-dir]
# 1. Every X(name, nr) in AX_LINUX_SYSCALLS must equal musl's __NR_name in arch/x86_64/bits/syscall.h.in.
# 2. musl's syscall_arch.h must use `syscall` with rax=nr, rdi rsi rdx r10 r8 r9 and clobber rcx, r11.
set -eu
hdr=${1:?usage: check-abi.sh path/to/ax/syscall.h [musl-src]}
here=$(cd "$(dirname "$0")" && pwd)
src=${2:-${BUILD:-build}/userspace/musl/src}
nrs=$src/arch/x86_64/bits/syscall.h.in
sa=$src/arch/x86_64/syscall_arch.h
fail=0; n=0
for f in "$hdr" "$nrs" "$sa"; do [ -f "$f" ] || { echo "missing $f" >&2; exit 2; }; done
tmp=$(mktemp); trap 'rm -f "$tmp"' EXIT
sed -n 's/^[[:space:]]*X(\([a-z0-9_]*\),[[:space:]]*\([0-9]*\)).*/\1 \2/p' "$hdr" > "$tmp"
while read -r name nr; do
    m=$(sed -n "s/^#define __NR_$name[[:space:]]\{1,\}\([0-9]\{1,\}\)\$/\1/p" "$nrs")
    n=$((n+1))
    if [ -z "$m" ]; then echo "NOT IN MUSL: $name ($nr)"; fail=1
    elif [ "$m" != "$nr" ]; then echo "MISMATCH: $name ax=$nr musl=$m"; fail=1; fi
done < "$tmp"
[ "$n" -gt 0 ] || { echo "no X(name, nr) entries parsed from $hdr" >&2; exit 2; }
for pat in '"syscall"' '"a"(n)' '"D"(a1)' '"S"(a2)' '"d"(a3)' 'register long r10 __asm__("r10")' 'register long r8 __asm__("r8")' 'register long r9 __asm__("r9")' '"rcx", "r11"'; do
    grep -qF -- "$pat" "$sa" || { echo "syscall_arch.h lacks: $pat"; fail=1; }
done
[ $fail = 0 ] && echo "ABI check OK: $n syscalls match musl x86_64 numbers; register convention matches" || { echo "ABI check FAILED"; exit 1; }
