# L06-W06 HANDOFF

Done: kmain (serial_init, prints "Axiovarn kernel booted", hlt loop), printk (%s %d %u %x %p %c %%), panic (cli, print, hlt loop), types.h, log.h (printk, panic, ax_log_set_sink), alloc.h (ax_alloc/ax_free declarations only).
Todo: run in QEMU once W01/W02/W03/W04 land; W10 reviews my files.
Note: kmain is declared by nobody yet; W02's _start must call `void kmain(void)`.
