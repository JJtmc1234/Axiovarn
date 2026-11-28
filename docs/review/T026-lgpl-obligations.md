<!-- SPDX-License-Identifier: MIT -->
# T026 review pack: LGPL-3.0-only obligations for original system libraries

Author: L14-W11 (worker, team L14). Date: 2026-11-28. Status: DRAFT for L14, then Archie, JJ, Atlas and counsel.

**This is an engineering checklist, not legal advice. Qualified legal counsel must review it before anything in it is relied on, and before Axiovarn is distributed.** I am not a lawyer. Where a statement comes from the license text in `LICENSES/` I cite the section. Where it comes from my general knowledge it is marked `[VERIFY]` and counsel should confirm it.

Scope: policy in `docs/LICENSING.md` (Q94 option B): original system libraries are `LGPL-3.0-only`. This file covers what that obliges us to do when Axiovarn ships those libraries, especially linked statically, and how it interacts with musl (MIT) and statically linked tools. It does not review the syscall exception draft or `third_party/` (other T026 parts). It changes neither `LICENSE` nor `LICENSES/`.

State of the repo when written: no original system library exists on main yet (`userspace/` holds only `tests/`), musl, dash and toybox are listed in `docs/THIRD-PARTY.md` as pending. So this is a plan for obligations that will start to bind when the first library is shipped, not an audit of shipped code.

## One-page summary: top 5 decisions for JJ and Atlas (with counsel)

Engineering view, not legal advice; counsel must review. `[VERIFY]` markers in the body are kept. Details are in the numbered sections below.

| # | Decision | Options | Consequence |
|---|---|---|---|
| 1 | **Licence of the future original libc** (section 6) | (a) permissive, MIT-like; (b) LGPL-3.0-only, dynamic linking only, say so for static users; (c) LGPL plus a static-link permission (new text, counsel) | Today libc is musl (MIT), no burden. With (b) or (c)-less LGPL and static linking allowed, every static binary, ours and third parties', is a Combined Work needing a relink kit (the glibc trap). (a) removes it; (b) limits it. |
| 2 | **Static linking policy for original LGPL libraries** (sections 3, 4) | (a) dynamic by default (4d1), a short listed set of static binaries with relink kits; (b) allow static anywhere | (a) least paperwork, matches the version-aware loader plan. (b) means a relink kit, matching source, CI relink test and same-server hosting for every static binary, in the initramfs, rescue image and packages. |
| 3 | **Kernel ABI headers and vDSO** (section 6, shared with W10) | (A) public ABI headers permissive (MIT) and split from internal headers; (B) GPL-3.0-only WITH the exception, expressly covering header inclusion and the vDSO | Unresolved, libraries and programs including the headers may be pulled under the GPL. A is simplest for libc authors but needs us to hold the copyright (COUNSEL). B depends on adopting the exception first. Must be settled before any library or libc ships. |
| 4 | **Secure Boot, signing and verity** (section 5) | (a) no signing until owner key enrollment or opt-out exists; (b) sign and ship the keys or a documented disable method; (c) locked signed images | Preinstalled hardware or an appliance image is probably a User Product, so Installation Information is required. (c) is incompatible with LGPL/GPLv3 and with PHILOSOPHY. (a) or (b) keeps us compliant. |
| 5 | **Header licensing and the ISV statement** (sections 2, 7, 9) | (a) keep our library headers inside the LGPL s3 limits; (b) license them permissively; plus publish an SDK note "link dynamically or supply object files" | Large inline code in headers makes proprietary object code subject to notice duties. A plain SDK note keeps proprietary apps compliant without lawyers. Contributor consent or a CLA is needed for any later relicense (W10 3.8). |

Also: GPLv2-only tools must not link our LGPLv3 libraries (section 6). No library exists yet; nothing here has been tested.

## 1. Ground facts from the license text

- LGPL-3.0 is GPL-3.0 plus extra permissions (`LICENSES/LGPL-3.0-only.txt`, section 0). Every obligation of GPLv3 on conveying still applies unless the LGPL relaxes it. "Only" means no "or later"; every library file needs the identifier `LGPL-3.0-only` and nothing else attached (no `WITH`, no AdditionRef). **No SPDX line may mention the syscall exception** (it is not adopted).
- Defined terms (LGPL section 0): *Library* (our libs), *Application* (any program that uses a Library facility but is not itself the Library), *Combined Work* (Application + Library), *Linked Version*, *Minimal Corresponding Source*, *Corresponding Application Code*.
- Conveying a Combined Work is allowed under terms of our (or the app author's) choice, **provided** the terms "effectively do not restrict modification of the portions of the Library contained in the Combined Work and reverse engineering for debugging such modifications" (section 4, lead-in), and items 4a to 4e below are done.

## 2. Section 4 checklist for every Combined Work we ship

Applies to every binary in the ISO, rootfs, initramfs, rescue image and packages that contains Library code, whether dynamic or static.

- [ ] **4a Prominent notice** with each copy that the Library is used and that it and its use are covered by the LGPL. Decide where: `/usr/share/licenses/<pkg>/NOTICE`, installer license screen, package metadata, and a top-level file on the ISO. "Prominent" is a legal judgement `[counsel]`.
- [ ] **4b Ship the GPLv3 and LGPLv3 texts** with the Combined Work (`LICENSES/GPL-3.0-only.txt`, `LICENSES/LGPL-3.0-only.txt`). Plan: installed under `/usr/share/licenses/common/`, referenced from every package. Static binaries copied into a bare initramfs or a standalone download also need them next to the artifact.
- [ ] **4c Runtime copyright notices.** If a Combined Work prints copyright notices while running (`--version`, `--about`, a splash), include the Library's copyright notice there and point to where the GPL and LGPL texts are. Rule for our own tools: any tool that prints a copyright banner must list linked LGPL libraries.
- [ ] **4d Choose one per Combined Work:**
  - **4d0 (relink)**: convey the Minimal Corresponding Source and the Corresponding Application Code in a form that lets the user recombine or relink the Application with a modified Library, in the manner of GPLv3 section 6. This is what static linking requires. See section 3.
  - **4d1 (shared library)**: use a *suitable shared library mechanism*: it uses at run time a copy of the Library already on the user's system, and works with a modified, interface-compatible Library. See section 4.
- [ ] **4e Installation Information**, but only if GPLv3 section 6 would require it and only as far as necessary to install and run the relinked Combined Work. See section 5.
- [ ] **Header code (LGPL section 3).** If an Application's object code incorporates material from our Library headers beyond numerical parameters, struct layouts and accessors, or small macros/inline functions/templates of ten lines or fewer, then 3a (notice) and 3b (ship GPL and LGPL) apply. Decision for JJ: keep public headers within that exception, or license the headers more permissively (possible only if we hold the copyright in them; contributor and AI-authorship questions apply, see the W10 memo section 3.8). `[counsel]`
- [ ] **Library facilities that call back into the Application (LGPL section 2)**: if we modify a Library so it requires application-supplied functions/data, we must make a good-faith effort that it still works without them, or convey under GPL. Design rule for our libs: no mandatory application-supplied hooks other than arguments.

## 3. Static linking: relink obligations (4d0)

A statically linked program with our Library code is a Combined Work and has no shared-library route, so 4d0 is the only option. For each such binary we ship, the recipient must be able to rebuild it with a modified Library.

Relink kit, per statically linked binary or per image (`relink/<binary>-<version>/`), minimum contents `[VERIFY with counsel]`:

- [ ] The Application's object files, or static archives of them, in linkable form (not stripped of symbols needed to link). Alternatively the Application's full source under a license that permits modification and relinking, if we own it.
- [ ] The Library's Minimal Corresponding Source for the exact Linked Version (git commit hash, tarball and sha256), including build scripts and configuration.
- [ ] The libc, startup files (`crt*.o`), and any other archives that the final link needs, with versions. For musl this means `libc.a` and `crt1.o`, `crti.o`, `crtn.o` of the pinned release (see section 6).
- [ ] The exact link command, link order, linker script, flags, and the toolchain version (binutils and compiler) used. A `Makefile` or `relink.sh` that runs the link offline, with no network and no key.
- [ ] Instructions (README) for installing the result (see 4e, section 5).
- [ ] Everything in "a publicly documented format, no special password or key for unpacking" (GPLv3 section 6, last paragraph of the Installation Information clause) `[VERIFY]` that this applies to the kit and not only to Installation Information.
- [ ] A test in CI that actually relinks a shipped static binary against a modified Library inside QEMU/KVM and boots or runs it. Per project rules we must not claim the kit works until that has been run.

Delivery of source and kit (GPLv3 section 6, options a to e, referenced from LGPL 4d0):

- [ ] Choose per artifact: (a) source on the same physical medium, (b) written offer valid at least three years for physical media, (d) same-place network access for downloads with equal access to the source (the ISO and its source and kit must be downloadable from the same place, kept available as long as the ISO is offered), (e) peer-to-peer with notice. Recommended: ISO plus a matching source ISO or a source archive with the kit, same server, same release tag. Hosting needs JJ's authorization (CLAUDE.md).
- [ ] Source must match the shipped binaries exactly: record the commit hash in the image (`/etc/axiovarn-release` or similar) and keep tags.
- [ ] Package manager (T012): every binary package of a Library or of a statically linked Combined Work needs a source package or kit on the same channel, for both stable and dev channels, and for as long as the binary is served.

Practical consequence: **minimize static linking of original LGPL libraries.** Static binaries in the initramfs, rescue image or busybox-style tools multiply relink kits. Prefer dynamic linking and keep static linking for a short, listed set of binaries.

## 4. Dynamic linking route (4d1)

- [ ] The Library ships as a shared object with a stable SONAME and symbol versioning, so an interface-compatible modified copy can replace it. `docs/ARCHITECTURE.md` already plans "version aware dynamic linking and multiple library versions side by side"; that supports this.
- [ ] The dynamic loader must use the copy on the user's system. No hash pinning, no embedded copy, no check that refuses a modified Library, no read-only signed system image that the owner cannot change. (Philosophy: the owner can always modify; this matches.)
- [ ] Do not combine the Library into a single "multi-call" blob with the Application, and do not prelink in a way that breaks replacement. `[VERIFY]` effect of any future prelink or caching on "operates properly with a modified version".
- [ ] 4a to 4c and (if applicable) 4e still apply.

Recommendation: dynamic by default, 4d1. That makes ordinary proprietary apps and our own tools compliant with the least paperwork.

## 5. Installation Information and anti-tivoization

Source: LGPL 4e, GPLv3 section 6 (`LICENSES/GPL-3.0-only.txt`, lines on "User Product" and "Installation Information").

- Obligation arises only if the Combined Work is conveyed **in, with, or specifically for use in a User Product** (a consumer product, or anything designed or sold for incorporation into a dwelling; doubtful cases resolve in favor of coverage) **and** the transaction transfers the right of possession and use. It does not apply if nobody retains the ability to install modified code (ROM example).
- Plain reading: a downloadable ISO installed by the owner onto an ordinary PC, with no keys we control, needs no extra Installation Information beyond the install instructions `[counsel]`. A general-purpose computer sold to consumers is probably a User Product; if Axiovarn is ever preinstalled on hardware, or shipped as an appliance image, this binds.
- [ ] **Keys and boot chain.** If we ever ship Secure Boot signed images, a signed kernel/initramfs/rootfs, dm-verity, measured boot lockouts or any scheme that stops a modified Library or relinked binary from running, we must give the owner the means to do it: enroll their own key, a documented method to disable verification, or the signing keys. Design rule: **owner key enrollment and verification opt-out must exist** before any signing is introduced. (Consistent with `docs/PHILOSOPHY.md`: no artificial hardware restrictions, owner can always change.)
- [ ] Immutable or atomic root designs: the owner must be able to remount writable or replace the Library and run it.
- [ ] Updates: the update system must not overwrite or reject a user-modified Library silently (`PHILOSOPHY.md` already requires interactive merge and keeping the user's file). Per GPLv3 section 6, no obligation to support or update a modified system, and network access may be denied if the modification harms the network.
- [ ] Document the install procedure for a relinked binary or replaced library in the kit README.

## 6. Interaction with musl (MIT) and statically linked tools

Facts from the repo: musl 1.2.6 pinned, pending import, MIT (`docs/THIRD-PARTY.md`). dash, toybox pending.

- MIT permits static linking into anything. musl itself imposes no relink or source duty on a binary beyond keeping its notice: **ship musl's copyright and permission notice with binary distributions.** [VERIFY] musl's `COPYRIGHT` file also lists a few files under other permissive terms (BSD-type and others); ship that file as a whole and check the exceptions at import time.
- A program statically linking musl and an original LGPL library is a Combined Work. musl does not change the LGPL duties. Practical effect: musl's `libc.a`, `crt*.o` and the pinned version must go into the relink kit (section 3) so the user can relink offline.
- musl (MIT) and LGPL-3.0 are compatible: the LGPL library may call musl, and musl needs no relicense. The combined binary is conveyed under our terms plus the LGPL conditions on the Library part.
- **GPL-2.0-only tools are not compatible** with LGPL-3.0 or GPL-3.0 code in one binary `[VERIFY]`. Any imported tool must be checked: BSD/0BSD/MIT tools (dash, toybox) are fine; a GPLv2-only tool must not statically (or dynamically) link our LGPLv3 libraries. GPL-2.0-or-later and GPL-3.0 tools are fine. Record the version, "only" or "or later" per tool in `docs/THIRD-PARTY.md`.
- **Our own MIT tools** that link an LGPL library: MIT is a term of our choice, so allowed, but each is a Combined Work and section 2 and section 3 above apply. Their MIT notice does not remove the Library's LGPL notices.
- **Biggest policy risk: the libc choice.** Today libc is musl (MIT), so ordinary static binaries carry no LGPL burden. `docs/ARCHITECTURE.md` says an original libc may come later. If that libc is LGPL-3.0-only and static linking is allowed, **every static binary on the system (and every third-party static program) becomes a Combined Work needing a relink kit**, the same trap as glibc. Decision for JJ and Atlas: make the original libc MIT/permissive, or LGPL with dynamic-only and a clear statement for static users, or LGPL plus a static-linking permission (which would be a new license text and needs counsel).
- **Kernel ABI headers and the vDSO.** Shared statement agreed with L14-W10 (see `docs/review/T026-syscall-exception.md`, sections 3.3, 3.4 and 4 on agent/L14-W10, c55c12f): "The kernel's public ABI headers (currently `kernel/include/ax/syscall.h` and `abi_types.h`, mixed in with internal headers; no `kernel/include/uapi` exists yet) and any kernel-supplied user-space code (a future vDSO) are GPL-3.0-only by default. The syscall exception is not adopted, so today a library or program that includes those headers, or links against such code, may be pulled under the GPL. Two options need a decision by JJ and Atlas, with counsel: (A) license the public ABI headers permissively (e.g. MIT) and keep them separate from internal headers, or (B) keep them GPL-3.0-only WITH the exception and have the exception expressly cover inclusion of the headers and use of the vDSO. This must be resolved before any original library or libc is distributed. Syscalls made by LGPL libraries need no extra grant, because the libraries are separate works. The exception does not change LGPL terms." Relicensing the headers requires that we hold the copyright (COUNSEL). Library files stay plain `LGPL-3.0-only`; The SPDX `AdditionRef` form applies to the public ABI headers only under option B and only after adoption; under option A they carry a permissive identifier (e.g. MIT). Kernel files keep GPL-3.0-only (plus the exception once adopted).

## 7. What the Axiovarn userspace distribution must ship (summary)

- [ ] `LICENSES/GPL-3.0-only.txt`, `LICENSES/LGPL-3.0-only.txt`, `LICENSES/MIT.txt` installed on the target, referenced from every package.
- [ ] Per-package notice listing each Library used and its license, covering 4a and 4c.
- [ ] Complete corresponding source for every shipped Library and for the kernel and GPL parts, matching hashes and tags, same place as the binaries.
- [ ] Relink kits for every statically linked Combined Work (section 3), or a dynamic build.
- [ ] musl `COPYRIGHT` and other third-party notices (`docs/THIRD-PARTY.md` made complete: name, exact version, source URL, sha256, license, "only"/"or later").
- [ ] Documented procedure to replace a system library and relink a binary on a running system and inside the installer.
- [ ] No EULA, installer or app-store term that forbids modification of the Library or reverse engineering for debugging modifications (LGPL section 4 lead-in).
- [ ] No technical lock (signing, verity, DRM-style checks) without owner key enrollment or opt-out (section 5). GPLv3 section 3 also says a covered work is not part of an effective technological measure for anti-circumvention purposes `[counsel]`.
- [ ] Patent notes: conveying under GPLv3/LGPLv3 grants downstream patent licenses and has rules on "knowingly relying" on patent licenses (GPLv3 section 11). Counsel should look at this before any patented codec or algorithm goes into a Library.

## 8. Per-library tracking table (to start when the first Library lands)

`docs/LICENSING.md` says relinking provisions are tracked per library. Proposed format, one row per original Library:

| Library | SPDX | Linking modes shipped | Static users (binaries) | Relink kit location | Source package/tag | Notice location | Status |
|---|---|---|---|---|---|---|---|
| (none yet) | | | | | | | |

## 9. Open questions for counsel and the executives

1. Does shipping Axiovarn as an installable ISO or preinstalled on hardware make it a User Product, and which transaction forms trigger Installation Information?
2. Is a relink kit of object files plus build script sufficient for 4d0 in our case, and is the proposed same-server source offer sufficient for GPLv3 section 6(d)?
3. Libc policy: permissive original libc, LGPL dynamic-only, or an LGPL static-link permission?
4. Header licensing: keep headers inside the LGPL section 3 exception, or license them permissively?
5. Kernel ABI headers and vDSO: option A or B (summary item 3)? Does the LGPL then work for libraries that include them?
6. Do third-party developers get a plain statement ("link dynamically or give us object files") in an SDK notice, and who writes it?
7. Contributor consent: a later relicense of any original library needs agreement of all copyright holders; is a CLA or DCO needed now? (outside this file's scope)

## 10. What I did not verify

- No library, binary or relink exists yet, so nothing here has been tested. No relink test was run.
- Statements marked `[VERIFY]` or `[counsel]` come from general knowledge of the licenses, not from running anything.
- I did not read musl's source or its `COPYRIGHT` file (not imported on main).
