<!-- SPDX-License-Identifier: MIT -->
# ELF userspace contract (loader side, for T008 owners)

Status: DRAFT by L05-W13 for T010. Scope: x86-64, static non-PIE, single-threaded, Linux-x86-64-compatible
syscall convention (see docs/SYSCALL-ABI.md when W01 lands). Nothing here is QEMU-tested; no kernel loader
exists yet. The host checker `userspace/tests/elf-check` verifies binaries against section 1; sections 2 to 5
are what the kernel must provide and are NOT checkable on the host.

## 1. What the loader must accept (checked by elf-check)

| Field | Requirement |
|---|---|
| e_ident | ELFCLASS64, ELFDATA2LSB, EV_CURRENT. OSABI SYSV or GNU. |
| e_machine | EM_X86_64 (62) |
| e_type | ET_EXEC. Loaded at its link addresses. ET_DYN (static-PIE) and dynamic linking are out of scope for 0.0.x and must be rejected with ENOEXEC. |
| PT_INTERP / PT_DYNAMIC | Absent. Loader rejects binaries that have them (ENOEXEC) until dynamic linking is designed. |
| PT_LOAD | 1 or more. p_filesz <= p_memsz. p_offset == p_vaddr (mod p_align). p_align is a power of two and a multiple of the page size (4096) or 4096 itself. Segments do not overlap at page granularity (a page shared by two segments is rejected, so permissions stay per page). Sorted by p_vaddr is NOT required. |
| Address range | Every segment lies in [0x10000, 0x0000_7fff_ff7f_f000), i.e. below the 8 MiB stack reserve, so no segment can collide with the stack (AX_USER_MAX = 0x7fff_ffff_f000 is the exclusive stack top). Low 64 KiB stays unmapped (NULL guard). The kernel reserves the stack and mmap area above the highest segment. |
| .bss | p_memsz > p_filesz: loader zero-fills the tail of the last file page and maps zero pages for the rest. Must be exact; musl relies on zeroed .bss. |
| W^X | No segment is both PF_W and PF_X. Loader enforces this on any flags it sees. |
| Entry | e_entry lies inside the file-backed part (p_vaddr <= entry < p_vaddr + p_filesz) of a PF_X PT_LOAD, never in the zero-filled .bss tail. |
| PT_GNU_STACK | Present. Flags must not include PF_X (non-executable stack). Absent means "executable stack" by Linux convention, so the contract requires it to be present. |
| PT_TLS | At most one. The loader does NOT allocate TLS. It only has to expose the program headers through AT_PHDR so libc can find PT_TLS (see section 3). p_align <= 4096. If p_filesz > 0, the initialisation image [p_vaddr, p_vaddr + p_filesz) must lie inside the file-backed range of one PT_LOAD. |
| Program headers visible | The program header table is contained in a PT_LOAD (so AT_PHDR = vaddr of that segment + (e_phoff - p_offset)). musl needs this for TLS setup. A PT_PHDR entry is accepted but not required. |
| PT_NOTE, PT_GNU_EH_FRAME, PT_GNU_RELRO, PT_GNU_PROPERTY | Accepted and ignored. RELRO is not applied in a static ET_EXEC by the loader (no relocations are performed by the kernel). |
| Relocations | The kernel applies none. A static ET_EXEC from our musl build has none to apply. |
| Other PT_* | Unknown types are ignored (ELF rule), except PT_INTERP and PT_DYNAMIC above. |
| Limits | e_phnum <= 128 (all are scanned, extra PT_NOTE and similar are ignored; more than 128 is rejected so the work is bounded) and at most 16 PT_LOAD. AT_PHNUM reports the real e_phnum. Total mapped size is capped by the process address-space limit. |

## 2. Process image after exec

- All PT_LOAD segments mapped with permissions from p_flags (R, W, X mapped independently).
- A user stack, 8 MiB reserved, grows down, top below 0x0000_7fff_ffff_f000, PROT_READ|PROT_WRITE, no exec.
  Only the pages holding the initial stack need to be populated at exec time.
- Heap start (brk) is the page-aligned end of the highest PT_LOAD memsz. musl's malloc uses brk first and then
  mmap, so `brk` and anonymous `mmap` (MAP_PRIVATE|MAP_ANONYMOUS) must exist.
- Registers on entry to e_entry: rsp = initial stack pointer (section 3), rdx = 0 (the System V "atexit function"
  slot, nothing to register), all other general registers zero, RFLAGS = 0x202 (IF set, DF clear), user CS/SS.
  rip = e_entry. FS base = 0 (libc sets it itself).
- Signals dispositions are default, file descriptors 0, 1, 2 are provided by init/console (not by the loader).

## 3. Initial stack layout (System V x86-64 ABI, Linux-compatible)

rsp is 16-byte aligned at entry and points at argc. From low address up:

```
rsp -> argc                       (8 bytes, int64)
       argv[0] ... argv[argc-1]   (8-byte pointers into the string area)
       NULL
       envp[0] ... envp[n-1]      (8-byte pointers)
       NULL
       auxv pairs (a_type, a_val), 16 bytes each, ended by AT_NULL (0, 0)
       (padding)
       16 random bytes             <- AT_RANDOM points here
       platform string "x86_64\0"  <- AT_PLATFORM points here (optional)
       argv and envp strings, NUL terminated
       filename string of the executed path  <- AT_EXECFN
       NULL 8 bytes at the very top
```

The kernel copies argv/envp from the caller (user pointers validated, ENAMETOOLONG / E2BIG style failure above
a limit; proposed total 128 KiB, 4096 strings for now).

### Auxiliary vector entries

What musl (as of 1.2.x, `__init_libc` and `__init_tls` in src/env and src/internal) actually reads, and what we
require the kernel to supply. Entry numbers are the Linux values so that libc needs no changes.

| Entry (number) | Required? | Why |
|---|---|---|
| AT_PHDR (3) | REQUIRED | Address of the program headers in memory. musl's static `__init_tls` walks it to find PT_TLS. Without it TLS setup finds no PT_TLS and uses defaults, but stack protector/TLS-using code can misbehave, so treat as mandatory. |
| AT_PHENT (4) | REQUIRED | sizeof(Elf64_Phdr) = 56 |
| AT_PHNUM (5) | REQUIRED | e_phnum |
| AT_PAGESZ (6) | REQUIRED | 4096. musl takes its page size from here (`libc.page_size`). |
| AT_ENTRY (9) | recommended | e_entry |
| AT_UID / AT_EUID / AT_GID / AT_EGID (11 to 14) | recommended | Credentials. musl itself does not need them, other code and tools sometimes read them. |
| AT_SECURE (23) | REQUIRED | 0 normally. musl copies it into `libc.secure`; a missing entry is read as 0, but supply it explicitly so setuid semantics are a conscious decision. |
| AT_RANDOM (25) | REQUIRED | Pointer to 16 random bytes. musl seeds the stack-protector canary (`__stack_chk_guard`) from it. If absent musl falls back to an address-derived value, which is weak. Source: L16's `ax_rng_getrandom(buf, 16, 0)` (kernel/include/ax/random.h); on -EAGAIN (RNG not seeded yet) retried with `AX_RNG_INSECURE` so a boot without entropy still execs (those bytes are NOT cryptographically secure); any other error fails the exec with that error, a count other than 16 is -EIO. Boot code must call `random_boot_init()` for the bytes to be seeded. |
| AT_EXECFN (31) | recommended | Path string used for `program_invocation_name` / diagnostics. |
| AT_HWCAP (16), AT_HWCAP2 (26) | optional | CPU feature words. 0 is acceptable. |
| AT_CLKTCK (17) | optional | 100. |
| AT_PLATFORM (15), AT_BASE (7), AT_FLAGS (8) | optional | AT_BASE = 0 (no interpreter), AT_FLAGS = 0. |
| AT_SYSINFO_EHDR (33) | OMIT | No vDSO yet. musl falls back to real syscalls for clock_gettime and friends. |
| AT_NULL (0) | REQUIRED | Terminator. |

Unknown types must be skipped by userspace, and the kernel may add more later.

## 4. Kernel services the startup path depends on (so T008 does not discover them late)

musl's static startup (`_start` in crt1.o -> `__libc_start_main` -> `__init_libc` -> `__init_tls`) needs
these syscalls before `main`. They are Linux-compatible numbers:

- `arch_prctl(ARCH_SET_FS, addr)` (158). Used by `__set_thread_area` to install the TLS pointer. If this
  fails, musl static init crashes deliberately (`a_crash`), so this is mandatory, not optional.
  The kernel must save and restore FS base per thread and allow it to be set by userspace (via MSR
  FS_BASE or wrfsbase, kernel's choice).
- `set_tid_address` (218) and `set_robust_list` (273). Called by musl during init. May return a dummy tid / 0 at first.
- `brk` (12) and `mmap` (9) with MAP_ANONYMOUS, plus `munmap` (11). TLS block and malloc heap.
- `write` (1), `exit_group` (231), `exit` (60) for the first hello. `ioctl` (16) on fd 1 (TIOCGWINSZ) is probed
  by stdio on first write; returning ENOTTY is fine and must not crash.
- `rt_sigprocmask` (14) is used in `exit`/abort paths. A minimal implementation returning 0 is enough at first.

Numbers match W01's draft kernel/include/ax/syscall.h (branch agent/L05-W01, commit 95d308b), which lists
all of the above. Authoritative per-binary syscall sets come from W09's SYSCALL-INVENTORY, not from this list. Reconcile this
section with it once W09 reports.

## 5. Explicitly out of scope for the first loader

Dynamic linking and PT_INTERP, static-PIE, ASLR (fixed addresses first), multiple threads, vDSO, executable
stack, hugepages, shebang and binfmt_misc (shebang handling belongs to execve, tracked separately), 32-bit
and non-x86-64 ELF.

## 6. Implementation and test hooks

Code: `kernel/include/ax/elf.h`, `kernel/include/ax/exec.h`, `kernel/exec/elf.c` (parser, enforces section 1),
`kernel/exec/exec.c` (segment loading and the section 3 stack builder). The loader needs only two callbacks
from W11's address space (`map` zero-filled pages with prot, `write` bytes regardless of prot) plus
`ax_alloc`/`ax_free` from `ax/alloc.h`; it owns no allocator and no page tables. After `ax_exec_load` the
caller hands `res->entry` and `res->sp` to W12's ring 3 entry. The loader does not unmap on failure: the caller
destroys the half-built address space.

Tests (HOST-TESTED, `tests/host/exec/run.sh [real ELF files]`): parser accept/reject cases including
mutated headers, loader into a fake address space, and a walk of the built stack exactly as musl's startup
reads it (argc, argv, envp, auxv, AT_PHDR pointing at readable program headers, AT_RANDOM bytes). Real static
binaries are included when passed in (musl ones: W06 build/tests-musl/*, W07 userspace/tests/build-musl/*; W11's
build/userspace/tests/* are host glibc builds, not musl). `userspace/tests/elf-check [-v] <elf>...` checks
section 1 on built binaries with readelf. In QEMU the loader should print the accepted segment table with
`AXV-TEST` lines (format: `AXV-TEST BEGIN|PASS|FAIL|SKIP|END`, docs/DECISIONS.md) so a boot test can compare it
to `elf-check -v` of the same binary. The file reader (`ax_exec_file_reader_t`, ax/exec.h) takes the exec'ing process first: `int (*)(struct ax_proc *p, const char *kpath, void **img, size_t *len)`; ax_exec_op_load passes its own `p` through unchanged. KNOWN GAP: exec permission is enforced by the reader through the process credentials once W11's `ax_proc_read_file` is registered with `ax_exec_set_file_reader`; until then a root reader (L07's `ax_sys_exec_read_file` wrapped to ignore p) runs and an unprivileged execve can exec any file with one x bit. The loader itself does no permission check. Not done yet: QEMU run, brk/stack growth policy (W11), execve syscall glue (W10/W11).
