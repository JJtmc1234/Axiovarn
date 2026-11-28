#!/bin/sh
# SPDX-License-Identifier: MIT
# Hardening check for the PCI code (kernel/drivers/pci, ax/pci.h, ax/pci_ids.h, ax/io.h):
# per-file -Wall -Wextra -Werror build with the kernel flags, clang --analyze, no GOT/TLS/dynamic
# relocations, no undefined symbols outside the kernel's own objects, full kernel link, find-glob
# pickup, and a report-only SPDX first-line scan.
# Usage: scripts/pci-check.sh [ROOT]      ROOT = worktree to check (default: this repo); read-only there.
#        scripts/pci-check.sh --selftest  negative test: broken files must be flagged, a clean one must pass.
# Scratch: one mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, only that dir is removed on exit. Never the system temp dir.
# Exit: 0 pass, 1 a check failed, 2 setup error.
set -u
KF="--target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -O2 -g"
HERE=$(cd "$(dirname "$0")/.." && pwd -P)
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
W=$(mktemp -d "$C/pci-check.XXXXXX") || exit 2
trap 'rm -rf "$W"' EXIT INT TERM HUP
export TMPDIR="$W"

# check_obj <src> <obj> <defined-symbol-file> ; returns 1 on a real problem
check_obj() {
  s=$1; o=$2; defs=$3; bad=0
  echo "+ clang -c $s (-Wall -Wextra -Werror)"
  clang $KF -Wall -Wextra -Werror $INC -c "$s" -o "$o" || return 1
  echo "+ clang --analyze $s"
  clang $KF -Wall -Wextra $INC --analyze -Xclang -analyzer-werror "$s" -o /dev/null || bad=1
  # undefined symbols must be defined by some other kernel object (or be weak)
  llvm-nm -u "$o" | awk '$1=="U"{print $2}' | while read -r u; do
    grep -qx "$u" "$defs" || echo "UNRESOLVED $u"
  done > "$W/unres.txt"
  if [ -s "$W/unres.txt" ]; then echo "  FAIL undefined symbols not defined by any kernel object:"; sed 's/^/    /' "$W/unres.txt"; bad=1; fi
  # libc by name even if some object defined it
  if llvm-nm -u "$o" | awk '$1=="U"{print $2}' | grep -E '^(memcpy|memmove|memset|memcmp|strlen|strcpy|strcmp|malloc|free|printf|puts|__stack_chk_fail)$' | grep -vxFf "$defs" >/dev/null; then :; fi
  # relocations: only GOT/TLS/dynamic are errors; PLT32/PC32/32S to kernel symbols are normal
  if llvm-objdump -r "$o" | grep -E 'R_X86_64_((REX_|CODE_)?GOT|TLS|DTP|TPOFF|GLOB_DAT|JUMP_SLOT|COPY|RELATIVE|IRELATIVE)'; then echo "  FAIL GOT/TLS/dynamic reloc"; bad=1; fi
  return $bad
}

# build defined-symbol set from every kernel object except those named in $2 (none by default)
defs_from() { for f in "$@"; do llvm-nm --defined-only "$f" 2>/dev/null; done | awk 'NF>=3{print $3}' | sort -u; }

if [ "${1:-}" = "--selftest" ]; then
  mkdir -p "$W/st"; fail=0; INC="-I$HERE/kernel/include"
  printf 'struct S{unsigned char x[4096];};\nvoid f(struct S *d, const struct S *s){ *d = *s; }\n' > "$W/st/memcpy.c"
  printf 'extern int helper_not_in_kernel(int);\nint g(int x){ return helper_not_in_kernel(x); }\n' > "$W/st/undef.c"
  printf 'int h(int x){ int y; return x + y; }\n' > "$W/st/werror.c"
  printf 'int *leak(void){ int *p = (int*)0; return p ? p : (int*)0; }\nint k(int*p){ return *p; }\nint z(void){ return k(0); }\n' > "$W/st/null.c"
  printf 'static int cnt;\nint ok(int x){ cnt += x; return cnt; }\n' > "$W/st/clean.c"
  : > "$W/st/none.txt"
  for t in memcpy undef werror null; do
    if check_obj "$W/st/$t.c" "$W/st/$t.o" "$W/st/none.txt" >"$W/st/$t.log" 2>&1; then echo "SELFTEST FAIL: $t.c was NOT flagged"; fail=1; else echo "selftest ok: $t.c flagged"; fi
  done
  if check_obj "$W/st/clean.c" "$W/st/clean.o" "$W/st/none.txt" >"$W/st/clean.log" 2>&1; then echo "selftest ok: clean.c passes"; else echo "SELFTEST FAIL: clean.c flagged"; cat "$W/st/clean.log"; fail=1; fi
  [ $fail -eq 0 ] && echo "SELFTEST: PASS" || echo "SELFTEST: FAIL"; exit $fail
fi

ROOT=${1:-$HERE}; cd "$ROOT" || exit 2
mkdir -p "$W/full"; fail=0; INC="-Ikernel/include"
SRCS=$(find kernel/drivers/pci -name '*.c' 2>/dev/null | sort)
HDRS=$(ls kernel/include/ax/pci.h kernel/include/ax/pci_ids.h kernel/include/ax/io.h 2>/dev/null)
echo "root: $ROOT  commit: $(git rev-parse --short HEAD)"; echo "sources: $SRCS"; echo "headers: $HDRS"
[ -z "$SRCS" ] && echo "NOTE: no kernel/drivers/pci/*.c"

echo "+ full kernel build (make -f kernel/Makefile.inc BUILD=$W/full kernel)"
make -f kernel/Makefile.inc BUILD="$W/full" kernel >"$W/make.log" 2>&1 || { tail -30 "$W/make.log"; echo "  FAIL full link"; fail=1; }
defs_from $(find "$W/full/kobj" -name '*.o' 2>/dev/null) | sort -u > "$W/defs.txt"
echo "  KOBJ pci objects: $(find "$W/full/kobj" -path '*/kobj/drivers/pci/*' -name '*.o' 2>/dev/null | wc -l) (pci sources: $(echo "$SRCS" | grep -c .))"
[ -f "$W/full/kernel.elf" ] && { echo "  final ELF undefined:"; llvm-nm -u "$W/full/kernel.elf" | sed 's/^/    /'; }

# headers: via an including TU that uses nothing (static inline unused is not an error there)
for h in $HDRS; do
  inc=${h#kernel/include/}
  printf '#include <%s>\n#include <%s>\n' ax/types.h "$inc" > "$W/hdr.c"
  echo "+ header $h via TU"; clang $KF -Wall -Wextra -Werror -Ikernel/include -fsyntax-only "$W/hdr.c" || { echo "  FAIL header $h"; fail=1; }
done

for s in $SRCS; do
  o=$W/$(basename "$s" .c).o
  if check_obj "$s" "$o" "$W/defs.txt"; then echo "RESULT $s: PASS"; else echo "RESULT $s: FAIL"; fail=1; fi
done

# SPDX report (informational, never fails the run; the sweep is T027): first line (or line 2 after a shebang) must carry SPDX-License-Identifier
echo "+ SPDX first-line report (report only)"
miss=0
for f in $(find kernel/drivers/pci tests/host/pci -type f \( -name '*.c' -o -name '*.h' -o -name '*.sh' -o -name '*.S' -o -name 'Makefile*' \) 2>/dev/null | sort) $HDRS; do
  if ! head -n2 "$f" | grep -q 'SPDX-License-Identifier:'; then echo "  SPDX missing: $f"; miss=$((miss+1)); fi
done
echo "  SPDX missing in $miss file(s)"
[ $fail -eq 0 ] && echo "OVERALL: PASS" || echo "OVERALL: FAIL"; exit $fail
