#!/bin/sh
# SPDX-License-Identifier: MIT
# build_and_run.sh - build and run the S0 host tests of the socket layer headers against ROOT (T033, S0, L10-W02).
#   build_and_run.sh [ROOT]    ROOT = tree whose kernel/net, kernel/include and tests/host/net are used (default: the repo).
# HOST-MODEL. CC (default clang) builds the host test; CCK (default clang) builds the kernel-mode check (needs the x86_64
# freestanding target). Exit 0 pass, 1 any FAIL, 77 missing tool (reason last), 2 setup error.
# Writes only under $AX_TMP (or a private mktemp dir under ~/.cache/axiovarn, removed on exit). No sanitizer without the
# nocore constructor: every binary includes tests/host/nocore.h through net_host.h.
set -u
ROOT=$(cd "${1:-$(dirname "$0")/../../..}" && pwd -P) || exit 2
CC=${CC:-clang}; CCK=${CCK:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
B=$(mktemp -d "$PARENT/net-s0.XXXXXX") || exit 2
trap 'rm -rf "$B"' EXIT INT TERM
ulimit -c 0
T=$ROOT/tests/host/net
fail=0
res() { if [ "$2" = ok ]; then echo "AXV-TEST PASS $1"; else echo "AXV-TEST FAIL $1"; fail=1; fi; }
INC="-I$ROOT/kernel/include -I$ROOT/kernel/net -I$ROOT/kernel/fs/include -I$T"
HOSTFLAGS="-std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -DAX_HOST_TEST=1"

# --- 1. the runtime suite (test_s0 + net_host + the compat-vs-host-headers TU) ---
# AX_TEST_SRC_ONLY=... not used: sources are fixed here so a mutant copy and the real tree build the same way.
if $CC $HOSTFLAGS $INC "$T/test_s0.c" "$T/test_compat_host.c" "$T/net_host.c" "$T/net_host_fd.c" "$ROOT"/kernel/fs/vfs/*.c -o "$B/test_s0" >"$B/cc.log" 2>&1; then
	timeout "${NET_TEST_TIMEOUT:-60}" "$B/test_s0" >"$B/run.log" 2>&1; rc=$?
	cat "$B/run.log"
	[ $rc = 124 ] && { echo "AXV-TEST FAIL run.timeout"; fail=1; }
	[ $rc != 0 ] && [ $rc != 1 ] && [ $rc != 124 ] && { echo "AXV-TEST FAIL run.abnormal_exit_$rc"; fail=1; }
	[ $rc = 1 ] && fail=1
else
	if grep -q 'static assertion\|differs from host\|static_assert' "$B/cc.log"; then
		echo "AXV-TEST FAIL compat.static_assert_vs_host"; grep -m3 'differs from host\|static assertion' "$B/cc.log" | sed 's/^/  /'
		fail=1
	else
		echo "AXV-BUILD ERROR test_s0"; head -20 "$B/cc.log"; fail=1
	fi
fi

# --- 2. compat stopgap defines nothing the real ABI block defines ---
if $CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -DEXPECT_FAKE -I"$T/fake_abi" $INC "$T/tu/compat_guarded.c" >"$B/g1.log" 2>&1
then res "compat_guarded.fake_abi_wins" ok
else res "compat_guarded.fake_abi_wins" bad; head -5 "$B/g1.log" | sed 's/^/  /'; fi
if $CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -DEXPECT_REAL $INC "$T/tu/compat_guarded.c" >"$B/g2.log" 2>&1
then res "compat_guarded.stopgap_alone_provides_abi" ok
else res "compat_guarded.stopgap_alone_provides_abi" bad; head -5 "$B/g2.log" | sed 's/^/  /'; fi
# negative control: the fake-wins expectation against the REAL headers must NOT compile
if $CC -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -DEXPECT_FAKE $INC "$T/tu/compat_guarded.c" >"$B/g3.log" 2>&1
then res "compat_guarded.neg_fake_expectation_fails_on_real_headers" bad
else res "compat_guarded.neg_fake_expectation_fails_on_real_headers" ok; fi
# negative control for the host-value check: a deliberately wrong comparison must NOT compile
if $CC -std=gnu11 -fsyntax-only $INC "$T/tu/neg_values.c" >"$B/n1.log" 2>&1
then res "compat_values.neg_wrong_constant_fails_to_compile" bad
else grep -q 'differs from host' "$B/n1.log" && res "compat_values.neg_wrong_constant_fails_to_compile" ok || { res "compat_values.neg_wrong_constant_fails_to_compile" bad; head -3 "$B/n1.log"; }; fi

# --- 3. kernel-mode build of every kernel/net header, gated ---
if command -v "$CCK" >/dev/null 2>&1 && "$CCK" --target=x86_64-unknown-none-elf -print-targets 2>/dev/null | grep -q x86-64 || "$CCK" --version 2>/dev/null | grep -q clang; then
	KF="--target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -Wall -Wextra -Werror -O2"
	if $CCK $KF -DAX_NET_ENABLE=1 $INC -c "$T/tu/kmode.c" -o "$B/kmode.o" >"$B/k1.log" 2>&1
	then res "kmode.headers_compile_with_kernel_flags_gate_open" ok
	else res "kmode.headers_compile_with_kernel_flags_gate_open" bad; head -8 "$B/k1.log" | sed 's/^/  /'; fi
	# condition 4: the stopgap header refuses to compile outside the gate
	if $CCK $KF $INC -c "$T/tu/kmode.c" -o "$B/kmode0.o" >"$B/k0.log" 2>&1
	then res "kmode.neg_compat_header_must_fail_outside_gate" bad
	else grep -q 'inside the AX_NET_ENABLE gate' "$B/k0.log" && res "kmode.compat_header_refuses_outside_gate" ok || { res "kmode.compat_header_refuses_outside_gate" bad; head -3 "$B/k0.log"; }; fi
	OD=$(command -v llvm-objdump || command -v objdump || true)
	if [ -n "$OD" ] && [ -f "$B/kmode.o" ]; then
		"$OD" -d "$B/kmode.o" >"$B/kmode.dis" 2>&1
		grep -q 'cli' "$B/kmode.dis" && res "kmode.lock_emits_cli" ok || res "kmode.lock_emits_cli" bad
		grep -q 'pushfq' "$B/kmode.dis" && grep -q 'popfq' "$B/kmode.dis" && res "kmode.lock_saves_and_restores_rflags" ok || res "kmode.lock_saves_and_restores_rflags" bad
	else echo "AXV-TEST SKIP kmode.lock_disassembly (no objdump)"; fi
	# the host build must contain NO privileged instruction (cli in ring 3 would fault and dump core)
	if $CC -std=gnu11 -O1 -DAX_HOST_TEST=1 -c $INC "$T/test_s0.c" -o "$B/host_s0.o" >/dev/null 2>&1 && [ -n "$OD" ]; then
		"$OD" -d "$B/host_s0.o" 2>/dev/null | grep -wq 'cli' && res "host_build.no_cli_instruction" bad || res "host_build.no_cli_instruction" ok
	else echo "AXV-TEST SKIP host_build.no_cli_instruction"; fi
else echo "AXV-TEST SKIP kmode (no clang for the x86_64 freestanding target)"; fi

# --- 4. the make gate ---
sh "$T/gate_test.sh" "$ROOT" || fail=1

# --- 5. run.sh discovery and exit-code rules (fake slice scripts in a private tree; run.sh itself is not run here) ---
sh "$T/test_runall.sh" "$ROOT" || fail=1
[ $fail = 0 ] && exit 0 || exit 1
