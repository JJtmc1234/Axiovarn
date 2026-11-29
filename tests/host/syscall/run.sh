#!/bin/sh
# SPDX-License-Identifier: MIT
# Host unit test of kernel/syscall (dispatcher, usercopy, handlers) with ASan+UBSan. Owner: L05-W10.
# Scratch under $AX_TMP (set by tests/host/run-all.sh), else $AX_CACHE, else ~/.cache/axiovarn (never /tmp, no per-agent default). Only its own mktemp -d is deleted, on EXIT/INT/TERM.
# Exit codes: 0 pass, 77 skip (no C compiler; reason on the last line), anything else fail. Output uses AXV-TEST markers; exit 0 only if fail=0.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn}}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "syscall host test: no C compiler ($CC)"; exit 77; }
# ASan gives each call a fresh fake stack by default; turn that off so the "staging is zeroed" test can see stack residue
export ASAN_OPTIONS="detect_stack_use_after_return=0${ASAN_OPTIONS:+:$ASAN_OPTIONS}"
mkdir -p "$C"
export TMPDIR="$C"   # the compiler writes its intermediates here, never /tmp (RAM-backed)
T=$(mktemp -d "$C/syscall.XXXXXX"); trap 'rm -rf "${T:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
"$CC" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/host/syscall/syscall_test.c kernel/syscall/dispatch.c kernel/syscall/usercopy.c kernel/syscall/handlers.c \
  kernel/core/random.c -o "$T/t"   # the real L16 RNG core (freestanding, host-linkable)
"$T/t"
# boot_ops.c must need neither heap nor pmm: its undefined symbols are exactly the arch/rng/serial/dispatcher ones (the exact list
# lives in boot_ops_test.c, which COUNTS the comparison in its END line; this block only collects nm output and passes it in).
# -fno-pic -fno-pie: gcc defaults to PIE and then lists _GLOBAL_OFFSET_TABLE_ in nm -u; the kernel is not built PIC, so the list stays exact.
# Without nm in PATH the check FAILS unless the caller sets AX_ALLOW_SKIP_NM=1 (then it is a counted, labelled SKIP).
unset AX_BOOT_NM_UNDEF
if command -v nm >/dev/null 2>&1; then
  "$CC" -std=c11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -Ikernel/include -c kernel/syscall/boot_ops.c -o "$T/bo.o"
  AX_BOOT_NM_UNDEF=$(nm -u "$T/bo.o" | awk '{print $NF}' | sort | tr '\n' ' '); export AX_BOOT_NM_UNDEF
fi
# Boot ops table (kernel/syscall/boot_ops.c): exact slot set, routed to the real RNG. BOOT_OPS_CFLAGS lets a mutation be injected.
"$CC" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include -DAX_BOOT_EXIT_RETURNS ${BOOT_OPS_CFLAGS:-} \
  tests/host/syscall/boot_ops_test.c kernel/syscall/boot_ops.c kernel/syscall/dispatch.c kernel/syscall/usercopy.c kernel/syscall/handlers.c \
  kernel/core/random.c -o "$T/tb"
"$T/tb"
# Same table as a TEST build (-DAX_TEST_BUILD): the boot-only exit slot must end the run through the shutdown slot (status 0 -> rc 33, else 35).
if [ -z "${BOOT_OPS_CFLAGS:-}" ]; then
  "$CC" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include -DAX_BOOT_EXIT_RETURNS -DAX_TEST_BUILD \
    tests/host/syscall/boot_ops_test.c kernel/syscall/boot_ops.c kernel/syscall/dispatch.c kernel/syscall/usercopy.c kernel/syscall/handlers.c \
    kernel/core/random.c -o "$T/tbt"
  if command -v nm >/dev/null 2>&1; then
    "$CC" -std=c11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -Ikernel/include -DAX_TEST_BUILD -c kernel/syscall/boot_ops.c -o "$T/bot.o"
    # the test build needs exactly one more undefined symbol (the test-only shutdown); kept sorted like the plain list
    AX_BOOT_NM_UNDEF=$(nm -u "$T/bot.o" | awk '{print $NF}' | sort | tr '\n' ' ')
    export AX_BOOT_NM_UNDEF
  fi
  AX_BOOT_TEST_BUILD=1 "$T/tbt"
fi
# clone(2) flag constants vs the host <linux/sched.h> and musl's pthread_create flag word.
"$CC" -std=c11 -Wall -Wextra -Werror -Ikernel/include tests/host/syscall/clone_abi_test.c -o "$T/tc"
"$T/tc"
# Negative control for the type check: an op with the OLD signature (no flags) must NOT compile against the real header.
cat >"$T/neg.c" <<'NEG'
#include <ax/random.h>
int (*old_op)(void *, size_t) = (int (*)(void *, size_t))0;
long (*wrong)(void *, size_t) = ax_rng_getrandom;
NEG
if "$CC" -std=c11 -Wall -Wextra -Werror -Ikernel/include -c "$T/neg.c" -o "$T/neg.o" 2>/dev/null; then
  echo "AXV-TEST FAIL syscall.random_signature_negative_control (a wrong-signature op compiled)"; exit 1
else echo "AXV-TEST PASS syscall.random_signature_negative_control (wrong-signature op is rejected by the compiler)"; fi
# The committed status table (docs/SYSCALL-KERNEL.md, T014 section): FAILS when a structural fact is stale (a handler was
# registered/removed, the ENOSYS set, backend ops or counts changed); only WARNS when just line numbers or test counts moved.
if command -v python3 >/dev/null 2>&1; then
  python3 tests/host/syscall/test_gate_scan.py || exit 1   # Makefile.inc KSRC_EXCLUDE gate detection used by the table wording
  python3 tests/host/syscall/test_wirefiles.py || exit 1    # second (third...) wiring file support: per-file gate, strongest claim wins
  python3 tests/host/syscall/status_table.py --check || exit 1
else
  echo "status table check skipped: no python3"
fi
