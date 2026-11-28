<!-- SPDX-License-Identifier: MIT -->
# ax package format (FORMAT.md)

Status: DRAFT 2 (rulings of L12 after W15 review applied, open points in section 8), owner L12-W02, task T012. Consumers: axmeta (W09), axpkg (W10), tests (W13).
Signatures and trust are in TRUST.md, repository indexes in REPOSITORY.md, install steps in TRANSACTIONS.md,
config file handling in CONFIG-SNAPSHOTS.md. This file defines only the package archive, the AXINFO
metadata and version comparison. Words MUST, SHOULD and MAY are used in the RFC 2119 sense.

Design rule (docs/PHILOSOPHY.md): everything is a plain, inspectable file. A package can be unpacked
and read with `tar` and a text editor. No binary metadata, no custom container.

## 1. Archive

### 1.1 File name
`<name>-<version>-<arch>.axpkg`, for example `busybox-1.36.1-2-x86_64.axpkg`.
The file name is advisory and MUST NOT be parsed: tools read name, version and arch from AXINFO.
In file names an epoch colon is written as `.` (`1:2.0-1` becomes `1.2.0-1`) because `:` is awkward on some filesystems.
Detached signature, if any: `<file>.axpkg.sig` (format in TRUST.md).

### 1.2 Container
An `.axpkg` is a POSIX pax (ustar compatible) tar stream compressed with xz (`.tar.xz` content, extension
`.axpkg`). Chosen because Python 3 stdlib (`tarfile`, `lzma`) reads and writes it with no extra dependency.
Other compressions are reserved; the first bytes identify the compressor (xz: `FD 37 7A 58 5A 00`).
Readers MUST reject an unknown compressor.

### 1.3 Members
All member paths are relative, use `/`, and start with one of the entries below.
The order is fixed so a reader can stop after the metadata:

| Order | Member | Required | Content |
|---|---|---|---|
| 1 | `AXINFO` | yes | Metadata, section 2. |
| 2 | `AXFILES` | yes | Manifest of payload files with hashes, section 3. |
| 3 | `AXCONFIG` | no | One absolute path per line: files treated as user config, section 4. |
| 4 | `scripts/` | no | Hook scripts, section 5. |
| 5 | `data/` | yes (may be empty) | Payload. `data/usr/bin/foo` installs to `/usr/bin/foo`. |

Rules:
- No other top-level members. Unknown members: reject.
- Payload paths under `data/` MUST be normalized: no `..`, no `.` components, no empty components, no
  leading `/` after `data/`, no NUL, no backslash. Reject on violation (path traversal protection).
- Allowed payload types: regular file, directory, symlink, hardlink to another member of the same package.
  Device nodes, FIFOs and sockets are rejected. Symlink targets are stored as-is and not validated at
  build time. Installers MUST NOT follow a symlink while writing a later member through it.
- Reserved names: no payload path may end in `.axnew`, `.axsave` or `.axorig`. The set is owned by
  CONFIG-SNAPSHOTS.md 1.3 (W06); this rule must match it. Reject on violation.
- setuid, setgid and sticky bits are preserved but listed in `AXFILES` (section 3) so they can be audited.
- Owner and group are stored as numeric ids and names. Installers map by name first. Reproducible
  builds: uid/gid 0, empty names allowed only for root.
- mtime SHOULD be set to `SOURCE_DATE_EPOCH` for reproducible builds. xattrs and ACLs are carried in the
  pax headers and are optional.
- Path length limit 4096 bytes, component limit 255 bytes, UTF-8 only.

## 2. AXINFO

UTF-8 text, LF line endings, no BOM. Format is `Key: value`, one field per line.
Keys are case sensitive and in Title-Case. A line starting with a single space continues the previous
field (the leading space is removed, then joined with LF). A blank line ends the file; anything after it
is ignored. Lines starting with `#` are comments. Duplicate keys are an error. Unknown keys beginning
with `X-` are preserved and ignored; other unknown keys are an error in strict mode and a warning in
lenient mode (installer default is strict).

### 2.1 Fields

| Key | Req | Type | Meaning |
|---|---|---|---|
| `Format` | yes | integer | AXINFO format version. This spec is `1`. Readers reject a higher major. |
| `Name` | yes | name | Package name, see 2.2. |
| `Version` | yes | version | Section 6. |
| `Arch` | yes | arch | `x86_64`, `aarch64`, `i686`, or `any` (arch independent data and scripts). |
| `Summary` | yes | text | One line, max 120 characters. |
| `Description` | no | text | A defined, optional AXINFO field (not `X-` data). Multi-line, uses continuation lines. May be omitted from the repo index (REPOSITORY.md 5); `Summary` is always kept. |
| `License` | yes | SPDX expr | SPDX license expression, or `LicenseRef-...` with the text in the payload. |
| `Homepage` | no | URL | Upstream URL. |
| `Maintainer` | yes | text | `Name <address>`. Public contact only. |
| `Packager` | no | text | Who built it, if different. |
| `BuildDate` | yes | time | UTC, `YYYY-MM-DDTHH:MM:SSZ`. |
| `InstalledSize` | yes | integer | Bytes of regular file payload after install. |
| `Section` | no | name | Free grouping such as `base`, `libs`, `devel`. |
| `Depends` | no | list | Required packages, 2.3. |
| `Recommends` | no | list | Installed by default, may be skipped by the user. |
| `Suggests` | no | list | Informational. |
| `Conflicts` | no | list | Packages that cannot be installed at the same time. |
| `Provides` | no | list | Virtual names, 2.4. |
| `Replaces` | no | list | Packages whose files this one may take over (rename or split). |
| `Breaks` | no | list | Versions of other packages that stop working if this one is installed. |
| `Services` | no | list | Services affected by an install or upgrade of this package (UPDATES.md 4.1). Restart policy is owner config, not package metadata. |
| `Requires-Reboot` | no | bool | `no` (default). Informational only: ax never forces a reboot. |
| `Source` | no | name | Source package name when different from `Name`. |
| `Channel` | no | name | `stable` or `dev`, the channel this build was made for (REPOSITORY.md). |

Lists are comma separated; whitespace around items is ignored. Bools are `yes` or `no`.
Integers are decimal, no sign, no leading zeros except `0`.

Not in AXINFO: repository name, download URL, archive hash and signature. Those belong to the repo
index (REPOSITORY.md) because they cannot be known when the package is built.

### 2.2 Names
Package names match `[a-z0-9][a-z0-9+._-]*`, length 1 to 64. Lowercase only. Names starting with
`ax-` are reserved for packages from the official Multiverse repos (core, extra, testing). The AXINFO
parser and validator do NOT check this, because a package cannot know where it will be published. The
client enforces it by repo trust level (TRUST.md, REPOSITORY.md): a package named `ax-*` from any other
repo is refused at plan time. Names are unique per repo and across all enabled repos
the resolver decides by repo priority (REPOSITORY.md).

### 2.3 Dependency expressions
Each list item is `name`, or `name OP version` where OP is one of `<<`, `<=`, `=`, `>=`, `>>`.
(`<<` strictly less, `>>` strictly greater, as in dpkg, so that `<` and `>` never mean `<=` by accident.)
Whitespace around OP is optional. Alternatives are written `a | b` (first satisfiable wins,
`Depends` only). Examples:

    Depends: libc >= 1.2.0, zlib >= 1.3, sh | busybox
    Conflicts: oldtool << 2.0
    Provides: editor, awk = 1.0

A version in a constraint follows section 6 and the comparison uses section 6.3. A constraint without a
revision matches any revision (`libc = 1.2.0` matches `1.2.0-3`).

### 2.4 Provides
Ruling (draft 2, same as dpkg): a bare `Provides: x` provides `x` UNVERSIONED. It satisfies only a
dependency on `x` without a version constraint. `Provides: x = 2.0` provides `x` at version 2.0 and
satisfies both bare and versioned (`x >= 1.5`) dependencies. A versioned constraint never matches an
unversioned provide. A package always implicitly provides its own `Name = Version`; that is not listed.

### 2.5 Example

    Format: 1
    Name: hello
    Version: 2.12.1-1
    Arch: x86_64
    Summary: Print a friendly greeting
    Description: GNU hello, the canonical example program.
     Second line of the description.
    License: GPL-3.0-or-later
    Maintainer: Package Team <packages@example.invalid>
    BuildDate: 2026-11-28T12:00:00Z
    InstalledSize: 105472
    Depends: libc >= 1.2.0
    Provides: greeter

### 2.6 Architecture
`Arch` holds exactly one value: `x86_64`, `aarch64`, `i686` or `any`. One archive is built for one
architecture; a project built for several produces one archive per architecture, with the same `Name`
and `Version`. `any` means no machine code (data, scripts, documentation); axpkg warns if an `any`
package contains ELF files. A client installs packages whose `Arch` equals the host architecture or
`any`. Foreign architectures (multiarch, T013) are not in format 1; adding them would need a new
`Format` number. Index handling of `any` is in REPOSITORY.md 3.

### 2.7 Pins use the same operators
Version pins (CONFIG-SNAPSHOTS.md 2) use the constraint grammar of 2.3 with the same five operators.
Plain `<` and `>` are not valid anywhere in ax, so no tool has to guess whether they include equality.

## 3. AXFILES (manifest)

One line per payload member in archive order, sorted bytewise by path for reproducibility:

    <type> <mode> <uid>:<gid> <size> <sha256> <path>

- `type`: `f` file, `d` directory, `l` symlink, `h` hardlink.
- `mode`: four octal digits (`0755`, `4755`).
- `size`: bytes (0 for non files).
- `sha256`: lowercase hex of the file content; for `l` the hash of the target string, for `h` the hash of
  the linked file; for `d` the literal `-`.
- `path`: path as installed, absolute (`/usr/bin/hello`). It is last so it may contain spaces; `\n` and `\\`
  are escaped as `\n` and `\\`.
- Symlink and hardlink lines carry the target after the path, separated by ` -> ` (exactly one space,
  arrow, space).

The installer MUST verify every `f` hash after extraction and before commit. `AXFILES` is also what
removal, `ax verify` and upgrade use to know which files belong to the package. Hash algorithm is
SHA-256 only in format 1.

## 4. AXCONFIG

Canonical place where a package declares config files (not a field in AXINFO). One entry per line, blank
lines and `#` comments allowed:

    <absolute installed path> [flag ...]

Flags are `key=value` words separated by spaces. Config paths MUST NOT contain whitespace. Every path
MUST also be an `f` entry in `AXFILES` and appear only once. Defined flags:

| Flag | Values | Default | Meaning |
|---|---|---|---|
| `noreplace` | `true`, `false` | `true` | `true`: a modified file is never replaced silently (CONFIG-SNAPSHOTS.md 1.4). `false` is for generated files the owner is not expected to edit; non-default needs review. |
| `managed` | `none`, `declarative` | `none` | `declarative`: file belongs to the declarative config layer, `ax` never merges it and delivers the shipped file as `<file>.axnew` (CONFIG-SNAPSHOTS.md 1.10). |

Unknown flags are an error (strict mode) so a typo cannot weaken protection. Example:

    /etc/hello.conf
    /etc/hello/cache.db noreplace=false
    /etc/hello/session.toml managed=declarative

These files are user config: never silently overwritten (docs/PHILOSOPHY.md). The merge, keep-user-file and
`.axnew` behaviour is in CONFIG-SNAPSHOTS.md. A path under `/etc` is not automatically a config file: only
listed paths are. There is no `config` field in AXINFO.

## 5. Hook scripts

Optional files in `scripts/`: `pre-install`, `post-install`, `pre-remove`, `post-remove`, `pre-upgrade`,
`post-upgrade`. Each is an executable file with a `#!` line, run by TRANSACTIONS.md rules.
Hooks are plain text, listed in the hash manifest as `scripts/<name>` entries inside `AXFILES` with
type `f` and path prefixed `@scripts/` (for example `@scripts/post-install`), so they are covered by
the same hash check as the payload. Hooks SHOULD be avoided when a declarative field can do the job.

## 6. Versions

### 6.1 Syntax
    version  = [epoch ":"] upstream ["-" revision]
    epoch    = digits            (default 0)
    upstream = starts with a digit, then [A-Za-z0-9.+~_]
    revision = [A-Za-z0-9.+~_]+  (default "0" when absent)

Split rule: epoch is before the first `:`. Revision is after the LAST `-`. `upstream` therefore cannot
contain `-` or `:`. Total length max 128. Built packages SHOULD always carry a revision. Upstream
versions containing `-` replace it with `_` or `.`.

### 6.2 Meaning
`epoch` is only raised to fix a mistaken ordering and never decreased. `revision` counts packaging changes
of the same upstream release and restarts at `1` for each new upstream version.
Suffixes: `~` marks a pre-release (`1.0~rc1` is older than `1.0`); `+` marks a post-release or snapshot
(`1.0+git20261128` is newer than `1.0`).

### 6.3 Comparison
Compare epoch as integers. If equal, compare `upstream` with the string rule, then, if equal, compare
`revision` the same way. Missing revision is `0`.

String rule (a and b are the two strings):
1. Repeat until both are exhausted:
   1. Compare the non-digit prefixes character by character (the prefix may be empty). Character order is:
      `~` lowest, then end of the prefix, then letters in ASCII order, then all other characters in ASCII
      order. The first difference decides.
   2. Remove the prefixes. Take the leading digit runs of both (empty counts as 0) and compare them as
      arbitrary precision integers (leading zeros are ignored). A difference decides.
   3. Remove the digit runs and continue.
2. If nothing decided, the versions are equal.

Equality of two versions under this rule does not mean the strings are identical (`1.01` equals `1.1`,
`1.0` equals `1.0-0`). Package identity for the same `Name` and `Arch` compares by this rule, so a repo
MUST NOT contain two equal versions of one package.

### 6.4 Test vectors
Each row is `a b result` where result is the sign of `cmp(a, b)`. All rows were checked by a prototype
of the rule in section 6.3 (host-run Python, not the final axmeta). axmeta (W09) MUST reproduce them.

    1.0        1.0         0
    1.0        1.0-0       0
    1.0-1      1.0-2      -1
    1.9        1.10       -1
    1.01       1.1         0
    1.0~rc1    1.0        -1
    1.0~rc1    1.0~rc2    -1
    1.0~~      1.0~       -1
    1.0        1.0a       -1
    1.0a       1.0b       -1
    1.0        1.0.1      -1
    1:0.1      2.0         1
    1.0+git1   1.0         1
    1.0.0      1.0         1
    2.0-1.1    2.0-1       1
    1.0a       1.0+       -1
    1.0-1~bpo1 1.0-1      -1

## 7. Validation summary (for axmeta and axpkg)
A package is valid only if all of the following hold: container is xz tar; members are in the order and
set of 1.3; `AXINFO` parses and all required fields are valid; `Format` is 1; `AXFILES` matches the
payload exactly (same paths, types, modes, sizes, hashes); every `AXCONFIG` path is in `AXFILES`; no unsafe
path; `InstalledSize` equals the sum of `f` sizes; `Provides`, `Depends` and other lists parse.
Validators report errors with the field name and line number.

## 8. Open questions for L12
0. Resolved in draft 2: revision lives inside `Version` and the file name has no separate release
   (REPOSITORY.md already agrees); dependency syntax is `name >= ver` without parentheses; hook names use
   hyphens (`pre-install`, TRANSACTIONS.md already agrees, LOGGING `script.run` should print the same names).
1. xz now, zstd later? Python 3.14 adds stdlib zstd; reserved in 1.2 but not defined here.
2. (Resolved in 2.6: `Arch: any` with ELF files is a warning in axpkg.)
3. Split packages (`-dev`, `-doc`): Source field is there, naming convention not decided (DESIGN.md).
