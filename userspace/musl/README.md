<!-- SPDX-License-Identifier: MIT -->
# userspace/musl (owner L05-W02)

Pinned musl release + Axiovarn arch layer.

- `VERSION` pins the release (1.2.6, newest stable on 2026-11-28). `musl-<ver>.sums` holds sha256 and sha512,
  `musl-<ver>.tar.gz.asc` the upstream signature, `musl-signing-key.asc` the musl release key
  (fingerprint 8364 8929 0BB6 B70F 99FF DA05 56BC DB59 3020 450F). 1.2.5 sums are kept as a fallback (`VER=1.2.5`).
- `fetch.sh`: downloads from musl.libc.org, verifies sha256+sha512+GPG, extracts to `$BUILD/userspace/musl/src`
  (what `build.sh` expects), applies `patches/*.patch`. Tarballs are never committed.
- `check-abi.sh <ax/syscall.h>`: host check that musl's x86_64 syscall numbers and register convention equal Axiovarn's ABI.

## Arch layer: what differs from stock musl x86_64
Nothing, for now. Axiovarn's ABI (kernel/include/ax/syscall.h) is Linux x86-64: `syscall`, rax=nr,
args rdi rsi rdx r10 r8 r9, -errno in [-4095,-1], rcx/r11 clobbered. musl's `arch/x86_64/syscall_arch.h` already
does exactly that, so no `syscall_arch.h` override and the patch set is empty (`patches/` has only .gitkeep).
Patches will be added only when a real need shows up (e.g. native syscalls above 4096, or removing unused Linux syscalls).

## License
musl is MIT (COPYRIGHT in the tarball; some files carry other permissive notices, e.g. BSD/ISC-style in
`src/regex`, `src/math`, `crt`). Compatible with the GPLv3 kernel / LGPLv3 library plan. Detailed audit: W04 (userspace/LICENSES.md).
