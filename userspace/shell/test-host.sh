#!/bin/sh
# SPDX-License-Identifier: MIT
# HOST test of the built static dash (NOT a QEMU test). Usage: test-host.sh [path-to-sh]
# Output uses AXV-TEST markers. Externals use $EXT (default: busybox, static) to avoid host-glibc noise.
SH=${1:-${BUILD:-build}/userspace/shell/sh}
EXT=${EXT:-/usr/bin/busybox}
p=0; f=0
t() { # name, expected stdout, command
  got=$("$SH" -c "$3" 2>&1); rc=$?
  if [ "$got" = "$2" ]; then echo "AXV-TEST PASS shell.$1"; p=$((p+1)); else echo "AXV-TEST FAIL shell.$1 (rc=$rc got='$got' want='$2')"; f=$((f+1)); fi
}
echo "AXV-TEST BEGIN shell"
t echo hi 'echo hi'
t arith 5 'echo $((2+3))'
t cmdsub sub 'x=$(echo sub); echo $x'
t for '1 2' 'for i in 1 2; do printf "%s " $i; done | sed "s/ $//"' 
t case m 'case abc in a*) echo m;; esac'
t pipe a "echo a | $EXT cat"
t exitcode 3 "$EXT sh -c 'exit 3'; echo \$?"
t cd / 'cd /; pwd'
t trapexit 'x
trap' 'trap "echo trap" EXIT; echo x'
t orlist or 'false || echo or'
t killl_nosegv ok 'kill -l >/dev/null && echo ok'
t killl_num HUP 'kill -l 1'
t killl_rt RT40 'kill -l 40'
t trapname_rt ok 'trap : RT40 && echo ok'
t heredoc hd 'while read x; do echo $x; done <<E
hd
E'
t subshell 1 '(exit 1); echo $?'
echo "AXV-TEST END shell pass=$p fail=$f skip=0"
[ "$f" = 0 ]
