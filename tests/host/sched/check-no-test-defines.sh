#!/bin/sh
# SPDX-License-Identifier: MIT
# Guard: AX_SCHED_TEST_* negative-control defines must never be active in a normal build.
# 1) They may only be passed by tests/qemu/sched.sh. 2) A default preprocess of sched.c must keep
# the production code paths (wake_pending recording, no queueing in the suspended create).
set -eu
cd "$(dirname "$0")/../../.."
bad=$(grep -rIl 'AX_SCHED_TEST_' . --exclude-dir=.git --exclude-dir=build \
      | grep -v -e '^./kernel/sched/sched.c$' -e '^./tests/qemu/sched.sh$' \
                -e '^./tests/host/sched/check-no-test-defines.sh$' -e '^./tests/host/sched/run-host.sh$' -e '^./kernel/sched/sched_boot.c$' -e '^./tests/qemu/sched-boot.sh$' -e '^./tests/host/sched_boot/run.sh$' || true)
[ -z "$bad" ] || { echo "AXV-TEST FAIL sched.test-defines-confined: referenced in: $bad"; exit 1; }
pp=$(cc -E -P -DAX_HOST_TEST -Ikernel/include -Itests/host/sched/stub-include kernel/sched/sched.c)
echo "$pp" | grep -q 'wake_pending = 1' || { echo "AXV-TEST FAIL sched.default-build-has-wake-pending"; exit 1; }
echo "$pp" | grep -q 'save_fpu(prev->fpu)' || { echo "AXV-TEST FAIL sched.default-build-saves-fpu"; exit 1; }
[ "$(echo "$pp" | grep -c 'intr_ok = 0')" -ge 2 ] || { echo "AXV-TEST FAIL sched.default-build-clears-intr-ok"; exit 1; }
# rq_push must not appear between 'state = AX_THREAD_NEW;' and the closing return in the two *_suspended/init_static creators
if echo "$pp" | awk '/t->state = AX_THREAD_NEW;/{f=1;next} f&&/return t;/{f=0} f&&/rq_push/{bad=1} END{exit !bad}'; then
	echo "AXV-TEST FAIL sched.default-build-no-queue-on-create"; exit 1; fi
echo "AXV-TEST PASS sched.test-defines-confined"
echo "AXV-TEST PASS sched.default-build-has-wake-pending"
echo "AXV-TEST PASS sched.default-build-saves-fpu"
echo "AXV-TEST PASS sched.default-build-clears-intr-ok"
echo "AXV-TEST PASS sched.default-build-no-queue-on-create"
# and the control build really differs (guard is not vacuous)
pp2=$(cc -E -P -DAX_HOST_TEST -DAX_SCHED_TEST_NO_PENDING -DAX_SCHED_TEST_QUEUE_ON_CREATE -DAX_SCHED_TEST_NO_FPU_SAVE -DAX_SCHED_TEST_STALE_INTR -DAX_SCHED_TEST_BAD_FPU_DEFAULT -DAX_SCHED_TEST_WAKE_INTR_ANY -DAX_SCHED_TEST_NO_WAITER_CHECK -Ikernel/include -Itests/host/sched/stub-include kernel/sched/sched.c)
[ "$pp" != "$pp2" ] && echo "AXV-TEST PASS sched.guard-not-vacuous"
