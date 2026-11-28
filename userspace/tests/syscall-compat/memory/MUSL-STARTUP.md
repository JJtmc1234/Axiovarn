<!-- SPDX-License-Identifier: MIT -->
# musl startup expectations (document only, no test)

SPDX-License-Identifier: MIT. Status: notes from reading musl behaviour, not executed on Axiovarn.

Memory-related things unmodified musl (x86-64, static) needs at process start:
- Initial stack at `_start`: `rsp` points to argc, then argv[], NULL, envp[], NULL, then the auxv pairs ending with AT_NULL. `rsp` is 16-byte aligned at entry.
- `AT_RANDOM` (25): pointer to 16 random bytes. musl uses it for the stack protector canary and the pointer guard. The bytes must be readable, and distinct per exec.
- Also read by musl's `__init_libc`: `AT_PAGESZ` (must be 4096), `AT_PHDR`/`AT_PHENT`/`AT_PHNUM` (for TLS setup and `dl_iterate_phdr`), `AT_SECURE`, `AT_EXECFN`, `AT_HWCAP`, `AT_CLKTCK`.
- TLS: musl allocates the thread control block with `brk` first, then falls back to anonymous private `mmap`, then sets FS via `arch_prctl(ARCH_SET_FS)`. brk growth and `mmap(0, len, RW, PRIVATE|ANON, -1, 0)` must therefore work before any other setup.
- malloc (mallocng) uses `mmap`/`munmap`, `mremap` (MREMAP_MAYMOVE) for large realloc, `madvise(MADV_FREE/DONTNEED)` to return pages, and `mprotect` for guard pages. `madvise` failing must not be fatal.
- Thread stacks: `mmap` with PROT_NONE guard plus `mprotect`.
