<!-- SPDX-License-Identifier: MIT -->
# ax repositories (DRAFT 3)

Owner: L12-W03. Status: draft 3 (aligned with FORMAT.md 8e8a2810 and TRUST.md 49d51078); first draft for W11 (`axrepo.py`) and W08 (`axresolve.py`) to build on.
Fields and version rules live in FORMAT.md (W02). Signatures and keys live in TRUST.md (W04).
Where this draft depends on them it says so under "Dependencies". Changes after draft 1 are listed in the changelog at the end.

## 1. Goals
- A repository is a plain directory tree served over any file transport (https, http, file, rsync, a USB stick). No server-side software is required.
- Every file is human-inspectable (text index, plain tar archives).
- Official repositories (core, extra, testing) and independent third-party repositories use the same format.
- Two channels, stable and dev, are separate trees. Nothing is ever promoted or updated without the owner asking.
- Mirrors are plain copies. A mirror cannot forge content because trust is anchored in signatures, not in the host.

## 2. Terms
- **repo**: a named set of packages with one index per architecture (for example `core`).
- **channel**: `stable` or `dev`. Each channel is an independent tree of repos.
- **arch**: `x86_64`, `aarch64`, `i686`, or `any` for architecture independent packages.
- **mirror**: a base URL that serves the whole tree or a subset.
- **source**: one entry in the user's configuration: a repo name, a channel, a list of mirrors and a trust policy.

## 3. Directory layout
```
<base>/
  repos.txt                         optional: list of repos offered at this base (advisory)
  <channel>/                        stable | dev
    <repo>/                         core | extra | testing | <third-party name>
      <arch>/
        INDEX                       the repo index (text, section 5)
        INDEX.sig                   detached signature of INDEX (axsig 1 text file, TRUST.md 2)
        INDEX.meta                  generation info (section 6)
        INDEX.meta.sig              detached signature of INDEX.meta
        REVOKED                     key revocation list for this source (section 6a)
        REVOKED.sig                 its detached signature
        <name>-<version>-<arch>.axpkg      package archive (FORMAT.md 1.1)
        <name>-<version>-<arch>.axpkg.sig  optional detached signature
      src/                          optional source packages
        <name>-<version>.axsrc
```
Rules:
- File names are lower case, contain only `[a-z0-9._+-]`, and never contain `/`, `..` or whitespace.
- `any` packages live in `<repo>/any/` and are listed in the index of every architecture's `INDEX` via the `Arch: any` field, so a client reads one index per arch only. `axrepo index <repo-dir>` does the copying (not the publisher): it indexes each `<repo-dir>/<arch>/` and copies the stanzas of `<repo-dir>/any/` into every arch's `INDEX`, counted in that index's `Packages`. The archive is stored once. For these stanzas `Filename` is `../any/<file>`, the only place where a `..` component is allowed in `Filename`; clients accept exactly that form and nothing else. `axrepo index` on `any/` itself writes no `INDEX`. A client reads only the index of its host architecture and installs entries whose `Arch` is the host architecture or `any` (FORMAT.md 2.6). A repo must not contain the same `Name` with equal versions as both `any` and an architecture; `axrepo` refuses that, since the client could not choose.
- Archives are immutable. A published `name`, `Version`, `Arch` is never replaced. A fix is a new revision (the part after the last `-` in `Version`, FORMAT.md 6).
- Old archives stay for the retention period in section 10 so pins and rollbacks keep working.

## 4. Official repositories
| repo | purpose | policy |
|---|---|---|
| core | Base system: kernel, init, libc, shell, `ax` itself, installer, firmware loaders | Smallest set that boots and can repair itself. Strictest review. Always signed by the Multiverse release key. |
| extra | Everything else Multiverse ships: desktop, tools, languages, editions' packages | Signed by the Multiverse release key. Depends on core, never on testing. |
| testing | Candidates for core and extra | Disabled by default. Packages here may break. May depend on core and extra. Nothing in core or extra may depend on testing. |

- `ax` ships with core and extra enabled and testing disabled. The owner can enable testing per source.
- Default trust levels: core `strict`, extra `signed`, testing `signed` (TRUST.md 4). All three are signed by keys chained to the Multiverse root key (TRUST.md 3).
- Official repos exist in both channels. `stable` carries released versions. `dev` carries current development builds, including builds from the main branch.
- A package moves from testing to core or extra by copying the archive (byte identical) and re-indexing. The archive checksum does not change.

## 5. Index format (`INDEX`)
Plain UTF-8 text, LF line endings, no tabs. One header stanza, then one stanza per package, separated by one blank line. A stanza is `Key: value` lines, keys case sensitive, a continuation line starts with one space. Stanzas are sorted by `Name`, then `Arch`, then `Version` descending (FORMAT.md 6.3). This is the same key/value style as AXINFO (FORMAT.md 2) so one parser serves both. Unlike an AXINFO file, a stanza may repeat nothing: duplicate keys are an error. Draft 2 aligned all key names with FORMAT.md.

Header stanza:
```
Index-Format: 1
Repo: core
Channel: stable
Arch: x86_64
Generated: 2026-11-28T12:00:00Z
Generator: axrepo 0.1
Packages: 2
```
Package stanza. It is the package's AXINFO fields copied verbatim (same keys, same values, FORMAT.md 2.1) plus three repo fields. `Format` is not copied (the header has `Index-Format`). `Description` (a defined optional AXINFO field, FORMAT.md 2.1) may be omitted from the index to keep it small; `Summary` is always kept.
```
Name: ax
Version: 0.1.0-1
Arch: x86_64
Summary: The Axiovarn package manager
License: MIT
Maintainer: Package Team <packages@example.invalid>
BuildDate: 2026-11-28T11:40:00Z
InstalledSize: 612000
Depends: libc >= 1.2.0, zlib >= 1.3, sh | busybox
Conflicts: oldtool << 2.0
Provides: package-manager
Filename: ax-0.1.0-1-x86_64.axpkg
Size: 183422
SHA256: 9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08
```
Rules:
- Repo fields (not in AXINFO, added by `axrepo`): `Filename`, `Size`, `SHA256`. All three are required. `Name`, `Version`, `Arch`, `Summary`, `License`, `Maintainer`, `BuildDate` and `InstalledSize` are required as in AXINFO. The other AXINFO fields are copied when present.
- `Version` is the single combined field of FORMAT.md 6 (`[epoch:]upstream[-revision]`). There is no separate `Release` key in the index.
- `SHA256` is the hash of the archive file. A client must verify it after download and before unpacking, even when signatures are disabled by policy.
- `Filename` is relative to the index's directory and must follow the naming rules in section 3. An epoch colon in `Version` is written as `.` in the file name (FORMAT.md 1.1), so the file name is never parsed back; the index is the authority.
- Dependency, conflict and provides syntax is FORMAT.md 2.3 and 2.4 verbatim (`libc >= 1.2.0`, `<<` and `>>` for strict, `a | b` alternatives). The index copies it and the resolver parses it.
- Unknown keys must be ignored by clients (the AXINFO `X-` rule does not apply to the index). A higher `Index-Format` major than the client supports is an error, not a guess.
- Generation is deterministic: the same set of archives yields byte identical `INDEX` apart from `Generated`.
- The same `Name`, `Arch` and equal version (FORMAT.md 6.3: `1.0` equals `1.0-0`) must not appear twice in one index.

## 6. `INDEX.meta`
Small stanza that lets a client decide cheaply whether to fetch `INDEX`:
```
Index-Format: 1
Generated: 2026-11-28T12:00:00Z
Expires: 2026-12-28T12:00:00Z
Serial: 412
Revoked-Serial: 3
INDEX-SHA256: <hex>
INDEX-Size: <bytes>
```
`Revoked-Serial` is optional (section 6a).
- `Serial` increases by one on every regeneration. A client that has seen serial N must reject an index with a serial below N (rollback and freeze defence). The owner can override with an explicit command.
- `Expires` is advisory by default. Policy may make an expired index an error (`repo.on_expired = warn | fail`). Default is `warn` so an offline machine is never bricked.
- Serial and expiry live in `INDEX.meta`, not in `INDEX` (decision by L12). `INDEX.meta.sig` signs `INDEX.meta`; `INDEX.sig` signs `INDEX`. `INDEX.meta` carries `INDEX-SHA256`, so a verified meta authenticates the index it names. TRUST.md 5 replay and rollback rules apply to `Serial` and `Expires` here. `repo.on_expired = warn | fail`, default `warn` at every trust level so an offline machine is never bricked; a `strict` source may set `fail` (TRUST.md 5).
- Signature file names: `INDEX.sig`, `INDEX.meta.sig`, `REVOKED.sig`, and `<archive>.axpkg.sig` for packages (FORMAT.md 1.1). TRUST.md 2 shows `.ax.sig` and `index.sig` in its examples; it is to align with these (W04).

## 6a. Revocation list (`REVOKED`)
`REVOKED` and `REVOKED.sig` sit in the same directory as `INDEX` and `INDEX.meta`, so each `<channel>/<repo>/<arch>/` is self-contained for a client and a partial mirror. The format, signers and effect are defined in TRUST.md 6 (header `axrevoked 1`, `Serial`, `Date`, then `<keyid> <date> <reason>` lines). This document only fixes where it lives and when it is fetched:
- It is fetched together with `INDEX.meta`. `INDEX.meta` may carry an optional `Revoked-Serial: N`. If it equals the stored revocation serial, the client skips fetching `REVOKED`. A client that finds `Revoked-Serial` greater than its stored one must fetch `REVOKED` and fail the update if it cannot get a validly signed list with at least that serial.
- `REVOKED` is optional. A source with no revocations may omit it and `Revoked-Serial`. A missing `REVOKED` is an empty list only if the client never cached a list for that source; a cached list must not disappear (treated as `E_TRUST`).
- The `Serial` of `REVOKED` is stored beside the index serial in `/var/lib/ax/state/` and never decreases.
- Local revocations (`/etc/ax/keys/revoked/`) always win (TRUST.md 6). The keyring itself is outside the repo tree.

## 7. Third-party repositories
- Anyone can publish a repo using this same layout. A third-party repo name must not equal `core`, `extra` or `testing`.
- Adding one is an explicit owner action: `ax repo add <name> <url> [--channel c] [--key file|--fingerprint fp] [--trust level]`. Nothing is ever added by a package or by an update.
- The owner picks the trust level per source. Names and meaning are TRUST.md 4: `strict` (index and package signatures required, signer key must be in the source's pinned `repo.keys`), `signed` (index signature required, package signature checked if present, signer key in the keyring) and `hash-only` (no signature check, SHA256 from the index still verified; needs `repo.allow_unsigned = yes` and warns on every run). Third-party sources default to `signed` and need the owner to import the repo key first (`ax key import`, fingerprint confirmation, no trust on first use).
- `hash-only` sources are marked in `ax repo list` and warn at add time.
- A third-party repo may not override official packages silently. A package with the same `Name` as an official one is only used if the owner sets a per-source priority above the official source, or pins it. Priority is an integer per source, higher wins. Defaults: a source that omits `repo.priority` gets 50; the shipped official `core.conf`, `extra.conf` and `testing.conf` set `repo.priority = 100` explicitly (confirmed with DESIGN.md 5.3). Stored in the source's `repos.d/<name>.conf` as `repo.priority = N` (section 9). The client copies it into each candidate record as the `priority` field. Candidate order for the resolver: already installed, exact name, `priority`, newest version (FORMAT.md 6.3). A pin (CONFIG-SNAPSHOTS.md) overrides priority for that package. Versions are compared only among candidates of equal priority.
- Reserved names (FORMAT.md 2.2): package names starting with `ax-` belong to the official repos core, extra and testing. At plan time the client refuses an `ax-*` package from any source that is not official, with `E_TRUST`. A source is official when the key that signed its verified `INDEX` is flagged `official: yes` in the keyring (TRUST.md 3). The name in a config file proves nothing, and the rule also applies to `hash-only` sources (no verified signer is not official). The Multiverse root and official keys come from the `axiovarn-keyring` package and install media; creating them is a separate matter that needs JJ's authorization, so this spec only describes them. `axrepo index` on a third-party repo should warn about `ax-*` names, but the client check is the one that counts.
- Override: the owner may allow reserved names for one run with `--allow-reserved-names`. Same rules as TRUST.md 4.1: never the default, never set by config, must be typed on the command line, loud warning on every use plus a confirmation on a terminal, listed in the transaction plan, and logged as a `trust.override` event with `flag = --allow-reserved-names`. It does not override a local key revocation or the SHA-256 and size check. The flag name is proposed here and needs W04's agreement in TRUST.md.
- A repo may not provide files that overwrite files of packages from another source. File conflict handling is in TRANSACTIONS.md.
- Removing a repo never uninstalls its packages. They become "orphans from removed source" and keep working.

## 8. Channels
- `stable` and `dev` are separate trees, so there is no moving "latest" pointer inside a tree.
- Each source in the config names one channel. The default for every source is `stable`. Switching channels is an explicit command and does not downgrade or replace anything by itself: the owner sees the proposed transaction first.
- A machine may mix channels per repo (for example `core` on stable and `extra` on dev). The resolver treats sources as one candidate set subject to priority and pins.
- Version pins (CONFIG-SNAPSHOTS.md) win over channel contents. A pinned version is looked up in all enabled sources, including retained old archives.
- A dev build must carry a version that sorts below the following stable release (version rule in FORMAT.md, for example `0.2.0~dev.20261128`) so moving back to stable is an upgrade rather than a downgrade.

## 9. Client configuration and cache
Paths follow what the sibling specs already use (TRANSACTIONS.md, TRUST.md, CONFIG-SNAPSHOTS.md, LOGGING.md). DESIGN.md has no paths section yet; if W01 adds one and it differs, DESIGN.md wins and this section is updated.
```
/etc/ax/ax.conf                      global options (`key = value`, dotted keys such as `log.path`)
/etc/ax/repos.d/<name>.conf          one file per source
/etc/ax/pins.conf                    version pins (CONFIG-SNAPSHOTS.md)
/etc/ax/keys/trusted/<keyid>.pub     keyring (TRUST.md 3)
/etc/ax/keys/revoked/<keyid>.rev
```
Config files use `key = value` lines with dotted keys, no sections, `#` comments (L12 ruling, one parser for all ax config). Every key is a dotted key: `ax.conf` uses namespaces such as `log.path` and `defaults.trust`, and `repos.d/<name>.conf` keys carry the prefix `repo.` (L12 ruling, DESIGN.md 5.3, which is the master schema and wins on key names). Keys are lower case, words joined by underscores, list values comma separated. Shipped files: `core.conf` and `extra.conf` enabled, `testing.conf` with `repo.enabled = false`.
```
repo.name = core
repo.enabled = true
repo.channel = stable
repo.priority = 100
repo.mirrors = https://mirror.example/axiovarn, https://backup.example/axiovarn
repo.trust = strict
repo.keys = <keyid>, <keyid>
repo.on_expired = warn
```
- `repo.trust`: `strict | signed | hash-only` (section 7). `repo.keys`: pinned signer key ids (required for `strict`, optional otherwise). `repo.allow_unsigned = yes` is required with `hash-only`. Other keys: `repo.mirror_order = list | random | fastest`. Keys a source file leaves out come from `defaults.*` in `ax.conf` (`defaults.channel`, `defaults.trust`, `defaults.on_expired`, `defaults.mirror_order`, `defaults.allow_unsigned`; DESIGN.md 5.3). A source file always wins.
- Replaces the draft 2 key `keyring`. Keys live in the shared keyring, and `repo.keys` selects which of them may sign for this source.
- Cache (safe to delete): archives go to `/var/cache/ax/pkg/` (TRANSACTIONS.md, shared by all sources, file names are unique per FORMAT.md 1.1). Indexes go to `/var/cache/ax/index/<repo>/<channel>/<arch>/` and hold `INDEX`, `INDEX.meta`, their signatures and `REVOKED`.
- State: `/var/lib/ax/state/<repo>.<channel>` stores the highest `Serial` seen for the index and for `REVOKED`. Deleting it disables rollback protection until the next fetch, so it is kept apart from the cache.
- The official mirror URL list ships with the `ax` package and is editable. No hostname is hardcoded in the binary. Publishing and hosting need JJ's authorization (CLAUDE.md); this document does not name real hosts.

## 10. Mirrors
- A mirror serves the same relative tree under a different base URL. Mirror files must be byte identical to the origin.
- Clients try the mirrors of a source in the listed order and fall back on connection failure, HTTP 4xx/5xx, size or checksum mismatch, or signature failure. Each failure is logged (LOGGING.md). Optional `repo.mirror_order = list | random | fastest`.
- Index fetch order: `INDEX.meta` first (small); if its serial equals the cached one, stop. Otherwise fetch `INDEX` and its signature, verify, then store atomically (write to a temp file, rename).
- Mirrors may be partial (for example only `x86_64`). A client treats a missing `<arch>/INDEX` as "this mirror lacks it" and moves on.
- Consistency: a mirror in the middle of syncing can serve a new `INDEX` before its archives. A client that gets a 404 for a listed archive retries the next mirror. Mirror operators should sync archives first and `INDEX` last.
- Retention: the origin keeps at least the last 3 releases of every package and every release referenced by a still-served index, for at least 180 days. Mirrors should follow the same policy.
- `repos.txt` at a base is an advisory list of repos and channels offered there, one `repo channel` pair per line. Clients never trust it for security decisions.
- Mirror-provided files are never executed or interpreted before the signature and checksum checks pass.

## 11. Verification summary (what a client does)
1. Read the source config. Pick a mirror.
2. Fetch `INDEX.meta` (+ sig). If trust level requires a signature, verify it. Check `Serial` against the stored value and `Expires` against policy.
3. If changed, fetch `INDEX` (+ sig), verify the signature and `INDEX-SHA256`. Store atomically.
4. On install, fetch the archive, check `Size` and `SHA256` from the verified index, verify the optional archive signature if policy requires it, then hand over to the transaction (TRANSACTIONS.md).
Everything is logged as JSONL (LOGGING.md). Verification failures never silently fall back to a weaker policy.

## 12. Tool behaviour expected of `axrepo.py` (W11)
- `axrepo index <dir>`: scans `*.axpkg` in `<dir>`, reads each archive's AXINFO, writes `INDEX` and `INDEX.meta` deterministically; refuses duplicates (same `Name` and `Arch` with versions that compare equal under FORMAT.md 6.3, `Arch: any` stanzas counted per index); writes `Generator: axrepo <version>` and `Packages: <count>`; `--serial N` and `--expires` options.
- `axrepo verify <dir>`: checks naming rules, that every indexed file exists with the right size and SHA256, that no archive is unindexed, header `Packages` count, sort order (`Name`, `Arch`, `Version` descending), `INDEX.meta` `INDEX-SHA256` and `INDEX-Size`, `Serial` monotonicity against a previous index if given.
- Signing is a separate step (TRUST.md); `axrepo` produces files to sign and checks signatures only through the interface W04 defines.

## 13. Dependencies on other specs (to reconcile)
- FORMAT.md (W02): reconciled in draft 2. Still open there: bare `Provides: x` versus a versioned constraint (FORMAT.md 2.4, W02 to settle). `Channel` is an AXINFO field in FORMAT.md; the index copies it, but the directory a package sits in is the authority.
- TRUST.md (W04): level names adopted. To align on their side: package signature file name (`.axpkg.sig`, not `.ax.sig`), `INDEX.sig` upper case, serial and expiry in `INDEX.meta`, `REVOKED` file format and location (section 6a), the `repo.keys =` syntax (section 9).
- TRANSACTIONS.md / LOGGING.md (W05): file conflicts, log event names for fetch and verify failures.
- CONFIG-SNAPSHOTS.md (W06): pin syntax and where pins are stored.

## 14. Open questions
1. Should `INDEX` also be offered compressed (`INDEX.zst`)? Plain text stays authoritative; compression would be an optional transport optimisation. Proposal: yes, later, once measured.
2. `REVOKED` format (section 6a) is a proposal; W04 to confirm. Policy for signatures made before a revocation date is open in TRUST.md 6.
3. Is SHA256 enough or add a second hash (SHA512 or BLAKE2)? Proposal: SHA256 now, `Index-Format` bump to add more.
4. Priority defaults (100 / 50). W08 implemented `priority` (default 100) as the resolver's record field with the order in section 7; confirmed.
5. Reserved `ax-` names: override flag `--allow-reserved-names` (L12 ruling: explicit, loud, logged). Flag name to be agreed with W04.
6. Source package (`.axsrc`) naming and index: out of scope for draft 1, listed for completeness.

## Changelog
- Draft 1: initial layout, index, meta, third-party, channels, mirrors, client config.
- Draft 3g (L12 ruling on `ax-*`): official source is decided by the signing key's `official: yes` flag (TRUST.md 3), not the repo name; explicit override flag `--allow-reserved-names` (proposed).
- Draft 3f (FORMAT.md 2.6 check): section 3 states host arch plus `any` selection and forbids one name and version as both `any` and arch specific.
- Draft 3e (after FORMAT.md 0d09c392): added the reserved `ax-` name rule to section 7 and open question 5; the `Description` omission and `any` handling already matched FORMAT.md 2.1 and 1.x.
- Draft 3h (DESIGN.md e69d2393): source file keys carry the `repo.` prefix again (`repo.name`, `repo.priority`, `repo.trust`, ...), matching DESIGN.md 5.3 draft 4; `defaults.*` kept.
- Draft 3d (DESIGN.md 1a7b080b section 5 is authoritative): source files use flat keys without a `repo.` prefix (`name`, `enabled`, `channel`, `priority`, `mirrors`, `mirror_order`, `trust`, `keys`, `allow_unsigned`, `on_expired`); `defaults.*` keys in `ax.conf` supply omitted values; priority default 50, official shipped 100.
- Draft 3c (L12 ruling): config uses `key = value` with dotted keys and no sections; source files use the `repo.` prefix (`name`, `trust`, `keys`, ...).
- Draft 3b (after W04 TRUST.md 978f80b9): `REVOKED` and `REVOKED.sig` moved into the `<arch>` directory next to `INDEX`; format deferred to TRUST.md 6; optional `Revoked-Serial` in `INDEX.meta`; config key `allow_unsigned`; `on_expired` default `warn` at every level.
- Draft 3 (after W15 review and L12 rulings): trust levels are strict/signed/hash-only with core strict and extra/testing signed; serial and expiry stay in INDEX.meta; added REVOKED and REVOKED.sig (6a); config uses INI `[repo]` files with `keys` pin list, `/etc/ax/ax.conf`, cache split into `/var/cache/ax/pkg/` and `/var/cache/ax/index/`, state in `/var/lib/ax/state/`; trust key `keyring` removed.
- Draft 2 (after W08 feedback on e3968d94 and W02 FORMAT.md 8e8a2810): index keys renamed to AXINFO names (`Summary`, `InstalledSize`, `BuildDate`); `Release` and `Installed-Size`/`Built` removed; single combined `Version`; file names `<name>-<version>-<arch>.axpkg`; dependency syntax examples match FORMAT.md 2.3; priority stored in `repos.d/*.conf` and its ordering stated; `Generator`/`Packages` header kept.
