#!/bin/sh
# SPDX-License-Identifier: MIT
# Static hardening check for T031 (ACPI power + USB xHCI): kernel/acpi/acpi_fadt*, kernel/power/*,
# kernel/drivers/usb/xhci_* and the headers ax/power.h, ax/xhci.h (whichever exist), same method as
# scripts/pci-check.sh: per-file -Wall -Wextra -Werror with the kernel flags, clang --analyze, no
# GOT/TLS/dynamic relocations, no undefined symbols outside the kernel's own objects, full kernel link,
# find-glob pickup count, plus two REPORT-ONLY scans: SPDX first line and a bounded-loop heuristic.
# Usage: scripts/power-xhci-check.sh [ROOT]      ROOT = worktree to check (default: this repo); read-only there.
#        scripts/power-xhci-check.sh --selftest  inject cases: broken files must be flagged, clean ones must pass.
# Env:   AX_CACHE (scratch parent), AX_CHECK_EXTRA="path.c ..." extra sources to check (relative to ROOT).
# Scratch: one mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, only that dir is removed on exit.
# Exit: 0 pass, 1 a hard check failed (the loop and SPDX reports never fail), 2 setup error.
set -u
KF="--target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -O2 -g"
HERE=$(cd "$(dirname "$0")/.." && pwd -P)
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
W=$(mktemp -d "$C/power-xhci-check.XXXXXX") || exit 2
trap 'rm -rf "$W"' EXIT INT TERM HUP
export TMPDIR="$W"

# check_obj <src> <obj> <defined-symbol-file> [extra clang flags]; returns 1 on a real problem
check_obj() {
  s=$1; o=$2; defs=$3; kfx=${4:-}; bad=0
  echo "+ clang -c $s (-Wall -Wextra -Werror)"
  clang $KF $kfx -Wall -Wextra -Werror $INC -c "$s" -o "$o" || return 1
  echo "+ clang --analyze $s"
  clang $KF $kfx -Wall -Wextra $INC --analyze -Xclang -analyzer-werror "$s" -o /dev/null || bad=1
  : > "$W/unres.txt"
  # With a failed full build the defined-symbol set is incomplete, so this comparison would report
  # false UNRESOLVED lines. LINKFAIL=1 skips it; the failure is reported once, by the link step.
  if [ "${LINKFAIL:-0}" != 1 ]; then
    llvm-nm -u "$o" | awk '$1=="U"{print $2}' | while read -r u; do
      grep -qx "$u" "$defs" || echo "UNRESOLVED $u"
    done > "$W/unres.txt"
  fi
  if [ -s "$W/unres.txt" ]; then echo "  FAIL undefined symbols not defined by any kernel object:"; sed 's/^/    /' "$W/unres.txt"; bad=1; fi
  # PLT32/PC32/32S to kernel symbols are normal; GOT/TLS/dynamic are not
  if llvm-objdump -r "$o" | grep -E 'R_X86_64_((REX_|CODE_)?GOT|TLS|DTP|TPOFF|GLOB_DAT|JUMP_SLOT|COPY|RELATIVE|IRELATIVE)'; then echo "  FAIL GOT/TLS/dynamic reloc"; bad=1; fi
  return $bad
}

defs_from() { for f in "$@"; do llvm-nm --defined-only "$f" 2>/dev/null; done | awk 'NF>=3{print $3}' | sort -u; }

# loop_report <file>...: print "file:line: text" for loops with no visible bound. Heuristic, report only.
# Bounded if the header has a comparison/decrement/timeout-like word; an endless form (for(;;), while(1),
# while(true)) or a loop whose header has none of those is bounded only if the next 15 lines show a counter
# or timeout word AND an exit (break/return/goto). Comments are skipped. A deliberate endless loop (e.g. the
# final halt) is silenced by AX_UNBOUNDED_OK in a comment on the loop line or the two lines above it.
loop_report() {
  for f in "$@"; do
    awk -v F="$f" '
      { L[NR]=$0 }
      END {
        for (i=1;i<=NR;i++) {
          t=L[i]; sub(/^[ \t]+/,"",t)
          if (t ~ /^(\/\/|\*|\/\*)/) continue
          if (t !~ /(^|[^A-Za-z0-9_])(while|for)[ \t]*\(/) continue
          h=t
          if (h ~ /AX_UNBOUNDED_OK/ || L[i-1] ~ /AX_UNBOUNDED_OK/ || L[i-2] ~ /AX_UNBOUNDED_OK/) continue
          endless = (h ~ /for[ \t]*\([ \t]*;[ \t]*;[ \t]*\)/ || h ~ /while[ \t]*\([ \t]*(1|true)[ \t]*\)/)
          cmp = (!endless && h ~ /(<|>|--|\+\+|timeout|tries|retr|deadline|budget|MAX|max_|limit|spin)/)
          if (cmp) continue
          body=""
          for (j=i;j<=i+15 && j<=NR;j++) body=body "\n" L[j]
          cnt = (body ~ /(timeout|tries|retr|deadline|budget|MAX|max_|limit|spin|--|\+\+)/)
          ext = (body ~ /(break|return|goto)/)
          if (cnt && ext) continue
          printf "  LOOP? %s:%d: %s\n", F, i, t
        }
      }' "$f"
  done
}

if [ "${1:-}" = "--selftest" ]; then
  mkdir -p "$W/st"; fail=0; INC="-I$HERE/kernel/include"; S=$W/st
  printf 'struct S{unsigned char x[4096];};\nvoid f(struct S *d, const struct S *s){ *d = *s; }\n' > "$S/memcpy.c"
  printf 'extern int helper_not_in_kernel(int);\nint g(int x){ return helper_not_in_kernel(x); }\n' > "$S/undef.c"
  printf 'int h(int x){ int y; return x + y; }\n' > "$S/werror.c"
  printf 'int k(int*p){ return *p; }\nint z(void){ return k(0); }\n' > "$S/null.c"
  printf 'extern int ext_var;\nint got(void){ return ext_var; }\n' > "$S/got.c"
  printf 'static int cnt;\nint ok(int x){ cnt += x; return cnt; }\n' > "$S/clean.c"
  : > "$S/none.txt"
  for t in memcpy undef werror null; do
    if check_obj "$S/$t.c" "$S/$t.o" "$S/none.txt" >"$S/$t.log" 2>&1; then echo "SELFTEST FAIL: $t.c was NOT flagged"; fail=1; else echo "selftest ok: $t.c flagged"; fi
  done
  # GOT reloc: defined symbol so only the reloc check can catch it, built position independent on purpose
  printf 'int ext_var;\n' > "$S/gotdef.c"; clang $KF -c "$S/gotdef.c" -o "$S/gotdef.o" 2>/dev/null; defs_from "$S/gotdef.o" > "$S/gotdefs.txt"
  if check_obj "$S/got.c" "$S/got.o" "$S/gotdefs.txt" "-fpic" >"$S/got.log" 2>&1; then echo "SELFTEST FAIL: got.c (-fpic) was NOT flagged"; fail=1; else echo "selftest ok: got.c flagged (GOT reloc)"; fi
  if check_obj "$S/clean.c" "$S/clean.o" "$S/none.txt" >"$S/clean.log" 2>&1; then echo "selftest ok: clean.c passes"; else echo "SELFTEST FAIL: clean.c flagged"; cat "$S/clean.log"; fail=1; fi
  # loop heuristic: these must be reported
  printf 'void a(void){ for (;;) { } }\n' > "$S/l1.c"
  printf 'extern unsigned inl(unsigned short);\nvoid b(void){ while (!(inl(0x60) & 1)) { } }\n' > "$S/l2.c"
  printf 'void c(volatile int *p){ while (1) { if (*p) break; } }\n' > "$S/l3.c"
  # ... and these must not
  printf 'int d(int n){ int s=0; for (int i = 0; i < n; i++) s += i; return s; }\n' > "$S/ok1.c"
  printf 'int e(volatile int *p){ int tries = 1000; while (!*p) { if (--tries == 0) return -1; } return 0; }\n' > "$S/ok2.c"
  printf 'int f2(volatile int *p){ for (;;) { if (*p) break; if (--*p < -5) return -1; } return 0; }\n' > "$S/ok3.c"
  printf '/* while (1) in a comment */\n// for (;;) too\nint g2(void){ return 0; }\n' > "$S/ok4.c"
  for t in l1 l2 l3; do
    if [ -n "$(loop_report "$S/$t.c")" ]; then echo "selftest ok: $t.c loop reported"; else echo "SELFTEST FAIL: $t.c loop NOT reported"; fail=1; fi
  done
  for t in ok1 ok2 ok3 ok4; do
    if [ -z "$(loop_report "$S/$t.c")" ]; then echo "selftest ok: $t.c no loop report"; else echo "SELFTEST FAIL: $t.c falsely reported"; loop_report "$S/$t.c"; fail=1; fi
  done
  # a loop marked AX_UNBOUNDED_OK is not reported
  printf 'extern void hlt(void);\nvoid h2(void){\n\t/* AX_UNBOUNDED_OK: final halt */\n\tfor (;;)\n\t\thlt();\n}\n' > "$S/ok5.c"
  if [ -z "$(loop_report "$S/ok5.c")" ]; then echo "selftest ok: ok5.c AX_UNBOUNDED_OK silences"; else echo "SELFTEST FAIL: ok5.c marker ignored"; fail=1; fi
  # failed link: must say "link failed" once and must NOT report per-file UNRESOLVED false positives
  F=$S/fake; mkdir -p "$F/kernel/power" "$F/kernel/zz"
  cp "$HERE/kernel/Makefile.inc" "$F/kernel/Makefile.inc"
  printf 'extern int in_other(void);\nint a(void){ return in_other(); }\n' > "$F/kernel/power/a.c"
  printf 'int in_other(void){ return +; }\n' > "$F/kernel/zz/other.c"   # does not compile, so in_other is never defined
  (cd "$F" && git init -q . 2>/dev/null)
  sh "$0" "$F" > "$S/lf.log" 2>&1; lfrc=$?
  nl=$(grep -c 'link failed' "$S/lf.log"); nu=$(grep -c UNRESOLVED "$S/lf.log")
  if [ "$lfrc" = 1 ] && [ "$nl" = 1 ] && [ "$nu" = 0 ] && grep -q 'RESULT kernel/power/a.c: PASS' "$S/lf.log"; then echo "selftest ok: failed link reported once (link failed x1, UNRESOLVED x0, exit 1)"; else echo "SELFTEST FAIL: failed-link case (rc=$lfrc link-failed=$nl UNRESOLVED=$nu)"; cat "$S/lf.log"; fail=1; fi
  # SPDX scan: the report function is shared with the main run
  printf '/* no license */\nint x;\n' > "$S/nospdx.c"; printf '// SPDX-License-Identifier: GPL-3.0-only\nint y;\n' > "$S/spdx.c"
  if ! head -n2 "$S/nospdx.c" | grep -q 'SPDX-License-Identifier:' && head -n2 "$S/spdx.c" | grep -q 'SPDX-License-Identifier:'; then echo "selftest ok: SPDX detector"; else echo "SELFTEST FAIL: SPDX detector"; fail=1; fi
  [ $fail -eq 0 ] && echo "SELFTEST: PASS" || echo "SELFTEST: FAIL"; exit $fail
fi

ROOT=${1:-$HERE}; cd "$ROOT" || exit 2
mkdir -p "$W/full"; fail=0; INC="-Ikernel/include"
SRCS=$( { find kernel/power -name '*.c' 2>/dev/null; find kernel/acpi -name 'acpi_fadt*.c' 2>/dev/null
          find kernel/drivers/usb -name 'xhci_*.c' 2>/dev/null; for x in ${AX_CHECK_EXTRA:-}; do [ -f "$x" ] && echo "$x"; done; } | sort -u)
HDRS=$( { ls kernel/include/ax/power.h kernel/include/ax/xhci.h kernel/include/ax/usb.h 2>/dev/null
          find kernel/power kernel/drivers/usb -name '*.h' 2>/dev/null; find kernel/acpi -name 'acpi_fadt*.h' 2>/dev/null; } | sort -u)
echo "root: $ROOT  commit: $(git rev-parse --short HEAD 2>/dev/null)"
echo "sources:"; echo "$SRCS" | sed 's/^/  /'; echo "headers:"; echo "$HDRS" | sed 's/^/  /'
[ -z "$SRCS" ] && echo "NOTE: none of the T031 sources exist yet (kernel/acpi/acpi_fadt*, kernel/power/*, kernel/drivers/usb/xhci_*)"

echo "+ full kernel build (make -f kernel/Makefile.inc kernel; real flags, -Werror is applied to the T031 files only)"
LINKFAIL=0
# -k: build every object even after one fails, so the symbol set below is as complete as possible
make -k -f kernel/Makefile.inc BUILD="$W/full" kernel >"$W/make.log" 2>&1 || { LINKFAIL=1; tail -30 "$W/make.log" | cut -c1-200; echo "  FAIL link failed (full kernel build); per-file undefined-symbol checks are skipped"; fail=1; }
export LINKFAIL
defs_from $(find "$W/full/kobj" -name '*.o' 2>/dev/null) > "$W/defs.txt"
nsrc=$(echo "$SRCS" | grep -c .)
nobj=0; for s in $SRCS; do case $s in kernel/*) [ -f "$W/full/kobj/${s#kernel/}" ] || [ -f "$W/full/kobj/$(echo "${s#kernel/}" | sed 's/\.c$/.o/')" ] && nobj=$((nobj+1));; esac; done
echo "  KOBJ pickup: $nobj of $nsrc T031 sources have an object in the full build"
[ "$nobj" -ne "$nsrc" ] && { echo "  FAIL some sources are not picked up by the kernel find glob (or excluded)"; fail=1; }
[ -f "$W/full/kernel.elf" ] && { echo "  final ELF undefined:"; llvm-nm -u "$W/full/kernel.elf" | sed 's/^/    /'; }

for h in $HDRS; do
  inc=${h#kernel/include/}
  if [ "$inc" = "$h" ]; then printf '#include <ax/types.h>\n#include "%s/%s"\n' "$(pwd)" "$h" > "$W/hdr.c"; else printf '#include <ax/types.h>\n#include <%s>\n' "$inc" > "$W/hdr.c"; fi
  echo "+ header $h via TU"; clang $KF -Wall -Wextra -Werror -Ikernel/include -fsyntax-only "$W/hdr.c" || { echo "  FAIL header $h"; fail=1; }
done

for s in $SRCS; do
  o=$W/$(echo "$s" | tr / _).o
  if check_obj "$s" "$o" "$W/defs.txt"; then echo "RESULT $s: PASS"; else echo "RESULT $s: FAIL"; fail=1; fi
done

echo "+ SPDX first-line report (report only)"
miss=0
for f in $SRCS $HDRS; do
  if ! head -n2 "$f" | grep -q 'SPDX-License-Identifier:'; then echo "  SPDX missing: $f"; miss=$((miss+1)); fi
done
echo "  SPDX missing in $miss file(s)"

echo "+ bounded-loop heuristic (report only; LOOP? = no visible bound, review by hand)"
lr=$(loop_report $SRCS $HDRS); [ -n "$lr" ] && echo "$lr"
echo "  loops without a visible bound: $(echo "$lr" | grep -c LOOP)"

[ $fail -eq 0 ] && echo "OVERALL: PASS" || echo "OVERALL: FAIL"; exit $fail
