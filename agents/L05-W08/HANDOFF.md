# L05-W08 HANDOFF
kernel/sched/{sched.c,switch.c,sched_selftest.c} + kernel/include/ax/{sched.h,sched_selftest.h}.
API: ax_sched_init, ax_thread_create(_static), ax_sched_yield/block/wake, ax_thread_exit, ax_sched_idle.
Idle thread = boot context (id 0), never queued; yield from idle returns once all others exit/block.
Next: wire W09 tick hook once L04 timer lands; add ax_thread_kill if W11 needs it; switch to real allocator names.
