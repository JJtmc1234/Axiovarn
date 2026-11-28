# L05-W09 HANDOFF

WARNING: preempt.c/waitq.c are not compiled on main until L04's time.c lands (see kernel/sched/README-preempt.md).
Next: when agent/L04-combo is on main, run `sh tests/qemu/preempt.sh` and `sh tests/qemu/preempt.sh nohook`, record real output,
then delete the local ax_ticks/ax_timer_hz/ax_timer_set_tick_hook prototypes in kernel/include/ax/preempt.h and include <ax/time.h>.
API contract: top of kernel/include/ax/preempt.h. Wakeups are not sticky, timeouts are lower bounds, never block while preempt-disabled.
