<!-- SPDX-License-Identifier: MIT -->
# ax trust, keys and signatures (DRAFT 8)

Owner: L12-W04. Status: draft 8, in review. Items marked TODO are open.
Evidence label: the signing and verifying flow in section 2 was host-tested with Python 3.14 stdlib plus OpenSSL 3.6.5 (sign, verify, tampered file rejected). Nothing else here has been run yet.

## 1. Signature scheme (decision)

**Ed25519 (PureEdDSA, RFC 8032), via the `openssl` CLI.** Hashing is SHA-256 via Python `hashlib`.

- Stdlib Python has no asymmetric crypto, so host tools shell out to `openssl pkeyutl`. Ed25519 needs OpenSSL 1.1.1 or newer for `-rawin`. 3.x is fine.
- Commands:
  - Generate: `openssl genpkey -algorithm ed25519 -out key.pem`
  - Public key: `openssl pkey -in key.pem -pubout -out key.pub`
  - Sign: `openssl pkeyutl -sign -inkey key.pem -rawin -in STATEMENT -out SIG`
  - Verify: `openssl pkeyutl -verify -pubin -inkey key.pub -rawin -in STATEMENT -sigfile SIG` (exit 0 = good, 1 = bad)
- Ed25519 `-rawin` loads its whole input in memory (one shot). So **we never sign archives directly**. We sign a small *statement* that contains the file's SHA-256 (section 2). Memory stays bounded for any package size.
- Keys and signatures are fixed size: 32-byte public key, 64-byte signature.
- The `alg` is implied by `axsig 1`. Future versions (`axsig 2`) may add algorithms. TODO: decide whether to reserve a post-quantum scheme. Not tested, so not claimed.
- Later, ax on Axiovarn itself may not have `openssl`. TODO: a pure-Python RFC 8032 verifier (hashlib sha512 only, roughly 60 lines) as a fallback. Not written.

## 2. Signature file (`.sig`)

Detached, plain text, LF line endings, next to the signed file, named `<file>.sig` (REPOSITORY.md decides names, 2026-11-28): `INDEX.sig` signs `INDEX`, `INDEX.meta.sig` signs `INDEX.meta`, `<name>-<version>-<arch>.axpkg.sig` signs a package. Each `.sig` covers exactly one file; `file:` must equal the signed file's base name.

```
axsig 1
file: pkg-1.0-x86_64.axpkg
size: 5000
sha256: <64 hex chars>
signer: <keyid>
signature: <base64 of 64 byte Ed25519 signature>
```

- **Signed bytes** = every byte of the file before the final line starting with `signature: ` (including the last LF).
- **keyid** = lowercase hex SHA-256 of the 32-byte raw public key (64 hex chars). Short form for display: first 16 hex chars.
- Raw key from an OpenSSL SPKI DER public key: the DER is 44 bytes, the first 12 are the fixed prefix `302a300506032b6570032100`, the last 32 are the raw key. Tools must check the prefix and length.
- Strict parsing (axsig 1): exactly the five fields above in that order, no duplicates, no unknown fields, `size` in canonical decimal (no leading zeros), final line is `signature: `, UTF-8, LF only. Verifiers reject anything else. (axrepo at 63508152 is lenient here: it ignores duplicate or unknown fields. Harmless for security because all bytes are signed, but it should reject so every tool agrees.)
- TODO: optional `created:` timestamp line. Open question for W03: does a package signature need it, or does the signed index carry timestamps?

**Verification flow (one signature):**
1. Read the `.sig`. Split at the last `signature: ` line. Base64-decode strictly. Reject if not 64 bytes.
2. Stream the target file. Compare size and SHA-256 with the statement. Mismatch means FAIL.
3. Look up `signer` in the keyring (section 3). Check `revoked/<keyid>.rev` first: if present, FAIL regardless of anything else. Then `trusted/<keyid>.pub`: not found, not allowed for this repo, or expired means FAIL. The loaded key's computed keyid must equal `signer` (a mis-named file is an error). Unknown signer is an error that names the 16-char short id and says how to import it.
4. Write statement bytes, signature bytes and the public key PEM to temp files in a private dir, run `openssl pkeyutl -verify`. Non-zero exit means FAIL.
5. Any error running openssl is FAIL, never "skip".

## 3. Keys and keyring

```
/etc/ax/keys/trusted/<keyid>.pub    public key, PEM
/etc/ax/keys/trusted/<keyid>.meta   text: name, role, created, expires, note
/etc/ax/keys/revoked/<keyid>.rev    revocation record (section 6)
```

(Paths confirmed by DESIGN.md 5. Private keys never live in the keyring.)

Roles:
- `repo`: signs a repo's index. Required for any signed repo.
- `packager`: signs individual packages. Optional.
- `root`: Multiverse offline key. Signs the `repo` keys of core, extra and testing and revocation lists. Shipped on install media and in an `axiovarn-keyring` package. TODO: key ceremony and fingerprint publication need JJ's authorization (CLAUDE.md: no publishing without JJ).

**Official keys.** A key is *official* when its `.meta` contains `official: yes`. Only the `axiovarn-keyring` package (and install media) installs such keys; `ax key import` never sets the flag, so a user-imported or third-party key can never become official. A source is official when the key that signed its verified `INDEX` is official. Official means core, extra and testing; the repo name in a config file proves nothing.

**Reserved `ax-` prefix** (FORMAT.md 2.2): package names starting with `ax-` are allowed only from official sources. The check lives in `axtrust.check_reserved_prefix(name, index_signer, keyring)`, which the planner calls for every package at plan time, after the index is verified. It fails with `E_TRUST`, also at `hash-only` (no verified signer means not official).

*Override* (L12 ruling, flag name agreed with W03's REPOSITORY.md): `--allow-reserved-names`, for one run. Same rules as 4.1: never default, never from config, typed on the command line, loud warning on every use plus a terminal confirmation, listed in the transaction plan, logged as `trust.override` with `flag = "--allow-reserved-names"`, `reason = "reserved-prefix"` and `pkg`. It never overrides a local revocation or the SHA-256 and size check. `check_reserved_prefix(..., override=True)` returns True when the override was actually needed, so the caller knows to warn and log.

Key rotation: the new key is cross-signed by the old one (a `.sig` over the new `.pub`). Old keys stay trusted for verifying old packages until marked expired.

## 4. Trust levels (per repo, configurable)

A repo file `/etc/ax/repos.d/<name>.conf` has `repo.trust = <level>` and optional `repo.keys = <keyid>,...` to pin allowed signer keys for that repo (syntax: DESIGN.md 5.3, dotted `key = value`; W03's REPOSITORY.md owns the rest of the file).

| level | index signature | package signature | signer key must be |
|---|---|---|---|
| `strict` | required | required | in the repo's pinned `keys` |
| `signed` (default) | required | checked if present | in keyring, trusted |
| `hash-only` | not checked | not checked | n/a. Package SHA-256 from the index is still verified. Needs `repo.allow_unsigned = true` in the repo file and warns on every run. |

- Official repos core, extra, testing ship with `strict` (core) and `signed` (extra, testing). (confirmed by L12.)
- Third-party repos default to `signed` and require the user to import the repo key first: `ax key import FILE` shows name and full fingerprint and asks for confirmation. No silent trust-on-first-use.
- The owner can always lower the level (philosophy: nothing is locked). The change is logged (JSONL, LOGGING.md).
- `hash-only` still protects against corruption, not against an attacker.

### 4.1 Per-run override (decided by L12, following PHILOSOPHY.md)

The owner may skip verification for one run with `--no-verify` (or `--trust-level hash-only`). Rules:
- Never the default and never implied by config. It must be typed on that command line.
- Loud: a warning on stderr on every use and a confirmation prompt on a terminal (`--yes` does not suppress the warning).
- Logged as its own JSONL event (event `trust.override`, LOGGING.md) with the repo, the level that was overridden and the user.
- Listed in the transaction plan (TRANSACTIONS.md): the plan shows "verification disabled for this run" before the user confirms.
- It never skips the SHA-256 and size check of the archive against the index, and never overrides a *local revocation* (section 6). The owner removes a revocation explicitly with `ax key unrevoke`.

## 5. What is signed (chain)

root key → signs repo key → repo key signs `index` → index lists each package's SHA-256 and size → package archive. A signed index authenticates every package via its hash. A packager signature is an extra layer. Third-party repos may omit the root and pin the repo key directly.

Index replay protection: `INDEX.meta` (REPOSITORY.md 6) carries `Serial` (monotonic) and `Expires` (UTC). `INDEX.meta` is signed by `INDEX.meta.sig`, so these are authenticated. ax stores the highest `Serial` seen per source (`/var/lib/ax/state/<repo>.<channel>`, REPOSITORY.md) and refuses a lower one with `E_TRUST` (rollback or freeze attack); the owner can override explicitly (`ax repo reset-serial`, logged). `Expires` follows REPOSITORY's `on_expired = warn | fail`. Default `warn` at every level so an offline machine is never bricked; a `strict` source may set `fail`. `INDEX` itself is bound to `INDEX.meta` through `INDEX-SHA256` (REPOSITORY.md), so verify `INDEX.meta.sig` first, then the hash, and `INDEX.sig` as defence in depth.

## 6. Revocation

- **Local**: `ax key revoke <keyid>` moves the key to `revoked/` (file `<keyid>.rev`, text: date, reason). Immediate, logged, wins over everything. Only `ax key unrevoke` (owner, logged) undoes it. `--no-verify` does not override it.
- **Distributed**: a per-source list `REVOKED` plus `REVOKED.sig`, stored in the `<arch>` directory beside `INDEX` and `INDEX.meta` (agreed with W03, REPOSITORY.md draft 3b e1129bf2). `INDEX.meta` carries an optional `Revoked-Serial`: equal to the stored serial means skip fetching `REVOKED`; greater means fetch it and **fail the update** (`E_TRUST`) if no valid list with at least that serial can be obtained. A cached list must never disappear or be replaced by a lower serial (`E_TRUST`).
- `REVOKED` format (plain text, LF):
  ```
  axrevoked 1
  Serial: 3
  Date: 2026-11-28T12:00:00Z
  <keyid 64 hex> <YYYY-MM-DD> <reason, rest of line>
  ```
  Header lines first, then a blank line, then one entry per line. Unknown lines are an error (fail closed). `Serial` only increases; a lower serial is rejected like an index rollback.
- Who may sign `REVOKED`: a `root` key, or the revoked key itself (self-revocation). A repo key can revoke only itself. A root key can revoke any key listed for that repo.
- Effect: a revoked signer fails verification, including for packages already downloaded (`ax verify` re-checks installed packages' recorded signer). ax merges the distributed list into `revoked/` on fetch (logged).
- Signatures made before the revocation date: we cannot prove when a signature was made without a trusted timestamp. Rule: **treat all signatures by a revoked key as untrusted** and require re-signing. The `Date` in the list is informational. TODO: a `compromised-since` field if a trusted timestamp mechanism is added.

## 7. Threat model (draft)

| threat | mitigation |
|---|---|
| Tampered package or index in transit or on a mirror | SHA-256 plus signature; mirrors are untrusted by design |
| Compromised mirror serves old index (rollback or freeze) | `Serial` and `Expires` in signed `INDEX.meta` (section 5) |
| Stolen repo signing key | revocation, root-signed key chain, root key kept offline |
| Malicious third-party repo | per-repo trust and pinned keys; a third-party key cannot sign for core/extra/testing because signer must be pinned per repo |
| Fake key import (social engineering) | explicit fingerprint confirmation, no TOFU |
| Malformed `.sig` or path tricks | strict parsing, base64 `validate`, fixed lengths, signer used only as hex key id (no path separators) |
| Downgrade by editing config | local root user owns config by design (philosophy); changes are logged |
| Package hooks run as root | **Signatures do not limit hooks.** A correctly signed package may run any hook code as root, so a trusted signer can do anything to the machine. Trust in a key is trust in everything it signs. The transaction plan lists every package that carries hooks so the owner sees them before confirming (TRANSACTIONS.md, W05). Sandboxing hooks is out of scope here (TODO: DESIGN.md non-goal). |
| Side channels, host compromise | out of scope |

## 8. For tool authors

- W11 `axrepo.py`: write `INDEX.sig` and `INDEX.meta.sig` with the format in section 2. Sign by shelling out as shown above. Review notes on 63508152 are in section 9.
- W14 trust tests: cases to cover (also: revoked key via `revoked/<keyid>.rev` and via signed `REVOKED`, bad `REVOKED` signer, lower `REVOKED` Serial): good sig, tampered file, wrong key, unknown key, revoked key, truncated or malformed base64, wrong sig length, size mismatch, rollback serial, hash-only without allow flag.
- Never put key material in the repo. Test keys are generated at test time into a temp dir (`mktemp -d -p`).

## 9. Review of axrepo 63508152 against this spec (host-tested; items 1-3 since fixed in axrepo 1ae77163, item 4 is axtrust.py)

Interop run: a `.sig` made by my reference script verifies in `axrepo.verify_sig` (explicit key and keyring), and an axrepo-made `.sig` verifies in my script. Unknown signer is reported as an error ("signer ... not in keyring"). Both on 2026-11-28, Python 3.14, OpenSSL 3.6.5.

Differences to fix (none is a signature bypass):
1. **No revocation check.** A key placed in `revoked/` is still accepted (tested). Needed: deny when `<keyring>/../revoked/<keyid>.rev` exists. Keyring layout is `/etc/ax/keys/trusted` (+ `revoked/`), so `--keyring` should point at `keys/`, not `trusted/`. Settled: `--keyring` points at `keys/`.
2. **Lenient statement parsing** (section 2): duplicate and unknown fields are ignored and field order is not enforced. Make it strict.
3. **Whole-file read** (`open(path).read()`): fine for INDEX, but package verification must stream the file in chunks (1 MiB) to keep memory bounded.
4. No key expiry, per-repo pinned keys or trust levels yet (axrepo says so itself). These belong in the client (`ax`), not in `axrepo`; W14 tests them against a small trust module. Owner: W04 (`tools/ax/axtrust.py`, section 13).

## 10. Config keys, log events and error codes

Repo config (REPOSITORY.md section 9 owns the file `/etc/ax/repos.d/<name>.conf`; these keys are added by TRUST.md):
- `repo.trust = strict | signed | hash-only`.
- `repo.keys = <keyid>[,<keyid>...]` pins allowed signer keys (required for `strict`).
- `repo.allow_unsigned = true` (needed for `hash-only`; `yes` is also accepted per DESIGN.md).
- `repo.on_expired = warn | fail` (REPOSITORY.md).
Keyring: `/etc/ax/keys/{trusted,revoked}/` (TRUST.md owns it; not part of the repo tree).

Events for LOGGING.md (W05 adds them; `pkg.verify` already exists):

| Event | Extra fields |
|---|---|
| `key.import` | `key` (keyid), `name`, `role`, `source` |
| `key.revoke` | `key`, `reason`, `origin` (`local`/`list`) |
| `key.unrevoke` | `key` |
| `trust.change` | `repo`, `from`, `to` |
| `trust.override` | `repo`, `flag` (`--no-verify` or `--allow-reserved-names`), `reason` (`verification-disabled` or `reserved-prefix`), `level_overridden` (for `--no-verify`), `pkg` (for reserved-prefix); sections 4.1 and 2 |
| `repo.serial_reset` | `repo`, `from`, `to` |

`pkg.verify` field `trust` takes `strict`/`signed`/`hash-only`. LOGGING's example value `official` is not a level: use `strict` or `signed`.

Error codes: add `E_TRUST` for trust-policy failures (unknown, untrusted, expired or revoked signer, serial rollback, missing required signature). `E_VERIFY` stays for a bad signature or hash mismatch. `E_PIN` is for version pins (W06), not keys.

## 11. ax.conf defaults (answer to DESIGN.md section 5)

`defaults.trust = signed` and `defaults.allow_unsigned = false` are confirmed. They apply to a repo file that omits `repo.trust` or `repo.allow_unsigned`. Config is dotted `key = value` (DESIGN.md 5.3); repo-file keys carry the `repo.` prefix and the key is spelled `allow_unsigned`. `defaults.trust = strict` is valid only if the repo pins keys; `hash-only` is never a default (it needs `repo.allow_unsigned = true` in the repo file itself).

## 12. Snapshot manifests (answer to W06)

Snapshot manifests are **hashed, not signed**: signing needs a private key on the machine, and an attacker able to write `/var/lib/ax/snapshots` as root can also read it. Each snapshot records the SHA-256 of `manifest.json` in the transaction log (`txn.end.snapshot_manifest_sha256`; also `manifest_sha256` on `snapshot.create` and `snapshot.restore`, and `manifest_ok` on restore, LOGGING.md) and the directory is root-only 0700. Restoring still verifies every package archive it fetches per sections 2 and 4, so a manifest whose hash no longer matches fails the restore (`E_SNAPSHOT`, reason `manifest-hash`), and a tampered manifest cannot install an unsigned package, it can only choose among packages the repo trust policy accepts.

## 13. Reference implementation

`tools/ax/axtrust.py` (MIT, stdlib plus openssl CLI): `sign_file`, `parse_sig`, `verify_file`, `Keyring` (import, revoke, unrevoke, usability checks), `Policy`, `check_index_file`, `check_package`, `parse_meta`, `check_meta`, `check_index_hash`, `need_revoked_fetch`, `load_revoked`, `apply_revoked`, `is_official_signer`, `check_reserved_prefix`. Errors are `TrustError` with `.code` of `E_TRUST` or `E_VERIFY`. Host-tested with a scratch smoke script (not committed; W14 owns the real tests).

Scratch files for openssl (statement, signature bytes) go in a private 0700 directory under `AX_TMPDIR` if set, else the system temp dir, and are removed on every path including errors. Private keys are never copied there.
