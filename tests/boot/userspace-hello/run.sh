#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# T043 first userspace boot test (L06). Boots the kernel (AX_USERSPACE_BOOT build) with a Limine initramfs module
# and checks what the SERIAL log really shows. QEMU only, headless, KVM if usable. Never touches a disk.
#
#   tests/boot/userspace-hello/run.sh [-f uefi|bios|both] [-k] [-v CASE]...
#
# Cases (each judged by BOTH the serial text and the QEMU exit status; an exit status alone misleads, because an
# accidental #GP also gives 35):
#   hello      /init prints `init: hello`, then exit_group(0)      -> `init: exit 0`, QEMU status 33
#   exit7      /init prints, exit_group(7)                          -> `init: exit 7`, status 35
#   fault      /init prints, then stores to NULL                    -> `init: hello` + a named exception panic, status 35.
#                                                                      The kernel does NOT survive a ring 3 fault (accepted for this slice).
#   noinit     initramfs without /init (negative control)           -> `userspace: /init not found in initramfs`, 35,
#                                                                      and NO `init: hello`
#   nomodule   no initramfs module at all (negative control)        -> `userspace: no initramfs module`, 35
# Exit: 0 all selected cases behaved as above, 1 a case did not, 77 a prerequisite is missing.
# Scratch: one private mktemp dir under ~/.cache/axiovarn/ (removed on exit; -k keeps it).
# Needs: clang, ld.lld, xorriso, limine, qemu, gcc (for userspace/tests/initmin), and the kernel pieces
# AX_FIRST_USER_BOOT (L05) + the boot exit slot. It builds its own kernel with the flags below.
set -u
cd "$(dirname "$0")/../../.." || exit 2
FW=both KEEP=0 CASES=""
while [ $# -gt 0 ]; do
	case $1 in
	-f) FW=${2:?}; shift 2;;
	-k) KEEP=1; shift;;
	-v) CASES="$CASES ${2:?}"; shift 2;;
	*) echo "usage: $0 [-f uefi|bios|both] [-k] [-v CASE]..." >&2; exit 2;;
	esac
done
[ -n "$CASES" ] || CASES="hello exit7 fault noinit nomodule gzip"
case $FW in uefi) FWS=uefi;; bios) FWS=bios;; both) FWS="uefi bios";; *) echo "bad -f" >&2; exit 2;; esac
for t in make xorriso gcc cpio; do command -v $t >/dev/null || { echo "skip: $t missing"; exit 77; }; done
[ -f userspace/tests/initmin/build.sh ] || { echo "skip: userspace/tests/initmin missing (L05 W07)"; exit 77; }
ROOT=$(pwd -P)
base=$HOME/.cache/axiovarn
mkdir -p -- "$base"
T=$(mktemp -d -p "$base" uhello.XXXXXX) || exit 2
if [ "$KEEP" = 1 ]; then echo "userspace-hello: keeping $T" >&2; else trap 'rm -rf -- "$T"' EXIT INT TERM; fi

FLAGS="-DAX_BOOT_TEST=1 -DAX_TEST_BUILD=1 -DAX_SYSCALL_BOOT=1 -DAX_SCHED_BOOT=1 -DAX_EXEC_ENABLE=1 -DAX_EXEC_INSECURE_AT_RANDOM=1 -DAX_FIRST_USER_BOOT=1 -DAX_USERSPACE_BOOT=1"
[ -f build/config.mk ] || make defconfig >/dev/null 2>&1 || { echo "skip: make defconfig failed"; exit 77; }
make iso BUILD="$T/b" CFLAGS="$FLAGS" >"$T/build.log" 2>&1 || { echo "FAIL: kernel build (see $T/build.log)"; tail -5 "$T/build.log"; exit 1; }
sh userspace/tests/initmin/build.sh "$T/o" >"$T/initbuild.log" 2>&1 || { echo "FAIL: initmin build"; exit 1; }
mkimg() {   # name initfile entryname  -> $T/NAME.iso
	if [ -n "$2" ]; then sh userspace/tests/initmin/mkcpio.sh "$2" "$T/$1.cpio" "$3" || return 1
		BOOT_TIMEOUT=0 INITRAMFS="$T/$1.cpio" OUT="$T/b/$1.iso" ISO_ROOT="$T/b/root-$1" BUILD="$T/b" bash scripts/mkiso.sh >"$T/mk-$1.log" 2>&1
	else BOOT_TIMEOUT=0 OUT="$T/b/$1.iso" ISO_ROOT="$T/b/root-$1" BUILD="$T/b" bash scripts/mkiso.sh >"$T/mk-$1.log" 2>&1; fi
}
mkimg hello "$T/o/init" init && mkimg exit7 "$T/o/init_exit7" init && mkimg fault "$T/o/init_fault" init \
	&& mkimg noinit "$T/o/init" notinit && mkimg nomodule "" "" || { echo "FAIL: building a test ISO"; exit 1; }
# gzip module: mkiso stages it as /boot/initramfs.cpio.gz (by magic) and the early reader must say so, not fail obscurely
command -v gzip >/dev/null && gzip -c "$T/hello.cpio" >"$T/gzip.cpio.gz" \
	&& BOOT_TIMEOUT=0 INITRAMFS="$T/gzip.cpio.gz" OUT="$T/b/gzip.iso" ISO_ROOT="$T/b/root-gzip" BUILD="$T/b" bash scripts/mkiso.sh >"$T/mk-gzip.log" 2>&1 \
	|| { echo "FAIL: building the gzip ISO"; exit 1; }

fails=0 ran=0
clean() { sed -E 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$1" | tr -d '\r'; }
verdict() {   # case fw rc  (reads $T/log-case-fw.txt)
	local c=$1 fw=$2 rc=$3 log=$T/log-$1-$2.txt ok=1 why=""
	need() { grep -aq -- "$1" "$log" || { ok=0; why="$why [missing: $1]"; }; }
	forbid() { grep -aq -- "$1" "$log" && { ok=0; why="$why [unexpected: $1]"; }; }
	want() { [ "$rc" = "$1" ] || { ok=0; why="$why [qemu status $rc, expected $1]"; }; }
	case $c in
	hello)    need 'init: hello'; need 'init: exit 0'; want 33;;
	exit7)    need 'init: hello'; need 'init: exit 7'; want 35;;
	fault)    need 'init: hello'; need 'AXIOVARN PANIC: unrecoverable #'; forbid 'init: exit'; want 35;;
	noinit)   need 'AXIOVARN PANIC: userspace: /init not found in initramfs'; forbid 'init: hello'; want 35;;
	gzip)     need 'AXIOVARN PANIC: userspace: initramfs is gzip'; forbid 'init: hello'; want 35;;
	nomodule) need 'AXIOVARN PANIC: userspace: no initramfs module'; forbid 'init: hello'; want 35;;
	esac
	ran=$((ran + 1))
	if [ $ok = 1 ]; then echo "PASS  $c ($fw, qemu status $rc)"; else fails=$((fails + 1)); echo "FAIL  $c ($fw):$why"; fi
}
for fw in $FWS; do
	for c in $CASES; do
		rd=$T/run-$c-$fw; mkdir -p "$rd"
		AXV_RUN_DIR=$rd timeout 90 tests/boot/run.sh --iso "$T/b/$c.iso" --firmware "$fw" --debug-exit >"$T/runner-$c-$fw.txt" 2>&1
		rc=$?
		if [ -f "$rd/serial.log" ]; then clean "$rd/serial.log" > "$T/log-$c-$fw.txt"; else : > "$T/log-$c-$fw.txt"; fi
		verdict "$c" "$fw" "$rc"
	done
done
echo "userspace-hello: $ran case run(s), $fails failed"
[ $fails -eq 0 ]
