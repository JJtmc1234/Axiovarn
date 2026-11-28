#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for init. Runs the HOSTTEST build (NOT real PID 1, NOT in QEMU) with
# stand-in "shells". The console is a temp file so init's output can be checked.
bin=$1; fail=0
base=${AX_TMP:-${TMPDIR:-$HOME/.cache/axiovarn/init-test}}; mkdir -p "$base"; tmp=$(mktemp -d "$base/init.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
chk() { if [ "$2" = "$3" ]; then echo "AXV-TEST PASS $1"; else echo "AXV-TEST FAIL $1 (want '$3' got '$2')"; fail=1; fi; }
run() { : >"$tmp/con"; timeout 20 "$bin" "$1" "$2" "$tmp/con" /bin/sh >/dev/null 2>&1; echo $?; }

# 1: shell exits -> init restarts it, 3 spawns
rc=$(run 3 'exit 0'); chk restart-rc "$rc" 0
chk restart-count "$(grep -c 'AXV-INIT-TEST: spawn' "$tmp/con")" 3

# 2: shell killed by signal is restarted
run 2 'kill -9 $$' >/dev/null
chk signal-restart "$(grep -c 'killed by signal' "$tmp/con")" 2

# 3: orphan reaping. Spawn 1 leaves a 0.2 s orphan and exits; spawn 2 lives 1 s.
#    While spawn 2 runs, the orphan has died; init's wait4(-1) must have reaped it,
#    so init has no zombie child at t=0.7 s.
: >"$tmp/con"; "$bin" 2 'if [ -e '"$tmp"'/seen ]; then sleep 1; else touch '"$tmp"'/seen; sleep 0.2 & fi' "$tmp/con" >/dev/null 2>&1 & ipid=$!
sleep 0.7; z=$(ps -o stat= --ppid $ipid 2>/dev/null | grep -c '^Z'); wait $ipid
chk orphan-reaped "$z" 0

# 4: exec failure reported with errno; a shell that itself exits 127 is NOT misreported
: >"$tmp/con"; timeout 3 "$bin" 1 'exit 0' "$tmp/con" /nonexistent/sh >/dev/null 2>&1
chk exec-fail-msg "$(grep -c 'cannot execute /bin/sh (errno 2)' "$tmp/con")" 1
run 1 'exit 127' >/dev/null
chk shell-127-not-exec-fail "$(grep -c 'cannot execute' "$tmp/con")" 0

# 5: no terminal: console path missing -> clear message on stderr, no crash, keeps running
out=$(timeout 2 "$bin" 1 'exit 0' "$tmp/nonexistent" 2>&1 >/dev/null)
chk no-terminal-msg "$(printf '%s\n' "$out" | grep -c 'no terminal available')" 1

# 5b: console appears later: init keeps retrying and then starts the shell (takes ~5 s)
rm -f "$tmp/late"; "$bin" 1 'exit 0' "$tmp/late" /bin/sh >/dev/null 2>&1 & ipid=$!
sleep 1; : >"$tmp/late"; wait $ipid
chk console-retry "$(grep -c 'console opened' "$tmp/late")" 1
chk console-retry-spawned "$(grep -c 'AXV-INIT-TEST: spawn 1' "$tmp/late")" 1

# 6: shell gets a new session (setsid) -- shell prints its sid vs pgid
: >"$tmp/con"; "$bin" 1 'ps -o sid=,pid= -p $$' "$tmp/con" >/dev/null 2>&1
chk new-session "$(awk 'NR==1{print ($1==$2)?"ok":"bad"}' "$tmp/con")" ok

# 7: test mode: marker present -> runner forked instead of the shell, status reported, then stop
echo x >"$tmp/marker"
printf '#!/bin/sh\necho "AXV-TEST END runner pass=6 fail=0 skip=0"\nexit 0\n' >"$tmp/runner-ok"; chmod +x "$tmp/runner-ok"
printf '#!/bin/sh\necho "AXV-TEST END runner pass=5 fail=1 skip=0"\nexit 1\n' >"$tmp/runner-bad"; chmod +x "$tmp/runner-bad"
printf '#!/bin/sh\nkill -9 $$\n' >"$tmp/runner-sig"; chmod +x "$tmp/runner-sig"
tm() { : >"$tmp/con"; timeout 20 "$bin" 1 'echo SHELL-RAN' "$tmp/con" /bin/sh "$tmp/marker" "$1" >/dev/null 2>&1; echo $?; }
rc=$(tm "$tmp/runner-ok"); chk testmode-pass-rc "$rc" 0
chk testmode-pass-status "$(grep -c '^AXV-TEST init.runner_status=0$' "$tmp/con")" 1
chk testmode-runner-output "$(grep -c 'AXV-TEST END runner pass=6 fail=0 skip=0' "$tmp/con")" 1
chk testmode-no-shell "$(grep -c 'SHELL-RAN' "$tmp/con")" 0
rc=$(tm "$tmp/runner-bad"); chk testmode-fail-rc "$rc" 1
chk testmode-fail-status "$(grep -c '^AXV-TEST init.runner_status=1$' "$tmp/con")" 1
tm "$tmp/runner-sig" >/dev/null; chk testmode-signal-status "$(grep -c '^AXV-TEST init.runner_status=137$' "$tmp/con")" 1
tm "$tmp/missing" >/dev/null; chk testmode-missing-runner "$(grep -c 'cannot execute test runner (errno 2)' "$tmp/con")$(grep -c '^AXV-TEST init.runner_status=127$' "$tmp/con")" 11
# 7b: no marker -> normal shell mode even if a runner exists
: >"$tmp/con"; timeout 20 "$bin" 1 'echo SHELL-RAN' "$tmp/con" /bin/sh "$tmp/nomarker" "$tmp/runner-ok" >/dev/null 2>&1
chk no-marker-runs-shell "$(grep -c 'SHELL-RAN' "$tmp/con")" 1

exit $fail
