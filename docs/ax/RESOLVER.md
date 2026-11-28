<!-- SPDX-License-Identifier: MIT -->
# ax dependency resolver (DRAFT 1)

Owner: L12-W08. Implementation: `tools/ax/axresolve.py` (prototype, host-tested by hand; formal tests are W14's).
Inputs come from FORMAT.md (atoms, Provides), REPOSITORY.md (records, priority, channels) and CONFIG-SNAPSHOTS.md (pins).
Where they disagree this document says so under "Open points".

## 1. Inputs and outputs
- **Request**: a list of items, each an atom or alternatives (`sh | busybox >= 1`).
- **Available**: package records of the enabled sources, as `load_index` in `axresolve.py` returns them (it calls `axmeta.parse_index`, the single index parser; a malformed or headerless INDEX is an error): `name`, `version` (combined, FORMAT.md 6), `repo`, `channel`, `priority`, and the lists `depends`, `conflicts`, `provides`, `replaces`.
- **Installed**: records of installed packages. **Pins**: section 3. **Channels**: section 5.
- **Result**: a Plan with `install` (new names), `upgrade` (name already installed, different version), `remove` (installed packages displaced by a conflict or a version change) and `warnings`. The resolver only plans; downloading, verification and applying belong to TRANSACTIONS.md.
- `arch` (the host architecture) restricts candidates to records whose `Arch` is the host architecture or `any` (FORMAT.md 2.6); `None` disables the filter.
- It never installs `Recommends`/`Suggests` (the caller adds those as requests) and never relaxes a pin or a request to find a solution.

## 2. Atoms, Provides, Conflicts
- Syntax and comparison: FORMAT.md 2.3 and 6.3 via `axmeta`. A constraint without a revision matches any revision.
- A package provides its own `Name = Version`. `Provides: x = 2.0` satisfies `x`, `x >= 1` and so on. A bare `Provides: x` has no version and satisfies only a dependency on `x` with no constraint (settled with W02, FORMAT.md 2.4).
- Alternatives `a | b` are tried left to right; the first one that leads to a full solution wins.
- Conflicts are symmetric: if either package lists a Conflicts atom matched by the other (by name or by a provided name), they cannot coexist. Two different versions of one name always conflict.
- A conflict with an installed package that is not pinned displaces it: the installed package goes into `remove` (or `upgrade` when it is the same name). Packages chosen earlier in the same resolution are never displaced; the resolver backtracks to another candidate.
- `Replaces` does not affect solving. FORMAT.md defines it as permission to take over files (rename, split), which is a transaction concern. The usual rename idiom `Conflicts: old` plus `Replaces: old` therefore works through the conflict rule: `old` is removed, the new package may take its files.
- `Breaks` and `Recommends` are not interpreted in this draft.

## 3. Pins (CONFIG-SNAPSHOTS.md 2)
Pins come from `/etc/ax/pins.conf`; the caller passes `{name: [pin, ...]}`. Several pins for a package are ANDed. A pin is a hard constraint on the candidate set for that name:
| Pin | Meaning |
|---|---|
| `=V` | only version V |
| `>=A,<<B` | all comparisons must hold (comma is AND). a bare `<` or `>` is a syntax error (`E_CONFIG`) |
| `hold` | only the installed version (no upgrade, no downgrade). No effect on an uninstalled package (warning) |
| `repo=NAME` | only records from that repo |
| `channel=NAME` | only records from that channel |
- A pin applies to every way a package can enter the plan: as a request, as a dependency, as a provider of a virtual name.
- A pin filters the candidates of its own package, so a range or `=V` pin lets an installed package move to the newest version that satisfies it (never past it), and `hold` leaves only the installed version. A pinned installed package is never displaced by a conflict with a *different* package (E_PIN).
- If an installed package already violates its pin (the version vanished, or the pin was edited), it is left alone and a warning is returned. Nothing is removed.
- A pin wins over priority and over channel contents (REPOSITORY.md 8). An explicit `channel=NAME` or `=V` pin makes that package reachable from any channel even when the `channels` filter excludes it (`channel=dev` finds dev builds with `channels=("stable",)`). `hold`, `repo=` and range pins do not bypass the filter.
- `ignore_pins` (from `ax install --ignore-pin`) drops the pins of the named packages for one resolution; the pin file is not touched.
- The resolver does not know the pin file's location or format beyond the strings it is given; parsing lines is the caller's job.

## 4. Choosing candidates and priority
For one atom the candidates are ordered:
1. already installed (an installed version that satisfies the atom is kept, so a request never upgrades by accident);
2. a package whose own name equals the atom name before one that only provides it;
3. higher `priority` (per source in `/etc/ax/repos.d/<name>.conf`, default 100 official and 50 third-party, REPOSITORY.md 7);
4. name, alphabetical (so choosing among several providers of a virtual name is deterministic);
5. newer version (FORMAT.md 6.3).
Version is only compared between sources of equal priority. A third-party package of the same name is therefore not used over an official one unless its source priority is raised or it is pinned (`repo=`).
The search is depth first with backtracking and returns the first complete, conflict-free selection in that order. It is not an optimizer: it does not minimize the number of changes.

## 5. Channels
- Each record carries the `channel` of its source (REPOSITORY.md 8; the directory is the authority, an AXINFO `Channel` is advisory). A record with no channel counts as `stable`.
- The caller passes only the sources the owner enabled. The `channels` argument is an additional filter for tools that load several channels at once: `None` means no filter, the prototype default is `("stable",)`.
- Mixing channels per repo is allowed; the resolver sees one candidate set subject to priority and pins. It never switches a package to another channel unless a request, a pin or a dependency needs it.

## 6. Errors and warnings
`ResolveError` messages are one line, name the atom, who needed it, and the reason. `ResolveError` carries `.code` and `.reason`, the strings LOGGING.md defines for the log event: a pin excluded the candidates or blocks a conflict is `E_PIN`/`pin` (CONFIG-SNAPSHOTS.md 2.3); a package conflict is `E_RESOLVE`/`conflict` (`E_CONFLICT` is reserved for file ownership clashes, LOGGING.md 35004309); anything else unsatisfiable (nothing provides, no version matches, wrong channel) is `E_RESOLVE`/`unsat`; a malformed pin is `E_CONFIG`/`syntax`. CLI: exit 1, stderr `error: CODE: message`; a bad atom or pin is exit 2.
| Situation | Message |
|---|---|
| nothing matches | `nothing provides ATOM (needed by PKG-VER)`; for a request, `needed by request` |
| versions exist but no match | `... (versions exist but none satisfy the constraint)` |
| only in another channel | `... (exists only in channel dev)` |
| excluded by a pin | `... (excluded by pin: NAME  PIN; edit or remove that line, ax never relaxes a pin)` |
| conflict | `X-VER conflicts with Y-VER` |
| conflict with pinned package | `X-VER conflicts with Y-VER, which is pinned (Y  PIN)` |
Invalid atoms or pins are errors from `axmeta` (CLI exit 2). Warnings (Plan.warnings): installed package violates its pin; `hold` pin on a package that is not installed.
When several branches fail, the message of the last failure is shown; it names a real constraint but not necessarily the root cause. Improving that is future work.

## 7. Non-goals and limits
- No optimal solution, no minimal change set, no SAT/PubGrub strategy yet. Large repos may expose exponential backtracking; a conflict-learning solver is a later option if needed.
- No `Breaks`, `Recommends`, architecture preference (multiarch) or file conflicts.
- No downloading, no signatures (TRUST.md), no snapshots.

## 8. Open points
1. Pins use FORMAT.md's operators only (CONFIG-SNAPSHOTS.md 2.2, 0893b842); bare `<` and `>` are rejected.
2. Where priority is stored per record is REPOSITORY.md 7 (`priority` copied by the client); `load_index(path, priority=50)` takes it as an argument and defaults to 50, so the caller must pass 100 for official sources.
3. Pin with `channel=` plus mixed-channel sources: needs a worked example with W03.
