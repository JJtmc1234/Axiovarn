<!-- SPDX-License-Identifier: MIT -->
# 04 Installer authorization model

Status: design + host-tested prototype (`tools/installer/authparse.py`, tests in
`tests/installer/unit/test_authparse.py`). Nothing here has been run against a real disk or in QEMU.
INV ids are owned by W01; the AUTH-nn ids below are local and get mapped to INV-nn in 99-traceability.

## Principles
- Nothing destructive happens without authorization for that exact operation on that exact device.
- Devices are identified by by-id name plus serial. Kernel names (nvme0n1, sda, ...) are refused, because they swap between boots.
- No default answer exists. Enter, `y`, `yes`, wrong case and trailing whitespace all refuse.
- No account, network or telemetry is involved (PHILOSOPHY.md). The owner may override a secure default, but only by typing a longer, explicit phrase.

## Operations
`create-table`, `create-partition`, `delete-partition`, `resize-partition`, `format`, `write-bootloader`, `wipe-device`, `restore-table`, `set-boot-order`, `unprotect`.
Destructive set: all except `create-partition` and `write-bootloader`. Each gets its own authorization; one confirmation never covers a different operation or device.
There is no "all" and no wildcard.

## Interactive confirmation
Installer shows the dry-run diff for the operation, then the user must type exactly one line:

    <OP-UPPERCASE> <by-id> <serial>        e.g. FORMAT nvme-Foo_Bar-SERIAL123 SERIAL123

Whole-line, case-sensitive match. The device id and serial shown come from the plan, not from user input.
Protected devices (W03 list, matched on serial only, never on by-id alone) get NO override phrase: any authorization naming a protected serial is refused (INV-03). The owner must first run the separate `unprotect` operation (explicit, logged, typed `UNPROTECT <by-id> <serial>`, interactive only, INV-13), after which the normal typed confirmation can target the device.
`set-boot-order` always prompts (INV-30). `unprotect` and `set-boot-order` are interactive only and are refused by `parse_unattended`.
Partition-level never-touch classes come from W03's detection and are enforced by the plan and write guard, not by this module.

## restore-table (W12 recovery)
Restoring a partition table from a backup is its own operation, bound to the digest of the backup manifest (sha256 of the manifest JSON as computed by W12's ptbackup). Typed line: `RESTORE-TABLE <by-id> <serial> <manifest-digest>`. Tokens bind (op, by-id, serial, plan hash, manifest digest): a restore token cannot authorize `create-table` or `wipe-device` and vice versa; a restore without a digest, or any other op with one, is refused. It is destructive but not interactive only (unattended recovery needs it): unattended requires `--authorize-op=restore-table --manifest-digest=<hex>` with the exact device flags. `apply_driver` drives it: plan op `restore-table` (W05, backup digest + five GPT regions), typed line or unattended `--manifest-digest`, token bound to the digest, then W12's `ptbackup.restore` builds the one guard (allow-list = the manifest's GPT regions only) and consumes the token; needs `--backup-dir` and `--journal` (a file outside the image). The driver also checks the plan's digest and regions against the manifest (defence in depth; ptbackup and the token binding refuse the same cases independently). Tests: `tests/installer/unit/test_apply_driver_restore.py` (8, host-tested).

## Per-item overrides (INV-13, INV-24)
An owner override of a named protection (e.g. `bitlocker`, `luks`, foreign partition) applies to exactly one partition. Typed line:

    OVERRIDE <protection> <by-id> <serial> <partition-id>

There is no blanket form: partition id must be a concrete id (`*`, `all`, spaces, newlines refused). It needs the INV-09 identity (full by-id plus serial), is interactive only, is never implied by a mode or flag, and never covers a protected device (device-level check refuses first). `TokenRegistry.issue_override` issues a single-use token scoped to (protection, partition, device, serial, plan hash); it cannot be used as an operation token and vice versa. Showing overrides in the plan and log is W05/W13's job.

Consequence (explicit, for W11 and W13): overrides are interactive only, so an unattended run can never delete or modify a foreign partition. INV-10 unattended destruction applies only to targets the plan owns. This is stricter than INV-13 on purpose; W11 should test that `--unattended` plus any override flag is refused.

## Fail closed on the protected list (INV-57)
Every apply-side call (`check_typed`, `check_override_typed`, `parse_unattended`, `TokenRegistry.issue*`) takes `protected_serials`. `None` (list not supplied) refuses; an explicit empty tuple means "list supplied and empty". Dry run only warns: `dry_run_warnings(None)`.

## Unattended mode
Requires all of: `--unattended`, `--authorize-device=<exact by-id>`, `--authorize-serial=<serial>`, `--plan-hash=<64 hex, or sha256:<64 hex>>`, and one or more `--authorize-op=<op>`.
Missing any one refuses. Not accepted: `--yes`, wildcards, `all`, duplicate device/serial/hash flags, environment variables or config files supplying defaults, kernel names, protected devices.
The plan hash binds the authorization to the dry-run output (W05), so apply equals what was reviewed.

## Token lifecycle
After a confirmation passes, the authorizer issues a token for (op, device id, serial, plan hash).
1. Random 128-bit handle, held only in the issuing process memory. Not derived from secrets, never written to disk, logs show at most a short prefix.
2. TTL default and max 600 s (10 minutes, INV-12; unattended tokens also die with the run). Expired tokens refuse.
3. Single use. A token is destroyed on first consume attempt, matching or not.
4. Consumed by the write guard (W08) immediately before the operation, which re-checks the device serial (TOCTOU, W11).
5. Plan change, restart, or abort revokes all tokens.

## Testable statements (for W10, W11, W15)
| ID | Statement | Prototype test |
|---|---|---|
| AUTH-01 | Exact typed line for op+id+serial is accepted | test_typed_ok |
| AUTH-02 | Empty, `y`, `yes`, None, wrong case, trailing space, wrong serial, missing serial, wrong op all refuse | test_typed_refusals |
| AUTH-03 | Kernel device names are refused as device ids | test_kernel_names_rejected |
| AUTH-04 | Protected serial is refused (even via another by-id alias); only `unprotect` can name it | test_protected_refused_unprotect_separate |
| AUTH-14 | Apply refuses when the protected list is not supplied; dry run warns | test_fail_closed_without_protected_list |
| AUTH-15 | Override is per partition and per named protection; blanket, other partition, other protection, protected device, bad ids refuse | test_override_per_item |
| AUTH-16 | Override token is scoped to one item, single use, not an operation token | test_override_token_scope |
| AUTH-12 | set-boot-order and unprotect are refused unattended | test_interactive_only_ops |
| AUTH-13 | EOF, closed stream, empty line mean no; CRLF refuses | test_eof_closed_stdin_is_no |
| AUTH-05 | Unattended with all required flags is accepted | test_unattended_ok |
| AUTH-06 | Unattended missing any one required flag refuses | test_unattended_missing_each |
| AUTH-07 | Unattended rejects `all`, `*`, `--yes`, duplicate flags, bad hash, protected device | test_unattended_rejects |
| AUTH-08 | Token is single use, even after a mismatch | test_token_lifecycle |
| AUTH-09 | Expired token refuses | test_token_lifecycle |
| AUTH-10 | Token for another op, device, serial or stale plan hash refuses | test_token_lifecycle |
| AUTH-11 | revoke_all invalidates outstanding tokens; ttl above max cannot be issued | test_token_lifecycle |

## Mapping to W01 invariants (00-overview.md, commit 1a9facb3 on agent/L09-W01)
| INV | AUTH | Notes |
|---|---|---|
| INV-07 | AUTH-01, AUTH-10 | token binds device identity, op class, plan hash |
| INV-08 | AUTH-02, AUTH-13 | read_confirmation maps EOF/closed stream to None; timeout is the prompt layer's (W13) job, pass None |
| INV-09 | AUTH-01, AUTH-02 | stricter than INV-09: full serial and by-id are required, no "last N characters" |
| INV-10 | AUTH-05, AUTH-06, AUTH-07 | no env/config defaults; parse_unattended reads only argv |
| INV-11 | AUTH-10 | token binds the plan hash; W05 confirms the hash covers the "before" snapshot and device serial/by_id, so disk-state change changes the hash |
| INV-03 | AUTH-04 | protected serials refused |
| INV-13 | AUTH-04, AUTH-15, AUTH-16 | per-item override, never blanket, never on protected device |
| INV-57 | AUTH-14 | fail closed when protected list missing |
| INV-30 | AUTH-12 | boot order always prompts |
| INV-12 | AUTH-08, AUTH-09, AUTH-11 | default and max 600 s, single use, memory only |

## Prototype interface
Python 3 stdlib, no CLI yet. Import `authparse`. All refusals raise `AuthError` with a user-safe message; success returns True (or a dict for `parse_unattended`).
`read_confirmation(stream)`, `check_typed(line, op, dev_id, serial, protected_serials)`, `check_override_typed(...)`, `parse_unattended(argv, protected_serials)`, `TokenRegistry.issue/consume/revoke_all`.
The prototype never opens any path under /dev.

## Write-time enforcement (W08)
W08's guard has `wg_set_precheck(g, fn, ctx)`: fn runs before every write after the range check (not for out-of-range writes, so tokens are not burned by denied writes). Put `TokenRegistry.consume` and the device serial re-read in that callback (TOCTOU). Plan hash input is W05's: SHA-256 of canonical plan JSON minus "approval"; `sha256:` prefix accepted.

## Protected list rules (shared with W05 and W08)
`authparse.protected_set` and `apply_driver.read_protected_list` follow the shared vectors in `tests/installer/vectors/protected-list.json` (consumed by `tests/installer/unit/test_protected_vectors_w04.py`). The file is parsed by W05's `plan.load_protected_file`; only an explicit `!none` line means nothing is protected (`NO_PROTECTED`); empty, unreadable, comment-only, mixed or over-limit files, an empty list, a str, None or bad elements are refused. Matching is exact equality. The `!` rule (any `!` line other than exact `!none` refuses the whole list) was settled by L09 and now matches W05's vectors with no divergence.

## apply_driver (INV-57 end to end)
`tools/installer/apply_driver.py {authorize,apply}` chains: by-id resolution (image files only, never /dev, no kernel names, sidecar serial must match) -> strict protected list -> `plan.check_apply` (hash and live before-state) -> authparse (typed confirmations per operation class, per-partition overrides, or unattended flags; tokens issued and consumed in process) -> W08 write guard built from `wguard.c` (same list file, refuses a protected device, allow-list = plan write ranges, TOCTOU precheck re-checks identity and serial) -> audit log. `--dry-run` writes nothing and reports the image sha256 before and after. Tokens live only in one process (INV-12), so `authorize` writes nothing and prints no token; `apply` re-checks the confirmations. Exit 0 ok, 3 refused (JSON `{"refused":CODE}`), 2 usage. Hostile or malformed plan files (empty, junk, `[]`, `null`, deeply nested, wrong types, over the 256 KiB plan size cap, which is checked before the file is read) are refused with code `PLAN`, never a traceback; any other unexpected error is refused with code `INTERNAL` (fail closed). The guard library is rebuilt from `wguard.c` on every run; tests may set `APPLY_DRIVER_GUARD_CACHE=<dir>` to reuse a build keyed by the source hash. Apply writes only a marker sector at the start of each planned data range; writing a real GPT or filesystem is NOT implemented. Tests: `tests/installer/unit/test_apply_driver.py` (host-tested, fake images, including no list, missing/unreadable/empty/contradictory list, protected device on the list, stale hash and disk state, no default-yes, unattended rules). A mutation (a failed list read becoming an empty list) makes the list test fail.

## Not covered yet
Restore via apply_driver; a real GPT/filesystem writer; override flow through the CLI is only covered for the unattended refusal, not an interactive happy path; no QEMU run.
