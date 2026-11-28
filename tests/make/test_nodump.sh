#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Tests tests/common/ax_nodump.c + make/hosttest.mk. Builds tiny C programs that REPORT
# PR_GET_DUMPABLE and RLIMIT_CORE. Nothing crashes on purpose; scratch is private (lib.sh), never /tmp.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
. "$here/lib.sh"; ax_mktemp_into T axnodump
ROOT=$AX_ROOT
P=0; F=0
ok()  { P=$((P+1)); echo "  ok   - $1"; }
bad() { F=$((F+1)); echo "  FAIL - $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/         | /'; }
check() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1 (expected '$2', got '$3')"; fi; }
CC=${CC:-cc}; command -v "$CC" >/dev/null 2>&1 || CC=cc
cores() { coredumpctl list --since -1min 2>/dev/null | wc -l; }
C0=$(cores)
G0=$(git -C "$ROOT" status --porcelain 2>/dev/null | md5sum)

# Reporter: prints "dumpable=D core=C" for itself and for a fork()ed child (no signals, no crashes).
cat > "$T/rep.c" <<'EOC'
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
static void show(const char *who)
{
	struct rlimit rl = { 99, 99 };
	getrlimit(RLIMIT_CORE, &rl);
	printf("%s dumpable=%d core=%lu/%lu\n", who, prctl(PR_GET_DUMPABLE, 0, 0, 0, 0),
	       (unsigned long)rl.rlim_cur, (unsigned long)rl.rlim_max);
	fflush(stdout);
}
int main(void)
{
	int st = 0;
	show("parent");
	pid_t p = fork();
	if (p == 0) { show("child"); _exit(0); }
	waitpid(p, &st, 0);
	return st == 0 ? 0 : 1;
}
EOC

# --- build through the real make fragment, the way a team would ---------------------------------
cat > "$T/Makefile" <<EOM
CC := $CC
BUILD := $T/b
AX_NODUMP_SRC := $ROOT/tests/common/ax_nodump.c
include $ROOT/make/hosttest.mk
$T/rep_nodump: $T/rep.c \$(AX_NODUMP_OBJ)
	\$(CC) -O2 -o \$@ $T/rep.c \$(AX_NODUMP_OBJ) \$(AX_NODUMP_LDFLAGS)
$T/rep_noguard: $T/rep.c \$(AX_NODUMP_OBJ)
	\$(CC) -O2 -o \$@ $T/rep.c \$(AX_NODUMP_OBJ)
$T/rep_ctl: $T/rep.c
	\$(CC) -O2 -o \$@ $T/rep.c
EOM
(cd "$T" && make -s -f Makefile "$T/rep_nodump" "$T/rep_noguard" "$T/rep_ctl" 2>&1) > "$T/build.log"
rc=$?
[ "$rc" -eq 0 ] && ok "make builds object and test programs" || bad "make build failed" "$(cat "$T/build.log")"
[ -f "$T/b/hosttest/ax_nodump.o" ] && ok "object lands under \$(BUILD)/hosttest/ax_nodump.o" || bad "object path"
[ "$(git -C "$ROOT" status --porcelain 2>/dev/null | md5sum)" = "$G0" ] && ok "repository tree unchanged by the build" || bad "build touched the repository tree"

if [ "$rc" -eq 0 ]; then
  for prog in rep_nodump rep_noguard; do
    out=$("$T/$prog"); r=$?
    check "$prog exits 0" 0 "$r"
    check "$prog parent: dumpable 0, core 0/0" "parent dumpable=0 core=0/0" "$(echo "$out" | sed -n 's/^parent/parent/p')"
    check "$prog child after fork: dumpable 0, core 0/0" "child dumpable=0 core=0/0" "$(echo "$out" | sed -n 's/^child/child/p')"
  done
  # control: without the object the process IS dumpable (proves the test can tell the difference)
  out=$("$T/rep_ctl")
  check "control (no object) parent dumpable=1" 1 "$(echo "$out" | sed -n 's/^parent dumpable=\([0-9]*\).*/\1/p')"
  check "control child dumpable=1" 1 "$(echo "$out" | sed -n 's/^child dumpable=\([0-9]*\).*/\1/p')"
  # core limit control: only provable if the shell may raise its soft limit
  if (ulimit -S -c unlimited) 2>/dev/null && [ "$(ulimit -H -c)" != 0 ]; then
    out=$( ulimit -S -c unlimited; "$T/rep_ctl" )
    case $out in *"parent dumpable=1 core=unlimited"*|*"parent dumpable=1 core=1844"*) ok "control keeps a nonzero core soft limit";; *) bad "control core limit" "$out";; esac
    out=$( ulimit -S -c unlimited; "$T/rep_nodump" )
    check "object forces core 0/0 even when the shell allowed cores" "parent dumpable=0 core=0/0" "$(echo "$out" | sed -n 's/^parent/parent/p')"
  else
    echo "  skip - core-limit control: hard RLIMIT_CORE is 0 in this shell, cannot show a nonzero limit"
  fi
  # archive case: a member nothing references is skipped by the linker; AX_NODUMP_LDFLAGS pulls it in
  ar rcs "$T/libnodump.a" "$T/b/hosttest/ax_nodump.o" 2>/dev/null
  if "$CC" -O2 -o "$T/rep_ar_plain" "$T/rep.c" "$T/libnodump.a" 2>/dev/null &&
     "$CC" -O2 -o "$T/rep_ar_flag" "$T/rep.c" "$T/libnodump.a" -Wl,-u,ax_nodump_linked 2>/dev/null; then
    check "archive without the flag: member NOT extracted (dumpable 1)" 1 "$("$T/rep_ar_plain" | sed -n 's/^parent dumpable=\([0-9]*\).*/\1/p')"
    check "archive with AX_NODUMP_LDFLAGS: member extracted (dumpable 0)" "parent dumpable=0 core=0/0" "$("$T/rep_ar_flag" | sed -n 's/^parent/parent/p')"
  else
    bad "archive link failed"
  fi
  # sanitizer build still gets the object (ASan only; TSan can refuse to start on high-entropy ASLR kernels)
  if $CC -fsanitize=address -O1 -o "$T/rep_asan" "$T/rep.c" "$T/b/hosttest/ax_nodump.o" 2>"$T/asan.err"; then
    out=$("$T/rep_asan" 2>&1)
    check "ASan build: parent dumpable 0" "parent dumpable=0 core=0/0" "$(echo "$out" | sed -n 's/^parent/parent/p')"
  else
    echo "  skip - ASan not available with $CC"
  fi
fi

# the object makes make rebuild when the source changes and stays quiet otherwise
if [ "$rc" -eq 0 ]; then
  out=$(cd "$T" && make -f Makefile "$T/rep_nodump" 2>&1)
  case $out in *"nothing to be done"*|*"up to date"*) ok "second make is a no-op";; *) bad "second make rebuilt" "$out";; esac
fi

C1=$(cores)
check "coredumpctl list --since -1min line count unchanged (before $C0, after $C1)" "$C0" "$C1"
echo "coredumpctl lines: before=$C0 after=$C1"
echo "passed $P, failed $F"
[ "$F" -eq 0 ]
