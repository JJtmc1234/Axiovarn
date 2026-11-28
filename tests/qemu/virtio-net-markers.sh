#!/bin/sh
# SPDX-License-Identifier: MIT
# Usage: virtio-net-markers.sh LOG
# Judges a serial log from the virtio-net selftest (suite "virtio-net"). Exit codes:
#   0   PASS: BEGIN and END present, END says fail=0 skip=0, no FAIL/SKIP line, every REQUIRED case passed
#   1   FAIL: anything else wrong (missing BEGIN/END, a FAIL line, a required case missing, END counts bad)
#   77  SKIP: no FAIL, but the log contains a SKIP line (nothing is proven, so never a pass)
# A log with the END marker stripped is a FAIL by design (guest died or hung). CRLF tolerant.
REQUIRED="probe.found probe.driver mac.readable mac.matches-qemu-arg tx.reject-short tx.reject-too-big tx.reject-null tx.rejected-counted tx.sent arp.reply-received stats.tx-one-frame stats.rx-clean inject.big-len inject.short-len inject.bad-id teardown arp.request-is-not-reply arp.good-reply-accepted arp.reject-short arp.reject-empty arp.reject-wrong-sender arp.reject-not-arp"
[ "${1:-}" = --required ] && { echo "$REQUIRED"; exit 0; }
log=${1:?usage: virtio-net-markers.sh LOG|--required}
[ -r "$log" ] || { echo "AXV-TEST FAIL virtio-net.no-log ($log unreadable)"; exit 1; }
S=virtio-net
grep -aqE "^AXV-TEST BEGIN $S[[:space:]]*\$" "$log" || { echo "AXV-TEST FAIL $S.missing-begin-marker"; exit 1; }
grep -aqE "^AXV-TEST END $S " "$log" || { echo "AXV-TEST FAIL $S.missing-end-marker (guest died, reset or hung)"; exit 1; }
if grep -aE "^AXV-TEST FAIL $S" "$log" | head -5 | grep -a . ; then
  echo "AXV-TEST FAIL $S.log-has-fail-lines"; exit 1
fi
end=$(grep -aE "^AXV-TEST END $S " "$log" | tail -1 | tr -d '\r')
case $end in *" fail=0 "*) ;; *) echo "AXV-TEST FAIL $S.end-counts ($end)"; exit 1;; esac
for c in $REQUIRED; do
  grep -aqE "^AXV-TEST PASS $S\.$c[[:space:]]*\$" "$log" \
    || { echo "AXV-TEST FAIL $S.$c missing (required case did not pass)"; exit 1; }
done
if grep -aqE "^AXV-TEST SKIP $S" "$log"; then
  echo "AXV-TEST SKIP $S.log-has-skip-lines (nothing proven)"; exit 77
fi
echo "AXV-TEST PASS $S.checker ($end)"
exit 0
