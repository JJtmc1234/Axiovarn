# L06-W01 STATE
- Task (from L06, 2026-11-28): T001 build. Own kernel/arch/x86_64/linker.ld, kernel/Makefile.inc, scripts/build-kernel.sh. Output build/kernel.elf. (T002 Makefile is now L02's; my earlier T002 notes are dropped.)
- Status: implemented and tested with a stub boot.c in a scratch copy (real kernel sources from W02/W05/W06 not landed yet).
- Interface for W02: entry symbol `_start`; Limine data sections `.limine_requests_start`, `.limine_requests`, `.limine_requests_end` (all KEEP, RW, first segment at 0xffffffff80000000).
- Flags: --target=x86_64-unknown-none-elf -ffreestanding -fno-pic -fno-pie -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel; include path kernel/include; CC LD CFLAGS LDFLAGS BUILD overridable.
- Untested: real Limine boot (needs W02/W03/W04).
- Branch: agent/L06-W01
