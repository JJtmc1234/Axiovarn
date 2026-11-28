<!-- SPDX-License-Identifier: MIT -->
# initmin: tiny freestanding first-boot /init (T043)

`init.c` has three build variants, no libc, raw `syscall`:

| binary | behaviour | syscalls |
|---|---|---|
| `init` | prints `init: hello\n`, exits 0 | write, exit_group |
| `init_fault` | prints, then stores to NULL (negative control: the kernel must survive and report) | write, then #PF |
| `init_exit7` | prints, exit code 7 (exit-code propagation) | write, exit_group |

Build: `sh build.sh OUTDIR` (gcc, static, ET_EXEC at 0x400000, 4 KiB segments, no PT_INTERP/PT_TLS,
no build-id; two builds were byte-identical). Check: `python3 -I ../elf-check -v OUTDIR/init*`.
Archive: `sh mkcpio.sh OUTDIR/init OUT.cpio` (newc, one file named `init`), verified by
`cpio -t`, extract+cmp and `cpio-check.py`.

`hostrun.c` runs a variant on the HOST crash-safely: dumpable is reset by exec and the variants cannot
call prctl, so the tracer kills a faulting tracee with SIGKILL at signal-stop, before delivery
(`hostrun exit0|exit7|fault FILE`). Never run `init_fault` directly on the host.

Core-dump rule: `execve` resets dumpable to 1, so a wrapper that sets PR_SET_DUMPABLE 0 and then execs does
NOT protect the exec'd image, and `ulimit -c 0` does not stop the journal entry or the desktop popup.
`init_fault` cannot call prctl, so `hostrun` is the ONLY way it may run on the host. hostrun sets and
verifies PR_SET_DUMPABLE 0 for itself first (refuses to run otherwise), uses PTRACE_O_EXITKILL, and kills
the tracee at the SIGSEGV signal-stop before delivery. After any run, `coredumpctl list --since -1min` must
show nothing.

sha256 with gcc 16.2.1 as built on 2026-11-28 (toolchain-dependent; the build is reproducible per toolchain):
init 5f322281536062dbf2bfd0b179b0fe177b95b3c1e481e5f6cda8db38bf7ccc3a,
init_fault 6eff1d998c9de54465800ba32c1f538b736e9786cc78ae3eee42845b580252d3,
init_exit7 28a979153ba696ed6a0424408d14b0fb4f2f7e2c453663132eef44ff50403478.
HOST-TESTED only; not run in a kernel.
