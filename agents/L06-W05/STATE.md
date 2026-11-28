# L06-W05 STATE
- Task: T001 serial driver (assigned by L06). Files: kernel/arch/x86_64/serial.c, kernel/include/ax/serial.h
- Status: IN_PROGRESS. Host unit test passes (tests/serial/run.sh). Still NOT tested in QEMU; waiting on W01-W04 ISO.
- NOT yet tested in QEMU (no bootable ISO yet). Waiting on W01-W04.
- API: void serial_init(void); void serial_putc(char); void serial_puts(const char*) (LF->CRLF)
