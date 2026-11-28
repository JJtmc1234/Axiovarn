#!/bin/sh
# SPDX-License-Identifier: MIT
# Host suites for T008 (scheduler, syscall dispatcher, ELF parser, ax_procinfo): wraps `make -C tests/t008/host check`.
# Contract for tests/host/<name>/run.sh: exit 0 = pass, 77 = skip (reason on the LAST line), anything else = fail.
# Writes only under $AX_TMP (fresh private mktemp dir under ~/.cache/axiovarn if the caller did not set one, removed on exit; a caller-given AX_TMP is never deleted).
# Targets whose sources are not in this tree print `AXV-TEST SKIP t008.<target> ... (file missing)`, never dropped silently. Result:
#   any runnable target fails -> exit 1;  at least one ran and all runnable ones pass -> exit 0 (skips stay visible as SKIP lines);
#   nothing could run -> exit 77 (reason on the last line).
# Overrides (env): ROOT_SCHED ROOT_SYSCALL ROOT_PROC ROOT_EXEC (trees with kernel/), FUZZ (elf_adv iterations, default 50000).
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOTDIR=$(pwd)
for t in cc make; do command -v "$t" >/dev/null 2>&1 || { echo "SKIP t008: required tool '$t' not found"; exit 77; }; done
OWN_TMP=0
if [ -z "${AX_TMP:-}" ]; then
  mkdir -p "$HOME/.cache/axiovarn" || exit 2
  AX_TMP=$(mktemp -d -p "$HOME/.cache/axiovarn" t008run.XXXXXX) || exit 2
  OWN_TMP=1
fi
[ "$OWN_TMP" = 1 ] && trap 'rm -rf "$AX_TMP"' EXIT
mkdir -p "$AX_TMP/t008" || exit 2
export TMPDIR="$AX_TMP"
FUZZ=${FUZZ:-50000}
# Shared non-dumpable constructor (tests/common/ax_nodump.c) linked into every test binary. run-all exports AX_NODUMP_OBJ;
# standalone, or if that file is missing, build our own copy into $AX_TMP. No dependence on the env var.
NODUMP_OBJ=${AX_NODUMP_OBJ:-}
if [ -z "$NODUMP_OBJ" ] || [ ! -f "$NODUMP_OBJ" ]; then
  NODUMP_OBJ=$AX_TMP/ax_nodump.o
  cc -O2 -c -o "$NODUMP_OBJ" tests/common/ax_nodump.c || { echo "FAIL t008: cannot build tests/common/ax_nodump.c"; exit 1; }
fi

RS=${ROOT_SCHED:-$ROOTDIR}; RY=${ROOT_SYSCALL:-$ROOTDIR}; RP=${ROOT_PROC:-$ROOTDIR}; RE=${ROOT_EXEC:-$ROOTDIR}
run=""; skipped=""
want() {  # target, reason-if-missing, files...
  tgt=$1; why=$2; shift 2
  for f in "$@"; do
    [ -e "$f" ] || { echo "AXV-TEST SKIP t008.$tgt $why ($f missing)"; skipped="$skipped $tgt"; return; }
  done
  run="$run $tgt"
}
want test_sched "scheduler sources not in tree" "$RS/kernel/sched/sched.c" "$RS/kernel/sched/switch.c"
want test_syscall "syscall dispatcher not in tree" "$RY/kernel/syscall/dispatch.c"
want test_dispatch_adv "syscall sources not in tree" "$RY/kernel/syscall/dispatch.c" "$RY/kernel/syscall/usercopy.c" "$RY/kernel/syscall/handlers.c"
want test_elf_adv "ELF parser not in tree" "$RE/kernel/exec/elf.c"
want test_procinfo_adv "process model not in tree" "$RY/kernel/syscall/handlers.c" "$RP/kernel/proc/proc.c" "$RP/kernel/proc/proc_info.c" "$RP/kernel/proc/tests/fake_normalize.c"
# test_procinfo_adv_plain is the same program built without sanitizers: it needs the same files
case " $run " in *" test_procinfo_adv "*) run="$run test_procinfo_adv_plain" ;; *) skipped="$skipped test_procinfo_adv_plain" ;; esac

if [ -z "$run" ]; then echo "SKIP t008: no target has its sources in this tree"; exit 77; fi
timeout 110 make -s -C tests/t008/host check OUT="$AX_TMP/t008" FUZZ="$FUZZ" NODUMP_OBJ="$NODUMP_OBJ" TESTS="${run# }" \
  ROOT_SCHED="$RS" ROOT_SYSCALL="$RY" ROOT_PROC="$RP" ROOT_EXEC="$RE" >"$AX_TMP/t008.log" 2>&1
rc=$?
grep -a -E '^(==|AXV-TEST (BEGIN|FAIL|SKIP|END)|# )' "$AX_TMP/t008.log"
npass=$(grep -a -c '^AXV-TEST PASS' "$AX_TMP/t008.log")
if [ "$rc" -ne 0 ]; then
  [ "$rc" = 124 ] && echo "t008: TIMEOUT (110 s)" || { if grep -a -q '^AXV-TEST FAIL [a-z_]*\.build ' "$AX_TMP/t008.log"; then echo "t008: build or link failure (rc=$rc), output follows"; else echo "t008: a target failed (rc=$rc), output follows"; fi; grep -a -v '^AXV-TEST PASS' "$AX_TMP/t008.log" | tail -40; }
  echo "FAIL t008: rc=$rc, $npass PASS lines"; exit 1
fi
if [ -n "$skipped" ]; then echo "PASS t008: ran:$run ($npass PASS lines); NOT RUN (sources not in this tree, see SKIP lines above):$skipped"; exit 0; fi
echo "PASS t008: ran:$run ($npass PASS lines)"
exit 0
