# L05-W09 STATE

**WARNING: on main today preempt.c / waitq.c / preempt_selftest.c are NOT COMPILED** (Makefile.inc excludes them
until L04's kernel/arch/x86_64/time.c is in the tree; then they switch on by themselves). The QEMU preempt test
cannot run on main alone. Only the host test runs there (32/0).

- Task: T008 preemption and sleep. Branch for integration: agent/L05-W09-merge
- HOST-TESTED: tests/host/sched/run-preempt.sh -> preempt 32/32
- QEMU-TESTED, SCRATCH ONLY: tests/qemu/preempt.sh -> preempt 16/16 rc 33; `nohook` control rc 35. The run was on a
  scratch merge with agent/L04-int and rerere conflict resolution, not a pushed ref. RERUN when L04's agent/L04-combo lands.
- Not covered: ring-3 frames, xAPIC, TCG, SMP, the runner's no-end-marker path
- Reports to L05 only
