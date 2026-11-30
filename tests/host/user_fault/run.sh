#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for user_fault.h / user_fault.c with mutants. clang and gcc, -Werror, no sanitizers, no signals. A mutant build must FAIL the
# test (rc != 0 and an AXV-TEST FAIL line). Scratch: a private mktemp -d under $AX_TMP (default ~/.cache/axiovarn), removed on exit.
cd "$(dirname "$0")/../../.." || exit 2
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT" || exit 2
T=$(mktemp -d "$ROOT/user_fault.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
F="-std=gnu11 -Wall -Wextra -Werror -O1"
SRC="tests/host/user_fault/test_user_fault.c"
for CC in clang gcc; do
  $CC $F -Ikernel/include $SRC kernel/arch/x86_64/user_fault.c -o "$T/t" && "$T/t" || exit 1
  $CC $F -Ikernel/include -DOVERRIDE $SRC kernel/arch/x86_64/user_fault.c tests/host/user_fault/override.c -o "$T/o" && "$T/o" || exit 1
  $CC $F -ffreestanding -mno-red-zone -mno-sse -mno-mmx -fno-pic -Wno-unused-function -fsyntax-only -x c kernel/arch/x86_64/user_fault.h || exit 1
  for M in AX_UF_MUT_CPL_BIT AX_UF_MUT_ROUTE_DF AX_UF_MUT_ROUTE_NMI AX_UF_MUT_ROUTE_MC AX_UF_MUT_HANDLED_PANICS; do
    $CC $F -Ikernel/include -D$M $SRC kernel/arch/x86_64/user_fault.c -o "$T/m" || exit 1
    if "$T/m" >"$T/m.out" 2>&1; then echo "MUTANT $M SURVIVED ($CC)"; exit 1; fi
    case $M in
      AX_UF_MUT_ROUTE_DF)  want='routed(8)';;
      AX_UF_MUT_ROUTE_NMI) want='routed(2)';;
      AX_UF_MUT_ROUTE_MC)  want='routed(18)';;
      *)                   want='AXV-TEST FAIL user_fault';;
    esac
    grep -q "$want" "$T/m.out" || { echo "MUTANT $M failed without a FAIL line ($CC)"; exit 1; }
    echo "mutant $M killed ($CC)"
  done
done
echo "user_fault: pass"
