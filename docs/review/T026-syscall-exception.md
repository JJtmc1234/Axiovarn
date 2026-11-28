<!-- SPDX-License-Identifier: MIT -->
# T026 review: Axiovarn syscall exception (draft 0)

Author: L14-W10 (part of T026, team W10 to W12). Date: 2026-11-28.
For: JJ, Atlas and legal counsel, via L14 and Archie.
Reviewed: `LICENSES/Axiovarn-syscall-exception-DRAFT.txt`, against `LICENSE`, `docs/LICENSING.md`, `LICENSES/GPL-3.0-only.txt` (section 7), `docs/SYSCALL-ABI.md`, `kernel/include/ax/`.

**This memo is an engineering review, not legal advice.** Nothing here is a conclusion about enforceability in any jurisdiction. Every point marked COUNSEL needs a lawyer. I did not edit LICENSE, LICENSES/ or the draft. Proposed text below is a proposal only.
I could not test SPDX tooling: `reuse`, `spdx-tools` and `license-expression` are not installed on this host. SPDX statements come from my knowledge of the spec and must be checked against the current spec and tools before use.

## 1. Summary

1. The draft is structurally sound: GPL-3.0 section 7 allows additional permissions, so there is no inherent conflict with GPL-3.0-only. Its exclusions (a) to (c) are written as limits of the grant, which is the right shape (see 3.5).
2. It has real ambiguities that would matter in a dispute: what "only through its normal user space interface" covers, a moving reference to a draft doc, a wrong header path, and no treatment of the uapi headers, vDSO or libc.
3. **Biggest practical problem: the ABI headers are GPL and shared with userspace.** `kernel/include/ax/syscall.h` says "Shared by kernel and userspace". A proprietary program or a permissive libc (musl is MIT) that includes them copies GPL-3.0-only material. As drafted, the permission does not clearly cover that. Decide this first.
4. Who may grant the exception is unresolved. Only copyright holders can add it, and the repo says "Multiverse Enterprises, and contributors". There is no recorded contributor agreement, and much code is written by AI agents. COUNSEL.
5. SPDX: use `GPL-3.0-only WITH AdditionRef-Axiovarn-syscall-exception` once adopted, with the text in `LICENSES/AdditionRef-Axiovarn-syscall-exception.txt`. Fallback: a LicenseRef. Details in section 5. Nothing may use either form until adoption.

## 2. Scope as intended
`docs/LICENSING.md`: proprietary user space programs may run and use ordinary system calls; proprietary kernel modules and modified GPL kernel code are not covered. The draft's intent matches that. My comments are about whether the words achieve it.

## 3. Ambiguities and problems in the text

### 3.1 "interacts with the kernel only through its normal user space interface"
- "only" is too strong. Real programs also use device files and their ioctls, `/proc` and `/sys` style files, signals and signal frames, ptrace, shared memory, the auxv, the executable loader contract, and the vDSO. The draft lists only "system call instructions and system call numbers, arguments, data structures and constants". A program that reads a device node via ioctl may fall outside "only", even though that is ordinary use.
- "documents as its user space ABI" depends on `docs/SYSCALL-ABI.md`, which is currently a draft ("Status: draft by L05-W01", parts "NOT CONFIRMED"). It also moves over time. Which version applies to a binary built against an older kernel? Proposal: reference a versioned ABI definition and say later additions to the documented ABI are covered from their publication.
- Circularity: the kernel authors decide what counts as "documented". Anything they leave undocumented loses the permission. Counsel should decide if that is intended.
- The Linux-compatible number range (0..511) mirrors Linux numbers. The draft does not distinguish them from native numbers (4096+). Both should be covered the same way.

### 3.2 Wrong and missing references
- The draft names `kernel/include/uapi` "once that directory exists". It does not exist. The real shared headers are in `kernel/include/ax/` (`syscall.h`, `abi_types.h`) alongside purely internal headers (`sched.h`, `gdt.h`, ...). The exception must identify the exact set of public headers, and kernel/include/ax mixes public and internal ones. Proposal: split the public ones into a `uapi` directory now, before more userspace depends on them.
- No kernel header currently has an SPDX line (only `limine.h` has one, an upstream notice). By `LICENSE` policy they default to GPL-3.0-only.

### 3.3 Uapi headers and libc (highest impact)
- Including `syscall.h` or `abi_types.h` in a proprietary program, or in an MIT or LGPL library, reproduces GPL material (constants, struct layouts, possibly inline code). The draft grants permission for a program that "interacts... through" the numbers and structures. It does not say a program may include or copy the header text. Linux handled this with a syscall note on the uapi headers specifically.
- Options for counsel and Atlas:
  A. License the uapi headers separately and permissively (MIT or similar). Cleanest for libc authors; no exception needed for them. The kernel itself stays GPL.
  B. Keep them GPL-3.0-only WITH the exception and say expressly that the exception covers use and inclusion of the uapi headers, including copying macros and inline functions into the program.
- Related: layouts and numbers were chosen to equal Linux's, and `abi-check` compares against the host's Linux headers. I saw no verbatim copying, but I did not audit provenance line by line. COUNSEL: confirm that matching an interface in this way is acceptable. Do not paste Linux uapi text into these headers.

### 3.4 vDSO and kernel-provided user pages
- The draft lists this as an open point. A vDSO (or any code the kernel maps into a process) is built from kernel sources, so it is kernel code executing in user space and linked dynamically with the program. No vDSO exists in the tree yet (`rg` finds none), so this can be settled before it is created.
- Proposal: the exception covers running such pages as part of normal operation and calling into them. It does not cover modifying or redistributing them separately, except under GPL. Alternatively license any such code permissively from the start.
- Also consider boot-time user code (initramfs images, userspace helpers) distributed alongside the kernel. See 3.7.

### 3.5 Section 7 mechanics and conflicts with GPL-3.0-only
- GPL-3.0 section 7 supports "additional permissions" and says removal by downstream is allowed. The draft's last paragraph ("delete this exception from your version") matches this. The sentence "you may extend this permission to your version" is confusing: section 7 lets you add permissions only to material you add, and recipients may remove the exception from any copy. Proposal: restate in section 7 terms (see 6).
- Exclusions (a) to (c) are limits on what the permission covers. They are not additional restrictions on the GPL, so section 10 and the "further restriction" clause in section 7 should not remove them. Keep them phrased as scope ("this permission does not extend to"), never as obligations or prohibitions on licensees. COUNSEL.
- "to run" adds nothing: GPL-3.0 section 2 already lets everyone run the covered work. The exception's real function is on conveying a program that otherwise might be a "work based on" the kernel. Say that plainly.
- "Such a program is not a work based on the kernel merely because it makes system calls": a statement of legal conclusion. A court is not bound by the licensor's characterization of derivation. Safer form is a grant: "you may convey such a program under terms of your choice, whether or not it is a covered work". "merely" invites argument about what else counts.
- GPL-3.0-only is the base. Because the exception cites section 7 of version 3, any future relicense needs recheck.
- Section 6 (installation information) of GPLv3 still applies to the kernel in consumer devices. This is not a conflict, but it belongs in the explanation of what the exception does not do.

### 3.6 Defined terms
- "the Axiovarn kernel" is undefined. Does it include `boot/` glue, `arch/`, build scripts, and the modified third-party files in `kernel/`? `LICENSE` section 1 lists kernel/, boot glue and arch code. Use that or a defined list.
- "program" collides with GPL's "the Program". Use a different defined term (for example "User Program").
- (c) "copies of the kernel or of those files that you distribute" is vague about "those files" and partly redundant with (b). Merge or clarify.
- "kernel privilege" and "kernel's address space" in (a): ambiguous for user-mode drivers (they run in user space and use syscalls, so they are covered) and for code the kernel loads and runs such as bytecode (eBPF-like) or JIT output (excluded; likely intended). State the intended answer for user-space drivers explicitly: policy decision for JJ and Atlas, because it decides whether proprietary drivers can exist as user-space servers.

### 3.7 Aggregation and distribution
- Shipping a proprietary program on the same ISO, disk image or filesystem as the kernel is mere aggregation under GPL practice. Say so, to prevent doubt. COUNSEL on the wording.

### 3.8 Authority to grant (enforceability)
- The exception can only be granted by holders of copyright in the covered code. `LICENSE` says "Copyright (c) 2026 Multiverse Enterprises, and contributors." If contributors keep their copyright and license only under GPL-3.0-only, their files do not carry the exception unless they agree. No CLA, DCO or assignment is recorded in the repo.
- Most code appears to be written by Claude agents on JJ's behalf. Copyright ownership and authorship of AI-generated code is unsettled and jurisdiction-dependent. COUNSEL. The draft itself says "Written by Archie", which counsel should see.
- Imported or derived code in `kernel/` cannot carry the exception unless its licensor agrees. `limine.h` is under an upstream permissive notice and is unaffected. Any GPL-only third-party code that enters the kernel would block the exception for its files. Keep a list; the audit part of T026 should cover it.
- Per-file notices: section 7 additional permissions should appear in each file notice (via SPDX) so a recipient who receives a single file sees them. Unclear in the current policy.

### 3.9 Other
- No statement of how the exception relates to a licensee's GPL violation. Section 8 termination ends the license including the exception; fine, but state it.
- No warranty or liability text; inherited from GPL sections 15 and 16. Fine.
- The Linux note and similar texts are existing precedents (Linux syscall note, GCC Runtime Library Exception, Classpath exception). Counsel may compare scope. Do not copy their text: the Linux note is tied to GPL-2.0, as the draft says.

## 4. LGPL interaction (answers the draft's open point)
- Original libraries are LGPL-3.0-only (`LICENSE` section 2). LGPL-3.0 is GPL-3.0 plus extra permissions, so it is compatible with the GPL-3.0-only kernel in the direction that matters: LGPL libraries may call the kernel via syscalls with no extra grant, since they are separate works.
- The exception is only needed where a library or program takes GPL material from the kernel tree (the uapi headers, vDSO). This is why 3.3 matters more for libraries than for programs.
- LGPL-3.0 section 4 conditions (relinking, notices) fall on the library's users and are unaffected by the syscall exception. The detailed relinking list is another part of T026 (W11/W12), not covered here.
- Agreed with W11 (docs/review/T026-lgpl-obligations.md, section 6): every original LGPL library file stays plain `LGPL-3.0-only` in SPDX. The AdditionRef form in section 5 applies only to kernel files, and to the public ABI headers only under option B of 3.3. Under option A those headers carry a permissive identifier instead. An LGPL library that includes the headers is covered only if the exception expressly allows copying and using header contents, including macros and inline functions, as the proposal text in section 6 does.
- The exception should not purport to relicense the LGPL libraries or loosen their terms.

## 5. SPDX form

Facts to verify against the current spec (not tested here):
- SPDX license expressions allow `WITH` only with a license exception from the SPDX list. The list has no entry for this exception (the Linux syscall exception, `Linux-syscall-note`, is tied to GPL-2.0 and must not be used).
- Spec version 2.3 added user-defined additions: the `AdditionRef-<idstring>` form. So the expression would be:

  `SPDX-License-Identifier: GPL-3.0-only WITH AdditionRef-Axiovarn-syscall-exception`

  The addition text goes in `LICENSES/AdditionRef-Axiovarn-syscall-exception.txt` (REUSE convention: file name matches the identifier). Tool support for AdditionRef may be uneven; check the versions of the tools used.
- Fallback if tools reject AdditionRef: a complete user-defined license, `LicenseRef-Axiovarn-GPL-3.0-only-with-syscall-exception`, with the full combined text in `LICENSES/`. Downside: machines no longer see it as GPL-3.0-only plus exception. Prefer AdditionRef.
- Wrong forms to avoid: `GPL-3.0-only WITH Axiovarn-syscall-exception` (not on the list; invalid), `GPL-3.0-only AND LicenseRef-...` (means both apply, not an exception), and inventing a `-with-exception` ID in the SPDX namespace.
- Until adoption no SPDX line may use either form (as `docs/LICENSING.md` states). The file `LICENSES/Axiovarn-syscall-exception-DRAFT.txt` should not be renamed to the final identifier until then.

## 6. Proposed replacement text (for counsel to rework, NOT adopted)

```
Axiovarn system call exception (proposal for draft 1)

As an additional permission under section 7 of the GNU General Public
License version 3, the copyright holders of a file carrying this
exception give you permission to convey a User Program, and the
Public Headers, under terms of your choice, even if the User Program
would otherwise be a work based on the Axiovarn kernel.

"User Program": software that runs outside the kernel's address space
and privilege level and uses the kernel only through the Public
Interface.

"Public Interface": the system call instruction convention, system
call numbers, errno values, data structures, constants and device or
file interfaces that are published in the Public Headers or in the
ABI specification (docs/SYSCALL-ABI.md) at the version current when
you obtained the kernel, and later additions to it.

"Public Headers": the files under kernel/include/uapi.

You may include, copy and use the contents of the Public Headers
(including macros and inline functions) in a User Program.

This permission does not extend to: (a) code that runs in the kernel's
address space or at kernel privilege, including modules and drivers;
(b) modifications of kernel files other than the Public Headers, or
works derived from them; (c) the kernel files themselves when you
distribute them. Distributing a User Program together with the kernel
on the same medium is aggregation and does not by itself make either a
work based on the other.

You may remove this permission from your copy of any file, as GPL
section 7 allows.
```
Open choices in this text: user-space drivers (3.6), vDSO treatment (3.4), headers option A or B (3.3).

## 7. Questions for decision (via L14 to Archie)
1. Headers: separate permissive license (option A) or exception-covered GPL (option B)? Split `kernel/include/ax/` into public uapi and internal now?
2. Are user-space drivers and servers covered?
3. vDSO and kernel-provided user code: covered for use, or permissively licensed from the start?
4. Contributor rights: adopt a CLA, DCO plus explicit exception consent, or assignment? How are AI-authored contributions handled? COUNSEL.
5. SPDX: AdditionRef (preferred) or LicenseRef? Check tool support first.

## 8. Not covered
Relinking list, third_party audit and TODO items outside T026 part W10. Counsel review of this memo and of the exception is required before adoption.
