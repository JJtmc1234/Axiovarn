#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for kernel/exec. Builds fixtures with the host gcc (static, -nostdlib, non-PIE) and runs the
# parser/loader tests on them plus any real static binaries given as arguments or found via AX_REAL_ELF_DIR
# (verified musl ones: W06 build/tests-musl/*, W07 userspace/tests/build-musl/*; W11's build/userspace/tests/* are glibc).
# Also cross-checks the parser against readelf and elf-check. HOST-TESTED only: nothing here runs in QEMU.
# run-all contract: exit 0 pass, 77 skip (reason on the LAST line), anything else fail. Writes only under $AX_TMP
# (a private mktemp -d inside it, removed on exit unless AX_KEEP=1; default ~/.cache/axiovarn/host-exec; /tmp is refused), nothing in the repo tree.
# Counts (ASan+UBSan, AX_REAL_ELF_DIR unset, no arguments): `# pass=112 fail=0` = my generated fixture only.
# +20 per extra real ELF: AX_REAL_ELF_DIR=<dir of 7 static binaries> gives 252; three ELF arguments give 172.
set -eu
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
for t in gcc readelf rg python3 objdump; do command -v $t >/dev/null 2>&1 || { echo "skip: $t not found"; exit 77; }; done
# Hygiene: $AX_TMP (the caller's) is only a parent; private mktemp -d under it, only that removed on EXIT/INT/TERM (AX_KEEP=1 keeps it).
base=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn}/host-exec}
case $base in /tmp/*) echo "run.sh: refusing /tmp" >&2; exit 2;; esac
mkdir -p "$base"; out=$(mktemp -d "$base/exec.XXXXXX")
if [ "${AX_KEEP:-0}" = 1 ]; then echo "run.sh: keeping $out" >&2
else trap 'rm -rf "${out:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM; fi
cat > "$out/fix.c" <<'EOC'
static long sc(long n,long a,long b,long c){long r;__asm__ volatile("syscall":"=a"(r):"0"(n),"D"(a),"S"(b),"d"(c):"rcx","r11","memory");return r;}
__thread int tv = 5; char bss[8192]; int data[4] = {1,2,3,4};
void _start(void){ sc(1,1,(long)"hi\n",3); sc(231,tv+data[0]+bss[10],0,0); for(;;); }
EOC
gcc -static -nostdlib -fno-pie -no-pie -fno-stack-protector -o "$out/fixture" "$out/fix.c"
# Errno values are checked against the tree's own kernel/include/ax/syscall.h (in main since W01's merge).
inc=""
if [ -f "$root/kernel/include/ax/syscall.h" ]; then inc="-DAX_HAVE_SYSCALL_H"; echo "errno static asserts: against kernel/include/ax/syscall.h"
else echo "errno static asserts: SKIPPED (no kernel/include/ax/syscall.h in this tree)"; fi
# real paging.h wins once it exists in the tree; until then the host stand-in is used
pinc="-I$here/include"; [ -f "$root/kernel/include/ax/paging.h" ] && pinc=""
gcc -std=gnu11 -Wall -Wextra -O1 -g -DAX_EXEC_ENABLE -DAX_EXEC_OP_ENABLE -fsanitize=address,undefined -fno-sanitize-recover=undefined $inc $pinc \
    -I"$root/kernel/include" -o "$out/test_exec" "$here/test_exec.c" "$root/kernel/exec/elf.c" "$root/kernel/exec/exec.c" "$root/kernel/exec/exec_glue.c" "$root/kernel/exec/exec_random.c" "$root/kernel/exec/exec_op.c"
# AT_RANDOM comes from ax_rng_getrandom; test_exec links a FAKE of it (seeded / unseeded -> INSECURE retry / hard error), not kernel/core/random.c
# embed-elf round trip: ELF -> C array -> compiled -> bytes identical to the input and still passes elf-check
"$root/scripts/embed-elf.py" "$out/fixture" "$out/embedded.c" ax_test_elf
cat > "$out/dump.c" <<'EOC'
#include <stdio.h>
extern const unsigned char ax_test_elf[]; extern const unsigned long ax_test_elf_len;
int main(int c, char **v) { FILE *f = fopen(v[1], "wb"); if (!f || fwrite(ax_test_elf, 1, ax_test_elf_len, f) != ax_test_elf_len) return 1; return fclose(f); }
EOC
gcc -Wall -o "$out/dump" "$out/dump.c" "$out/embedded.c"
"$out/dump" "$out/roundtrip.elf"
if cmp "$out/fixture" "$out/roundtrip.elf" && "$root/userspace/tests/elf-check" -q "$out/roundtrip.elf"; then
  echo "AXV-TEST PASS embed.roundtrip_identical_and_elf_check"
else echo "AXV-TEST FAIL embed.roundtrip"; embed_rc=1; fi
echo hello > "$out/notelf"; if "$root/scripts/embed-elf.py" "$out/notelf" "$out/x.c" sym 2>/dev/null; then
  echo "AXV-TEST FAIL embed.rejects_non_elf"; embed_rc=1; else echo "AXV-TEST PASS embed.rejects_non_elf"; fi
real=""
for f in "$@"; do real="$real $f"; done
if [ -z "$real" ]; then for f in ${AX_REAL_ELF_DIR:-/nonexistent}/*; do [ -x "$f" ] && real="$real $f"; done; fi
# fixture first: the mutation tests run on the first file
rc=${embed_rc:-0}
"$out/test_exec" "$out/fixture" $real > "$out/test_exec.log" || rc=1
rg -v '^AXV-TEST PASS' "$out/test_exec.log" || true
for f in "$out/fixture" $real; do
  want=$(readelf -hW "$f" | awk '/Entry point/{print $4}')
  if "$root/userspace/tests/elf-check" -v "$f" | rg -q "AT_ENTRY $want"; then echo "crosscheck OK $f entry=$want"
  else echo "crosscheck FAIL $f"; rc=1; fi
done
[ "${AX_KEEP:-0}" = 1 ] && echo "log: $out/test_exec.log"
exit $rc
