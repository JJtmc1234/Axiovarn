<!-- SPDX-License-Identifier: MIT -->
# T026 third-party and imported code audit

Author: L14-W12 (team W10 to W12, lead L14). Date: 2026-11-28. Base: main merged into agent/L14-W12 at the time of writing.
Scope: everything tracked in git (133 non-agents, non-docs, non-LICENSES files), with `third_party/` and any imported code in particular.
Method: `git ls-files`, `git grep` and `rg` for SPDX lines, copyright and provenance wording, and third-party names; manual read of `third_party/`, `LICENSE`, `docs/LICENSING.md`, `docs/THIRD-PARTY.md`, `docs/SYSCALL-ABI.md`, the headers of `kernel/lib/string.c` and `kernel/include/ax/abi_types.h`. No network use, no downloads, nothing built or executed. I did not edit LICENSE, LICENSES/ or third_party/. This is an engineering audit, not legal advice.

## 1. Result in one paragraph

There is exactly one vendored third-party component in the tree today: the Limine protocol header (0BSD). Its license text and notice are preserved and it is compatible with GPL-3.0-only, LGPL-3.0-only and MIT. The three userspace components listed in `docs/THIRD-PARTY.md` (musl, dash, toybox) are not in the tree yet, so they cannot be audited, only pre-checked. The main gaps are bookkeeping: THIRD-PARTY.md is incomplete for the one component that exists, and almost no original file carries an SPDX line yet.

## 2. Component inventory

| Component | Version | Upstream URL | License / SPDX | Where | License file kept | Notice kept | sha256 |
|---|---|---|---|---|---|---|---|
| Limine protocol header (`limine.h`) | upstream commit 877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157 (2026-11-14) | https://github.com/limine-bootloader/limine-protocol | 0BSD | `kernel/include/ax/limine.h`; provenance and license in `third_party/limine-protocol/{README.md,LICENSE}` | Yes, `third_party/limine-protocol/LICENSE` (659 bytes, 0BSD text) | Yes: `SPDX-License-Identifier: 0BSD` and "Copyright (C) 2022-2026 Mintsuki and contributors." at the top of `limine.h` | not recorded (a header copied from a git commit, so the commit id is the pin; see gap G3) |

Sources used for the facts above: `third_party/limine-protocol/README.md` (upstream, commit, "vendored unmodified", fetched by L06-W02) and the header itself. I did not re-fetch upstream. L01's T016 audit (`agents/L01/T016-AUDIT.md`) reports the header byte-identical to upstream at that commit; I did not independently verify that and rely on it.

Nothing else in the tree is vendored. I checked:
- `rg -i 'copyright|derived from|ported from|taken from|based on|vendored|upstream|github.com'` over the non-docs tree: only `limine.h`, the LICENSE root file and a comment in `kernel/arch/x86_64/boot.c` that points at the Limine README.
- No tracked binaries, archives, ISOs, images or firmware (`git ls-files` filtered by extension: none).
- `userspace/` contains only `userspace/tests/abi-check/` (original test code, 10 files). No musl, dash or toybox source is on this branch.
- `kernel/lib/string.c` (memcpy and friends) is simple loops with no copyright or provenance markers. Nothing indicates a copy, but there is no author statement either; its owning lead should confirm it is original.

## 3. Compatibility with the Axiovarn licenses

Direction: can the component be included in, or linked into, a work under the target license.

| Component | GPL-3.0-only (kernel) | LGPL-3.0-only (libraries) | MIT (tools) |
|---|---|---|---|
| Limine `limine.h` (0BSD) | Compatible. 0BSD is permissive and imposes no conditions. | Compatible. | Compatible. |
| musl 1.2.x (MIT, pending) | Compatible. Keep the MIT notice. | Compatible. Static linking of musl into proprietary programs is fine for musl itself. | Compatible. |
| dash (BSD-3-Clause, pending) | Compatible. | Compatible. | Compatible. |
| dash generated `mksignames` (GPL-licensed origin, pending) | Compatible with GPL, but pulls GPL obligations into the dash binary. L05 plans to avoid it. | Do not mix into an LGPL library. | Not suitable. |
| toybox (0BSD, pending) | Compatible. | Compatible. | Compatible. |

The pending rows come from general knowledge of those projects and from the notes in `docs/THIRD-PARTY.md`. They are not verified against any source in this repo and must be re-checked against the exact pinned tarball when each lands (see section 6).

Linux syscall ABI compatibility (`docs/SYSCALL-ABI.md`, `kernel/include/ax/abi_types.h`): the ABI numbers, errno values and struct layouts are declared "identical to Linux x86-64". These are interface facts, no Linux source text appears to be copied (identifiers are `AX_*` and the layout checker `userspace/tests/abi-check/layout-check.c` includes the host's `<linux/*.h>` headers only at test build time, nothing from them is stored in the repo). I flag it as a provenance point for legal review, not as a defect: keep it that way, and do not paste text, comments or tables from Linux headers into `abi_types.h`. The `layout-check` test is GPL-2.0-with-syscall-note territory only if headers are copied into the repo, which they are not.

## 4. Gaps against docs/THIRD-PARTY.md and the licensing policy

- G1. THIRD-PARTY.md entry for Limine is incomplete. It reads "version: see third_party/limine-protocol", "license: upstream license, see its LICENSE". Missing: exact commit, upstream URL, SPDX id (0BSD), sha256 or other pin. The README holds the data, the registry should too. Fix: Archie to fill the row from section 2.
- G2. Location mismatch. THIRD-PARTY.md and LICENSE section 4 say the component is in `third_party/limine-protocol`, but the header actually sits at `kernel/include/ax/limine.h`; `third_party/` holds only LICENSE and README. LICENSE section 1 says everything under `kernel/` is GPL-3.0-only. The in-file SPDX line (0BSD) resolves this for the file itself, but a reader following the LICENSE would misclassify it. Fix options for L06/Archie: list the exact file path in THIRD-PARTY.md and mention `kernel/include/ax/limine.h` in LICENSE section 4, or keep a copy in `third_party/` and include from there. I did not touch either.
- G3. Pinning rule. The task rules allow only verified pinned tarballs with sha256. The Limine header was taken by `git clone` at a commit id (not a tarball). A commit id is a strong pin, but there is no recorded sha256 of the file. Suggest recording the file's sha256 in the README. I did not compute and write one, since third_party/ is off-limits to me.
- G4. SPDX coverage of original files is near zero. Of 119 tracked source and script files outside `third_party/` (`*.c *.h *.S *.sh *.py *.ld *.mk Makefile* *.inc Kconfig`), only `kernel/include/ax/limine.h` has an SPDX line; 118 have none. `docs/LICENSING.md` requires one on new original files and LICENSE says the policy covers the rest, so this is a policy-conformance gap, not a legal hole. Expected values by LICENSE: kernel code GPL-3.0-only, original libraries LGPL-3.0-only, scripts/tests/tools MIT. Note that no SPDX line may mention the syscall exception while it is a draft. A mechanical pass over those files is a good follow-up task (the owning lead decides; boundary cases: `tests/host/*`, which compile kernel code, and `userspace/tests/abi-check`).
- G5. Pending components listed with no version, source URL or sha256: musl ("1.2.6 (pinned, pending import)", sha256 "to be recorded by L05"), dash ("pending"), toybox ("pending"). I could not confirm musl 1.2.6 exists; L05 must verify the version and the checksum against the upstream signed release before import.
- G6. musl, dash and toybox rows have no SPDX id, URL or notices column. Suggest adding the columns: SPDX, upstream URL, sha256, notices preserved (path).
- G7. LGPL relinking: no LGPL component is vendored today, so no relinking obligation is open yet. It applies to Axiovarn's own LGPL libraries if static linked (per `docs/LICENSING.md`: "track this per library"); there is no such tracking table in the repo. The wider LGPL review belongs to the other T026 workers.
- G8. The syscall exception remains a draft (`LICENSES/Axiovarn-syscall-exception-DRAFT.txt`, "NOT ADOPTED"). Consistent with the repo: no SPDX line claims it (I checked all SPDX lines: only limine.h's 0BSD line is in a source file). Good.

## 5. Credentials, personal data and private logs

No credentials: no private keys, API keys, tokens, passwords, cloud key patterns, or UUID-shaped session ids found in the tracked tree (regex scan; the only "token" and "passw" hits are the Kconfig tokenizer and a test string for path traversal). `agents/SESSIONS.tsv`, `agents/_prompts/`, `*.log`, `*.qcow2`, `*.iso` are in `.gitignore` and none is tracked. This agrees with L01's T016.

Items to report to L14 (described, not pasted):
- P1. Authorship: the commit history still carries the CEO's personal Gmail address on 243 commits (author field). Newer commits (6) use the GitHub noreply address. T016 already flagged this; rewriting history needs CEO authorization and I did not touch it.
- P2. Hardcoded home path (user name) in scripts: `scripts/bench.sh`, `scripts/launch-agent.sh`, `scripts/build-registry.py`, and docs/DECISIONS.md and docs/ARCHITECTURE.md. Low risk, reveals the local account name and layout.
- P3. `scripts/build-registry.py` reads the local Claude session directory to write the gitignored SESSIONS.tsv. The output stays untracked, the script only names the location. Keep the ignore rule.
- P4. T016 item 3: an unmerged commit (baa34f1, test file in tests/boot) contains the real serial number of the protected disk as a test string, reachable from local branches. I did not see it in the tracked tree on this branch (scan for the serial prefix found nothing), but it must not be merged as-is. Archie should check before merging L08 branches.
- P5. Hardware and household details in docs (exact CPU, RAM, GPU, family reference in TARGET.md) and the statement in CLAUDE.md that the other OS is on an NVMe drive. Not secret, but pre-publication review is for JJ (T016 item 4).
- P6. `scripts/launch-agent.sh` embeds the internal orchestration prompt (T016 item 6).
- P7. `agents/L06/boot-logs/*.txt` and `agents/L05-W08/qemu-sched-serial.txt` are QEMU serial captures. I did not find host data in them with the scans above, but I did not read every line.

## 6. Checklist for when musl, dash and toybox land

1. Source only from a pinned release tarball with a recorded sha256 and a verified upstream signature where one exists; record URL, version, sha256 in THIRD-PARTY.md in the same change.
2. Keep upstream LICENSE/COPYING/COPYRIGHT file intact next to the code. For musl this means its top-level COPYING and COPYRIGHT file (it lists exceptions for code under other permissive licenses; those must be carried along and listed).
3. Re-scan the tarball for files with other licenses (generated files, `mksignames` in dash, any GPL or LGPL files). Exclude or isolate them and note it.
4. Run the SPDX or header scan again on the imported tree and diff it against this audit.
5. Do not edit imported files without marking the change in the file header and in the provenance README.

## 7. Suggested actions

| # | Action | Owner (suggested) |
|---|---|---|
| 1 | Fill the Limine row (commit, URL, SPDX, file path, sha256) | Archie, from section 2 |
| 2 | Fix the LICENSE section 4 / THIRD-PARTY.md location mismatch (G2) | Archie / L06 |
| 3 | Mechanical SPDX pass over the 118 files (G4) | a worker under L14 or L02 |
| 4 | Verify musl version and checksum before import (G5) | L05 |
| 5 | Resolve P1 to P6 before publication | JJ via Archie |

## 8. G4 recount and split by directory (added 2026-11-28 at L14's request)

Recounted with `git ls-files` (patterns `*.c *.h *.S *.sh *.py *.ld *.mk Makefile* *.inc Kconfig`, excluding `third_party/`) and `git grep -q SPDX-License-Identifier` per file, after merging main: 119 files, 1 with SPDX (`kernel/include/ax/limine.h`, 0BSD), 118 without. The earlier figure is confirmed. Files of other types (docs, `*.conf`, `*.json`, defconfigs) are not counted; the policy wording is "original source file", so whether config and data files need a line is a decision for the T027 owner.

| Directory | Files without SPDX | Expected SPDX per LICENSE s.1-3 |
|---|---|---|
| kernel/arch/x86_64 | 13 | GPL-3.0-only |
| kernel/core | 5 | GPL-3.0-only |
| kernel/include/ax | 20 (limine.h excluded, keeps 0BSD) | GPL-3.0-only |
| kernel/lib | 1 | GPL-3.0-only (confirm original, see section 2) |
| kernel/sched | 4 | GPL-3.0-only |
| kernel/ top level (`Makefile.inc`) | 1 | GPL-3.0-only (build glue, owner decides) |
| make/ | 1 | MIT (tools) |
| repo root (`Makefile`, `Kconfig`) | 2 | MIT (tools), owner decides |
| scripts/ (incl. scripts/vm, 5 files) | 20 | MIT |
| tests/make | 24 | MIT |
| tests/host | 10 | MIT, except files that include kernel code, owner decides |
| tests/boot | 2 | MIT |
| tests/qemu | 2 | MIT |
| tests/serial | 2 | MIT |
| tests/doctor | 1 | MIT |
| userspace/tests/abi-check | 10 | MIT (test code) |
| Total | 118 | |

The expected-license column follows LICENSE; it is a proposal, not a decision. No line may mention the syscall exception while it is a draft. The SPDX pass itself is not started and is T027, unclaimed.

## 9. Cross-check against main (2026-11-28, after T027 sweep)

Section 8's table is superseded by main: the sweep tagged the original code. Disagreements with the "files without SPDX" list in docs/THIRD-PARTY.md are in the L14 report, not repeated here. Untagged on main outside `agents/`: 107 files, of which none is a third-party source file wrongly tagged.
