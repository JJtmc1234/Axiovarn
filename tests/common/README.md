# tests/common: shared helpers for host tests

## ax_nodump.c: tests never leave a core dump

A host test that crashes must not make systemd-coredump log an entry (JJ's desktop shows a
popup for every one). `ulimit -c 0` is not enough, and a wrapper that sets `PR_SET_DUMPABLE`
and then execs does not work (`execve` resets the flag). The binary itself has to do it.

`ax_nodump.c` has a `constructor(101)` that runs before `main()` and calls
`prctl(PR_SET_DUMPABLE, 0)` and `setrlimit(RLIMIT_CORE, 0)`. No output, no other libc.

### How to link it

Add the object to **every** host test link line. With the Make fragment:

```make
-include make/hosttest.mk            # gives AX_NODUMP_OBJ and AX_NODUMP_LDFLAGS

mytest: mytest.c $(AX_NODUMP_OBJ)
	$(CC) $(CFLAGS) -o $@ mytest.c $(AX_NODUMP_OBJ) $(AX_NODUMP_LDFLAGS)
```

Without Make: `cc -O2 -c tests/common/ax_nodump.c -o ax_nodump.o`, then add `ax_nodump.o` to the link.

- `AX_NODUMP_OBJ` is `$(BUILD)/hosttest/ax_nodump.o`, built with the caller's `CC` and no
  `CFLAGS` (so it is never instrumented).
- `AX_NODUMP_LDFLAGS` (`-Wl,-u,ax_nodump_linked`) is optional. It is only needed if the object
  is inside a static archive: without it the linker never extracts the member, because nothing
  references it. A plain `.o` on the link line is always kept. The flag does not detect a missing
  object (GNU ld accepts `-u` of an undefined symbol; `--require-defined` is not understood by lld).
- `-fsanitize=address,undefined,thread`: link the object **into the same binary** as the
  sanitizer runtime. Linking it into a separate shared object or helper process does not help.
- Libraries and helper programs that a test spawns are separate binaries and need the object too.
  `fork()` children inherit the flag.

### Rules
- Tests never raise SEGV, ABRT, BUS, FPE or ILL on purpose. Test signal death with SIGKILL,
  SIGTERM or SIGUSR1.
- Prove it: `coredumpctl list --since -1min | wc -l` is the same before and after the test run.
- `tests/make/test_nodump.sh` checks the object itself (dumpable 0 and core limit 0, also after
  `fork()`, with a control binary that shows dumpable 1). It crashes nothing.
