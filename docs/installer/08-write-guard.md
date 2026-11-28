<!-- SPDX-License-Identifier: MIT -->
# 08 Write guard (T015, L09-W08)

Status: design plus a host-tested C prototype. Nothing here was run in QEMU.
Invariant IDs (INV-nn) are owned by W01 (docs/installer/00-overview.md on branch agent/L09-W01).

## Mapping to W01 invariants
| Tag | INV | Status |
|---|---|---|
| G1, G2, G3, G6 | INV-19, INV-20 | implemented, host-tested |
| G4 + `wg_set_align` | INV-21 | implemented (overflow; optional alignment, power of two >= 512, else `WG_E_ALIGN`); 512e not specially modelled |
| G5 + `wg_set_context` | INV-22 (partial) | audit-before-write, fail-closed, device id and plan hash in every line; a denial does not itself abort the install (caller must) |
| `wg_set_protected` / `wg_load_protected_file` | INV-57, INV-03 | `wg_seal` fails (`WG_E_NOPROTLIST`) unless a protected-serials list was supplied (an explicit empty list counts; an unreadable file, overlong line or >64 entries does not) and a device id was set; it fails with `WG_E_PROTECTED` if the device id is on the list. Both denials are audited. Unsealed guards deny every write (G1), so no write can happen without a passing arm step. The guard cannot verify the list is the authoritative one; that is the caller's job (W05 `check_apply`) |
| `wg_set_precheck` | INV-04, INV-07 | hook runs before every write; W04 plugs token consume and serial re-read here |
| G7, G8 | INV-05 (partial), INV-04, INV-56 | refuses links/devices; before every write the guard lstat()s the canonical path recorded at open and compares dev+inode, and fstat()s the fd; mismatch or symlink at the path denies with `file-swapped`. Identity here is dev+inode, not serial |
| not covered | INV-01, INV-03, INV-16 | one guard per device, so the caller must create guards only for authorized devices with ranges derived from the plan; the guard cannot check that itself |

## Purpose
Every installer write to a disk goes through one wrapper. The wrapper refuses anything the plan did not explicitly allow, so a bug elsewhere in the installer cannot touch a foreign partition or the wrong disk.

## Properties (to be bound to INV ids by W01/W15)
| Tag | Property |
|---|---|
| G1 | Default deny: no write succeeds until an allow-list is sealed. |
| G2 | A write succeeds only if every byte lies inside ONE allowed range. Straddling an edge, or two adjacent ranges, is denied (INV-20, TST-184). The plan layer coalesces ranges it wants treated as one. |
| G3 | The allow-list is frozen by `wg_seal()`; nothing can widen it afterwards. |
| G4 | Range arithmetic is overflow-safe; zero length and writes past image size are rejected. The image is never extended. |
| G5 | Every decision (allow and deny) is written to the audit log before the write is performed. If the log write fails the write is refused (fail closed). |
| G6 | The wrapper owns the fd; callers cannot reach it, so there is no bypass through the API. |
| G7 | Target must be a regular file opened with O_NOFOLLOW; non-regular files and `/dev/*` paths are refused. The prototype has no override. |
| G8 | Before each write both the fd (fstat) and the recorded canonical path (lstat) must still match the authorized dev+inode. A rename-swap, symlink at the path, or unlink is denied with reason `file-swapped` (INV-04, INV-56). Residual: a swap between the check and the write is a race the guard cannot close; the write still goes to the original inode via the fd, never to the replacement. |

## API (tools/installer/wguard/wguard.h, LGPL-3.0-only)
`wg_open(path, audit_fd, &err)`, `wg_allow(g, off, len, label)`, `wg_seal(g)`, `wg_pwrite`, `wg_zero`, `wg_pread`, `wg_sync`, `wg_size`, `wg_close`. Errors are negative `enum wg_err`.
Typical flow: open, add one range per partition the plan creates (labels like `esp`, `root`), seal, then write. Ranges come from the plan (W05); the plan hash binding (W05/W04) decides what is allowed, the guard only enforces it.

## Lease terminology
A "lease" (W07) is an allow-list range here: `wg_allow(g, start, len, label)` per partition the plan creates, then `wg_seal`. mkfs and mount helpers must write only through `wg_pwrite`. Edge tests (start-1 and end denied, start and end-1 allowed, straddle denied, bytes outside untouched) are in the guard test.

## Running mkfs and other tools (INV-19)
Stock tools such as mke2fs and mkfs.fat open the target themselves, bypassing the guard, so they must never be pointed at the real target. Policy: build the filesystem in a scratch image of exactly the partition size, verify it, then place it with `wg_copy_from_file(g, scratch, part_start, part_len)`. The guard deliberately does not hand out its fd to external tools.

## Test-only backend and flush barrier
`wg_set_backend` replaces pread/pwrite/fsync beneath the guard so a fault layer (volatile cache, reordering between barriers, torn writes) can sit under it. The allow-list, audit and precheck still run first. `wg_sync` is the barrier: it is audited and calls the backend fsync. Production builds must not set a backend (W11/W15 can grep for it).

## Build rules and API version
Always build from the in-repo sources with `-Wall -Wextra -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -Werror=int-conversion` and the header next to `wguard.c` (`-I tools/installer/wguard`); `tests/installer/wguard/build-and-run.sh [vectors.json]` does exactly that (add `WG_SAN=1` for ASan+UBSan), with `ulimit -c 0` and scratch under `~/.cache/axiovarn/L09-W08`. `WG_API_VERSION` in the header must equal `wg_api_version()` from the library: C callers get this through the `wg_open` macro (returns `WG_E_VERSION` on mismatch), tests also compare it at start, and ctypes callers must compare `wg_api_version()` to the value they were written for. A mismatched header/source pair (for example a copied test using a different wguard.h) must fail with that error or at link time, never by silently mis-declaring a pointer-returning function.

## Path rule
`wg_open` accepts only an absolute, already-canonical path (no symlinked parent directories, no relative path); anything else returns `WG_E_NOTREG`. The final component is also O_NOFOLLOW.

## Arming (INV-57)
A list file must contain at least one serial, or the single line `!none` to state deliberately that nothing is protected. An empty, comment-only or truncated file is an error, so a missing or damaged file can never become an empty list; mixing `!none` with serials is also an error. In code, `wg_set_protected(g, serials, n)` requires n >= 1 and refuses an empty array; the only in-code way to say "nothing is protected" is `wg_set_protected_none(g)`, which the driver must call deliberately and never as a fallback after a failed read.

### Protected list file format (exact, project rule)
- Plain UTF-8/ASCII text, regular file (symlinks are followed, the target must be a regular file), read once at arm time.
- One serial per line. Leading and trailing spaces, tabs and CR are trimmed. Case-sensitive exact match against the device id given to `wg_set_context`.
- Blank lines and lines whose first non-blank character is `#` are ignored.
- Any line whose first non-blank character is `!` other than the exact line `!none` is a syntax error and the whole list is refused (`!none2`, `!NONE`, `! none`, `!S1`).
- The line `!none` (exactly, after trimming) declares a deliberately empty list. It is valid only if the file has no serials; `!none` together with serials is an error.
- Error (`WG_E_NOPROTLIST`, guard stays disarmed, earlier list discarded): file missing or unreadable, not a regular file, zero serials and no `!none`, a line of 255 characters or more, a serial of 96 characters or more, or more than 64 serials.
- Example:
  ```
  # protected disks (other OS)
  S7EXAMPLE0000000
  ```
- Identify disks by serial, never by kernel name (nvmeXn1). Matching is on the id string only; the caller must derive the id from the device, not from the path.

### Overlaps
`wg_allow` is strict: any overlap with an existing range, even with the same label, returns `WG_E_OVERLAP`. Adjacent ranges are allowed. The plan layer must coalesce before calling (W05).

Order: `wg_open`, `wg_set_context(device_id, plan_hash)`, `wg_load_protected_file` (or `wg_set_protected`), `wg_allow` per planned range, `wg_seal`. If the list is missing or unreadable the apply path must stop before any guard is created; the guard additionally refuses to seal as a second line. Dry run never needs a guard (it performs no writes).

## Write results and short writes
A pre-write `allow` record means only "permitted". After the I/O the guard writes a second record: `{"op":"write-result"|"zero-result"|"copy-result","off","len","written","status":"ok"|"partial"|"failed"}`. `wg_pwrite` retries short writes and EINTR until all bytes land, so a return value equal to n means all n bytes were written; any failure returns `WG_E_IO` and the result record gives the exact `written` count (the bytes that landed, which recovery needs). If the result record itself cannot be written, the call returns `WG_E_AUDIT` and the caller must treat the range as possibly written. Short counts are never returned as success.

## Audit log
JSON Lines, one object per decision, written to a caller-supplied append-only fd:
`{"seq":3,"op":"write","off":4096,"len":8192,"decision":"deny","reason":"not-in-allow-list","range":""}`
Ops: open, allow, seal, read, write, zero, close. Reasons on deny: not-sealed, bad-range, file-swapped, not-in-allow-list. Reads are allowed and logged. The log contains paths only, no content.

## Limits and open points
- Image files only. A real-device mode is deliberately absent. If the real installer needs one, it needs a separate review and an explicit JJ-approved authorization path (W04), identified by serial/by-id, never by nvmeXn1 name.
- Authorization (who may seal) is not enforced here; the caller must check W04's token before `wg_seal`.
- Reads are not restricted. Metadata leaks are out of scope.
- Allow-list is a linear array; fine for tens of ranges, not thousands.
- Same-process threat model only: a malicious process that opens the image itself bypasses the guard. Defense there is OS permissions and the no-real-device rule.
- Trim/discard, fallocate and mmap are not exposed. Adding them requires the same check path.

## Evidence
Host-tested: `tests/installer/wguard/test_wguard.c` (MIT), 30+ checks, build and run:
`cc -Wall -Wextra -o t tools/installer/wguard/wguard.c tests/installer/wguard/test_wguard.c && TMPDIR=<scratch dir> ./t`
Covers default deny, edge bytes, adjacent ranges, overflow, no-extend, sealing, symlink and /dev refusal, unlink after open, unwritable audit log, data untouched in denied regions.
Not covered: concurrency, large files, kernel block layer.
