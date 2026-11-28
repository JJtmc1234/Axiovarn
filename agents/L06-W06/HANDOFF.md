# L06-W06 HANDOFF

Done (T001): kmain (serial_init, banner "Axiovarn kernel booted", hlt loop), printk (%s %d %u %x %p %c %% with l/ll), ax_log and ax_panic (kernel/core/panic.c), types.h, printk.h (printk, ax_vprintk, ax_log_set_sink), log.h and alloc.h (byte-identical to agent/L07-W01 contract; declarations only).
Todo: none until L06 reports the merged boot result; W10 reviews my files.
Note: W02's _start must call `void kmain(void)`. kmain does not call ax_alloc.
