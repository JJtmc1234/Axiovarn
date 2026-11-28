<!-- SPDX-License-Identifier: MIT -->
# axv_test.h usage

Header-only, freestanding C, no libc. Copy-free: `#include "axv_test.h"`
(path `tests/boot/include/`; it will move under `kernel/include/ax/` later).

```c
axv_test_ctx t;
axv_test_begin(&t, "vfs");              // AXV-TEST BEGIN vfs (also inits COM1)
AXV_CHECK(&t, "open_root", root != 0);  // PASS, or FAIL with the condition text
axv_test_pass(&t, "mkdir");
axv_test_fail(&t, "rename", "got -5");
axv_test_skip(&t, "ext4", "not built");
int rc = axv_test_end(&t);              // AXV-TEST END vfs pass=2 fail=1 skip=1
```

`axv_test_end` returns 0 only if no case failed. Always call it: a missing
END is judged a failure by the harness. Output goes to COM1 0x3F8. Each marker
starts at column 0: the header emits a newline first unless its own previous
byte was `\n` (so the first marker after boot gets a leading newline). If you
print other text to the serial port yourself, call `axv_test_dirty()` after it
so the next marker resyncs.

Rules enforced by the header: suite/case names are sanitized to
`[A-Za-z0-9_.-]`, reasons are single-line, counts in END come from the calls
made, not from anything you pass in.

Overrides (define before including): `AXV_TEST_PUTC(c)`, `AXV_TEST_COM1_BASE`,
`AXV_TEST_NO_UART_INIT` (firmware already set up the UART), `AXV_TEST_SPIN_LIMIT`.

Example: `tests/boot/examples/axv_test_example.c`.

**Host build (safe, run this):**
`cc -DAXV_EXAMPLE_HOST '-DAXV_TEST_PUTC(c)=putchar(c)' tests/boot/examples/axv_test_example.c -o ex && ./ex`

**Never run a host build without `AXV_TEST_PUTC`.** The default output is x86 port I/O
(`outb 0x3F8`), which faults (SIGSEGV, core dump) in userspace. The header now stops such
a build with `#error` when `__STDC_HOSTED__` is 1 and no `AXV_TEST_PUTC` is defined, so
guest/kernel code must be built `-ffreestanding` (as kernels already are). Do not work
around the error by running the binary anyway.

Guest build flags: `-ffreestanding -fno-stack-protector -fno-pie -mno-red-zone`
(kernel code) so no libc symbol such as `__stack_chk_fail` is referenced.
