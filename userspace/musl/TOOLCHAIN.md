<!-- SPDX-License-Identifier: MIT -->
# musl toolchain choice (L05-W03)

Default: **host clang** (`clang --target=x86_64-unknown-linux-musl`, llvm-ar, ld.lld). `CC=gcc` also builds.
- x86_64-elf-gcc is not installed on Mother; clang and gcc are (clang 23.1.3, gcc 16.2.1).
- Not `x86_64-unknown-none`: musl needs a libc-style environment (`-ffreestanding -nostdinc` is applied by musl itself), and `none` buys nothing since libc.a is built without host headers anyway. Linux-compatible syscall ABI is the plan's initial scope, so a `linux-musl` triple is accurate.
- clang is the project default (L02 Makefile uses CC=clang), one compiler to maintain.
- Static non-PIE ELF only for now. Shared libs disabled; `Scrt1.o`/`rcrt1.o` are produced but unused.
- Out-of-tree build under `$BUILD/userspace/musl/obj`; install tree in `.../sysroot`.
- Source comes from W02's fetch (`MUSL_SRC`, default `$BUILD/userspace/musl/src`). No network in build.sh.
- Hygiene: build.sh builds in private `mktemp -d` dirs under `$BUILD/userspace/musl` (removed on EXIT/INT/TERM) and moves the finished sysroot into place. It replaces a pre-existing sysroot only if it carries the `.axv-owner` marker this script wrote, otherwise it refuses. `--clean` follows the same rule. Log: `$BUILD/userspace/musl/build.log`. fetch.sh likewise refuses to replace a `MUSL_SRC` that lacks its `.axiovarn-fetched` stamp.
