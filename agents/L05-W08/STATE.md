# L05-W08 STATE (merge branch agent/L05-W08-merge, based on main 4d3a2ef)

Contents: kernel/sched (core), kernel/include/ax/{sched,sched_selftest}.h, kernel/arch/x86_64/{sched_arch,sched_user_selftest}.c,
tests/host/sched, tests/qemu/{sched,sched-user}.sh. NOT included: W09 preempt/waitq, W01 syscall.h, W12 usermode, init (own branch).
Verified on this branch alone (main + these files): host 22/22, guard 4/4, clang -Werror compile of all 5 files,
QEMU tests/qemu/sched.sh 20/20 rc 33, negative controls pending/suspended rc 35 (all detected).
sched-user.sh needs W12 + W10 + L04 merged (QEMU-tested at f48ca0f in a scratch merge, 8/8).
---- history below ----
# L05-W08 STATE

- Tasks: T010 init (userspace/init, done, W04 reviewed) and T008 scheduler core (kernel/sched/).
- Branch agent/L05-W08. Merged: main (571ce09), W01 a0ebb56 (syscall.h), W09 e9b35c7 (preempt/waitq).
- HOST-TESTED: init 10/10 (`make -f userspace/init/Makefile.inc init-check`); sched 17/17 (`sh tests/host/sched/run-host.sh`, FS mutation check fails as it should); W09 preempt 32/32.
- QEMU-TESTED (af8e713): `tests/qemu/sched.sh` 15/15 incl. per-thread FS base (real MSR) and RSP0 hook, exit 33. Run in a scratch tree with W09 preempt.c/waitq.c/tests removed (see script note). Older log: agents/L05-W08/qemu-sched-serial.txt (11/11).
  Built in a scratch tree from this branch + main; only edit outside the branch: kmain calls ax_sched_selftest_main() after bootcheck_run(); preempt.c/waitq.c removed there (need L04 ax_ticks, not on main) and tests/ removed (kernel glob).
- NOT TESTED: timer preemption, waitq in QEMU, SMP (none), allocator path ax_thread_create() (no T005; weak ax_alloc, returns NULL without it).
- Allocator interface assumed: ax_alloc/ax_free (L06 alloc.h). L04-W06's draft d3ca5e6 uses ax_kzalloc/ax_kfree instead: unresolved, one-line change in sched.c.
- Blockers: kernel/Makefile.inc globs kernel/**/*.c including tests/ dirs.
- QEMU-TESTED ring 3 (tests/qemu/sched-user.sh): two user threads, own kernel stacks, FS base per thread, sched_yield from ring 3 switching mid-syscall: 5/5 PASS, exit 33. Mutants (no arch bind; no RSP0 hook) do NOT pass.
  Scratch tree = my branch + agent/L04-int + agent/L05-W12-clean + agent/L05-W10 + agent/L06, plus scratch stub ax_mmio_map (undefined at link, not in any branch yet), W09 tests removed. Scratch lives in ~/.cache/axiovarn/L05-W08/ws (deleted after).
