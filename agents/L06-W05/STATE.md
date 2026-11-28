# L06-W05 STATE
- Task: T001 serial driver (assigned by L06). Files: kernel/arch/x86_64/serial.c, kernel/include/ax/serial.h
- Status: IN_PROGRESS. Code written, compiles clean with clang -Wall -Wextra -Werror (freestanding x86_64-unknown-none-elf).
- NOT yet tested in QEMU (no bootable ISO yet). Waiting on W01-W04.
- API: void serial_init(void); void serial_putc(char); void serial_puts(const char*) (LF->CRLF)
