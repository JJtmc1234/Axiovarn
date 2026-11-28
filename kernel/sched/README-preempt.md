<!-- SPDX-License-Identifier: MIT -->
# Preemption, wait queues, sleep (L05-W09)

**WARNING: on main today `preempt.c`, `waitq.c` and `preempt_selftest.c` are NOT compiled.**
`kernel/sched/Makefile.inc` puts them in `KSRC_EXCLUDE` while `kernel/arch/x86_64/time.c`
(L04's timer: `ax_ticks`, `ax_timer_hz`, `ax_timer_set_tick_hook`) is missing from the tree.
They switch on by themselves when that file lands. Until then:

- Only the host test runs on main: `sh tests/host/sched/run-preempt.sh` (32 checks, stubbed scheduler).
- The QEMU test `sh tests/qemu/preempt.sh` (and the `nohook` negative control) cannot run on main alone.
- The QEMU result so far (16/16, rc 33; nohook rc 35) came from a SCRATCH merge of this branch
  with agent/L04-int plus rerere conflict resolution, not from a pushed ref. Rerun it as soon as
  L04's agent/L04-combo is on main, and record that run instead.

Contract for binders (pipefs etc.): the API comment at the top of `kernel/include/ax/preempt.h`.
`preempt.h` declares the three L04 prototypes itself; delete that block once ax/time.h from L04 is on main.
