<!-- SPDX-License-Identifier: MIT -->
# Third-party components

Archie keeps this list. Leads send entries with name, exact version, source URL, sha256 and license.

| Component | Version | License | Where | Notes |
|---|---|---|---|---|
| Limine boot protocol header | see third_party/limine-protocol | upstream license, see its LICENSE | third_party/limine-protocol | Notice kept |
| musl libc | 1.2.6 (pinned, pending import) | MIT | userspace, not yet on main | sha256 to be recorded by L05 |
| dash | pending | BSD and GPL parts, check mksignames | userspace, not yet on main | L05 avoids GPL generated files |
| toybox | pending | 0BSD | userspace, not yet on main | L05 |
| ter-116n 8x16 bitmap font data (Dimitar Toshkov Zhekov), converted to a C table | 4.49.1-8 (Arch package) | OFL-1.1 | kernel/console/font8x16.c; notices in kernel/console/OFL.txt and kernel/console/FONT-LICENSE.md | sha256 of the source PSF in FONT-LICENSE.md. The font declares a Reserved Font Name, so the derived data is not called by that name. LICENSES/ has no OFL-1.1 text yet (JJ to confirm) |

## Host-only tools used by Axiovarn tooling (not bundled)
- openssl CLI (Apache-2.0 for OpenSSL 3.x): used by tools/ax (`axtrust`) for Ed25519 signatures on the build host. Not shipped in any image.

## SPDX sweep (T027): files without a header
Source: `spdx-add.py --dry-run` run per top-level dir on main fe416cfa (2026-11-28), plus the root files. It listed 197 distinct paths as SKIP or UNCLEAR (`git ls-files` shows 702 files on main). Of the 197, 183 have no `SPDX-License-Identifier` in their first 5 lines (106 under `agents/`, 77 elsewhere) and 14 already carry one (listed at the end). Rules: any doc inside `kernel/` is MIT; `kernel/**/Makefile.inc` and `kernel/**/Kconfig` are GPL-3.0-only; host test glue under `kernel/fs` (e.g. `host.mk`) is MIT; build glue and tests under `tests/` are MIT. Files covered by these rules are being tagged, not listed below.

| Path or group | Files | Reason | Who decides |
|---|---|---|---|
| `kernel/include/ax/syscall.h`, `abi_types.h`, `errno_internal.h` | 3 | ABI headers. License decision pending (T026). The syscall exception text is only a draft: `LICENSES/Axiovarn-syscall-exception-DRAFT.txt`. | JJ and Atlas |
| `kernel/include/ax/limine.h` | 1 | Imported, 0BSD, upstream copyright notice kept. Already has `SPDX-License-Identifier: 0BSD`. | none (done) |
| `third_party/limine-protocol/{LICENSE,PROTOCOL.md,README.md}` | 3 | Imported upstream files, no header added. | none (upstream) |
| `configs/*_defconfig`, `boot/limine.conf` | 5 | Config data read by tools or the bootloader. By ruling no header. | Archie (ruled) |
| `tests/boot/cases/*.case`, `tests/boot/cases/fixtures/*.case`, `tests/boot/parse_fixtures/*.log`, `tests/ax/fixtures/w14/*` | 15 | Test fixtures parsed by harnesses. A comment line could change parsing, not checked. | L08 (boot tests), L15 (ax fixtures) with Archie |
| 11 `.gitignore` files (10 in subdirs plus the root one), `tests/ax/fixtures/.gitkeep` | 12 | No meaningful license content. | Archie |
| `userspace/tests/toybox-syscalls.txt`, `userspace/tools/{applets.list,toybox.config,toybox.pin}` | 4 | Data and pinned toybox config, no comment syntax verified. | L05 |
| `userspace/musl/`, `userspace/rootfs/`, `userspace/shell/` | 37 (13 already tagged, 24 not) | The helper skips these dirs whole (upstream notices, checksums, signing key, imported `COPYING.dash`, `etc-skel` data). Some are our own text (`TOOLCHAIN.md`, `layout.manifest`, `notices/SOURCES`), some are third-party (`musl-signing-key.asc`, `musl-*.sums`, `*.asc`, `COPYING.dash`, `toybox-LICENSE`, `musl-COPYRIGHT`). Needs a per-file call. | L05 |
| `userspace/upstream-drafts/musl-crypt_md5-COPYRIGHT.md` | 1 | Draft about a third-party notice (musl `crypt_md5.c`). Not sent anywhere. | JJ via Archie |
| `.mailmap` | 1 | Git author map, data. No header. | Archie |
| `docs/DONE.md` | 1 | Appended by `scripts/todo-prune.sh`; by ruling no header. | Archie (ruled) |
| `TODO.md`, `QUESTIONS.md`, `CLAUDE.md` | 3 | Record or instruction files, by ruling no header. | Archie (ruled) |
| `LICENSE`, `LICENSES/*` | 5 | License texts. No header. `LICENSES/` holds GPL-3.0-only, LGPL-3.0-only, MIT and the DRAFT exception. | JJ |
| `agents/` | 106 | Per-agent STATE and HANDOFF records, by ruling no header. | Archie (ruled) |

`kernel/console/font8x16.c` (OFL-1.1 data, owner L03) is listed in the table above, not as a source-header file.

Already tagged but still SKIPped by the helper (not gaps, 14 files): `kernel/include/ax/limine.h` (0BSD) and 13 under `userspace/{musl,rootfs,shell}/` (`musl/{build.sh,check-abi.sh,fetch.sh,README.md}`, `rootfs/{build.sh,mkrootfs.py,verify.sh,notices/gen-notices.py}`, `shell/{build.sh,fetch.sh,README.md,signames.c,test-host.sh}`).

Counts in this table are from the dry run and `git ls-files` on that commit and drift as main moves; rerun the helper before relying on them.
