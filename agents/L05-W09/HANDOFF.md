# L05-W09 HANDOFF

Design: tick hook calls ax_sched_yield() from the ISR (IF=0) and returns the same frame, because W08's scheduler switches kernel stacks. Waiter nodes are on-stack, no allocation. Host test: sh tests/host/sched/run-preempt.sh (fetches sibling headers via git show into build/).
Next: when L04 lands ax_timer_set_tick_hook and boot exists, call ax_preempt_init() after ax_sched_init()+ax_timer_init(), write an in-QEMU test (two busy threads, count switches, AXV-TEST markers over serial).
