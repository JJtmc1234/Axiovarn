# Userspace third-party license audit (L05-W04, T010)

Status: audit of source tarballs, 2026-11-28. Not legal advice. Everything below is
what the license files and source headers actually say; judgments are marked
**Assessment**. Policy being checked: JJ's decision Q94 option B of 2026-11-28
(docs/LICENSING.md, LICENSE, LICENSES/): original kernel **GPL-3.0-only**, original system
libraries **LGPL-3.0-only**, original development tools, scripts and tests **MIT**, third-party
components under their **upstream licenses with notices preserved** (listed in docs/THIRD-PARTY.md).
A syscall exception for proprietary user programs exists only as a **DRAFT**
(`LICENSES/Axiovarn-syscall-exception-DRAFT.txt`); it is not adopted and no SPDX line may claim it.
New original files carry an SPDX-License-Identifier line; the repo-wide sweep is T027.
This file was written before Q94 landed under the earlier "provisional GPLv3/LGPLv3/MIT" wording;
it was reconciled with the decision on branch `agent/L05-W04-merge`. The findings (what each upstream license says)
did not change; only how they are judged against the policy did.

## What was read

Tarballs fetched to a scratch dir (not committed). SHA-256 so the exact input is reproducible:

| Package | Archive | sha256 |
|---|---|---|
| musl 1.2.5 | musl.libc.org/releases/musl-1.2.5.tar.gz | a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4 |
| dash 0.5.12 | gondor.apana.org.au/~herbert/dash/files/dash-0.5.12.tar.gz | 6a474ac46e8b0b32916c4c60df694c82058d3297d8b385b74508030ca4a8f28a |
| toybox 0.8.11 | landley.net/toybox/downloads/toybox-0.8.11.tar.gz | 15aa3f832f4ec1874db761b9950617f99e1e38144c22da39a71311093bfe67dc |
| toybox 0.8.12 | landley.net/toybox/downloads/toybox-0.8.12.tar.gz | ad88a921133ae2231d9f2df875ec0bd42af4429145caea7d7db9e02208a6fd2e |
| busybox 1.36.1 | busybox.net/downloads/busybox-1.36.1.tar.bz2 | b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314 |
| sbase | github.com/michaelforney/sbase master tarball (unpinned snapshot) | fceffada9bd75b91b0092426990708c2d04b4a24a62d73c027b270352eaa92f4 |
| oksh | github.com/michaelforney/oksh master tarball (unpinned snapshot) | ca4d81e40f4692275db1bba262ba7f5734b87abc2fba8259ae737b2d45e91ec7 |

musl's `.asc` signature: not verified in this first pass; **verified later for 1.2.6, see Update 2.**
sbase and oksh were taken from master, not a release; pin a commit before use.

## Summary

| Component | License (as found) | Evidence | Fit with Q94 (kernel GPL-3.0-only / libs LGPL-3.0-only / tools MIT / third-party as upstream) |
|---|---|---|---|
| musl 1.2.5 | MIT, plus permissive third-party parts | `COPYRIGHT` | OK. Static linking into anything is fine. Needs notice retention (see below). |
| dash 0.5.12 | BSD-3-Clause; one GPL-2.0-or-later *build helper* | `COPYING`, `src/mksignames.c`, `src/Makefile.am` | OK with one flagged item (mksignames). |
| toybox 0.8.11 and 0.8.12 | 0BSD (build-time kconfig is GPLv2, not shipped) | `LICENSE`, `kconfig/README`, `www/license.html` | OK. Best fit for a permissively licensed userland (Q94: third-party under upstream license). |
| busybox 1.36.1 | **GPL-2.0-only** | `LICENSE` | **Not compatible** in one combined work with GPLv3. See risk 1. |
| sbase (master) | MIT | `LICENSE` | OK. |
| oksh (master) | Public domain / ISC-style / BSD, per file headers | `README.pdksh`, file headers | OK, but per-file, needs a full header sweep before import. |

## Per component

### musl 1.2.5, MIT
`COPYRIGHT` states: "musl as a whole is licensed under the following standard MIT license" (Copyright 2005-2020 Rich Felker, et al.).
Third-party parts listed in the same file, all said to be compatible with MIT:
- TRE regex (`src/regex/reg*`, `tre*`): 2-clause BSD.
- Math (`src/math/*`, `src/complex/*`): Sun Microsystems, David Schultz, Kargl, Evans, Moshier, Arm; "extremely permissive terms" (per-file comments).
- `src/crypt/crypt_des.c`: BSD (David Burren). `crypt_blowfish.c`: public domain with fallback permissive license.
- `src/stdlib/qsort.c` smoothsort: MIT-style. ARM/AArch64 memcpy/memset: BSD / Arm; irrelevant for x86-64.
- Public headers (`include/*`, `arch/*/bits/*`) and crt files (`crt/*`, `ldso/dlstart.c`, `arch/*/crt_arch.h`) may be used without the attribution notice.
- A grep for "gpl" finds only `include/elf.h`, which is the constant `STO_ALPHA_STD_GPLOAD` (Alpha global pointer), not a license. False positive.

**Assessment:** statically linking musl into every userspace program is license-clean. Binary distributions
must carry the MIT notice (and the BSD notices for TRE/DES if those objects are linked). Put `COPYRIGHT` verbatim in the rootfs, e.g. `/usr/share/licenses/musl/COPYRIGHT`.

### dash 0.5.12, BSD-3-Clause
`COPYING`: Copyright 1989-1994 Regents of the University of California, 1997 Christos Zoulas, 1997-2005 Herbert Xu; derived from Kenneth Almquist's shell; 3-clause BSD text (no-endorsement clause included).
Second section of `COPYING`: `mksignames.c` "is not directly linked with dash. However, its output is." It is Copyright 1992 FSF, GNU Bash, GPL version 2 **or any later version**. `src/Makefile.am` lists `mksignames` among `HELPERS` and builds `signames.c` from it.

**Risk 2 (low to moderate, unresolved):** the generated `signames.c` (a table of signal names) is compiled into the dash binary.
Whether GPL output-of-a-tool terms reach the binary is a legal question I cannot settle. Because the helper is GPL-2.0-or-later it could be
treated under GPLv3 anyway, so the likely worst case is a GPLv3-compatible notice, not a conflict with the Q94 policy. Cleanest mitigation: replace the generated
`signames.c` with a hand-written table (it is just names from our own ABI errno/signal list) so no GPL code is on the path. Ask W05 (shell builder) to do this if dash is chosen.

### toybox 0.8.11 and 0.8.12, 0BSD
`LICENSE` is "Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted" (Copyright 2006, 2019 Rob Landley), which is the Zero Clause BSD text.
`www/license.html` says "Toybox is released under the Zero Clause BSD license (SPDX: 0BSD)". **Confirmed for both versions: `LICENSE` is byte-identical between 0.8.11 and 0.8.12 (`diff` clean).**
Caveats found:
- `kconfig/` (the menuconfig build tool) is GPL; its `README` says "The build infrastructure in this directory is still GPLv2" and that none of its code winds up in the resulting binary. This matches our check: no GPL/LGPL text in `toys/`, `lib/` or `main.c` (0 files, both versions).
- 265 files in `toys/` and `lib/` carry copyright lines; no SPDX tags and no non-0BSD license text found in those directories in a keyword scan for GPL/LGPL. I did not read each file's header individually; `toys/pending/` is lower quality code and should be reviewed per tool before shipping.

**Assessment:** best fit. 0BSD does not even need a notice, and is compatible with every license in the Q94 policy; keep the upstream LICENSE text anyway, as Q94 requires notices preserved.

### busybox 1.36.1, GPL-2.0-only
`LICENSE` opens "A note on GPL versions: BusyBox is distributed under version 2 of the General Public License ... Version 2 is the only version of this license which this version of BusyBox (or modified versions derived from this one) may be distributed under." Follows with the full GPLv2 text.
Per-file: 72 files say "or (at your option) any later version", but the project-level note above overrides that for the whole. Only one SPDX tag exists (`GPL-2.0 OR MIT`). `shell/ash.c` says "Licensed under GPLv2 or later, see file LICENSE in this source tree." and retains the original BSD notice (Herbert Xu / Berkeley, same lineage as dash).

**Risk 1 (high for combination, low for coexistence):**
- GPLv2-only and GPLv3 are not mutually compatible, so busybox code must never be copied into, or linked with, the GPLv3 kernel or any GPLv3/LGPLv3 library.
- Putting a busybox *executable* beside a GPLv3 kernel in one rootfs is mere aggregation and is fine, but the executable has to ship with GPLv2 source offer and license text.
- It forces any tool compiled into the multi-call binary to be GPLv2 as well, which contradicts the Q94 rule that original tools are MIT (and busybox is GPL-2.0-only, never combinable with GPL-3.0-only code). Also it makes a consumer-OS default userland GPL-2.0-only forever.
**Recommendation:** do not make busybox the default userland or shell. If used as a stop-gap, keep it out of the repo tree (fetch at build time), document the separate license, and plan its removal.

### sbase (master), MIT
`LICENSE` is "MIT License", Copyright 2011 Connor Lane Smith, 2011-2016 Dimitris Papastamos, 2014-2016 Laslo Hunhold, with a longer contributors list. 97 `.c` files. A scan for "gpl" over the tree found nothing.
**Assessment:** fits the Q94 third-party rule directly (MIT, keep notice). Notice must be retained. Much smaller feature set than toybox; no shell.

### oksh (master)
No top-level LICENSE; `README.pdksh` is the OpenBSD readme. `alloc.c` header: "Public domain, like most of the rest of ksh". Six files carry "Permission to use, copy, modify, and distribute this software" (ISC style, `asprintf.c`, `reallocarray.c`) or 3-clause BSD text (`siglist.c`, `signame.c`, `confstr.c`).
**Risk 3 (low):** the mix is per-file, so I only sampled headers; a complete header sweep is needed before import. Also snapshot of master, not a release. Nothing GPL seen in the files I touched.

## Compatibility with the Q94 policy (docs/LICENSING.md)

- **GPL-3.0-only kernel + MIT/BSD/0BSD/ISC userland:** fine. These are permissive; they only add "keep the notice" duties. Kernel and userspace are separate programs talking through syscalls.
- **LGPL-3.0-only original libraries:** nothing in the audited set conflicts. musl itself stays MIT, so the libc is *not* LGPL. If anyone wants LGPLv3 for libraries that get **statically linked** into MIT programs (as our static non-PIE plan does), LGPLv3 requires that users can relink the program, so ship object files or use shared linking. docs/LICENSING.md already says to track the relinking provision per library; this audit found no LGPL library yet in the userspace set.
- **GPLv2-only (busybox) vs GPLv3:** incompatible when combined; see risk 1.
- **Syscall exception (was an open question, now decided as a draft):** Q94 keeps the kernel at GPL-3.0-only and records the syscall exception only as an unadopted draft needing review by JJ, Atlas and legal counsel. Until adopted, nothing in this audit or in any SPDX line may rely on or claim it. The question I raised earlier (proprietary programs calling the kernel) therefore stays open in substance until the draft is adopted.

## Recommendations

1. Default libc: musl 1.2.5 (MIT). Ship `COPYRIGHT` in the rootfs.
2. Default shell: dash (BSD-3), with `signames.c` hand-written instead of generated by `mksignames`. Alternative with fewer caveats: oksh after a header sweep.
3. Default tools: toybox 0.8.12 (0BSD) first, sbase (MIT) as fallback for missing tools. Avoid busybox.
4. Add a `NOTICES` file to the rootfs build (W06) listing each shipped component, its license and notice text.
5. Pin sbase and oksh to commits; verify musl's `.asc` against the published key (W02).

## Not checked

- Contents of per-file headers in toybox `toys/pending/`, oksh and sbase beyond sampling and keyword scans.
- Patent terms, trademark, export rules, and the GPLv3 vs GPLv3-"output" question in risk 2.
- bash, zsh, GNU coreutils, uutils (not tarball-audited here; GNU coreutils is GPLv3+ and Rust uutils is MIT by my memory, which is unverified). Ask L05 if wanted.

---

# Update 2 (2026-11-28): shipping-relevant components, signature, W03 build

Additional archives read (sha256, scratch dir only):

| Package | sha256 |
|---|---|
| musl 1.2.6 (W02's pinned version) | d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a |
| bash 5.3 | 0d5cd86965f869a26cf64f4b71be7b96f90a3ba8b3d74e27e8e9d9d5550f31ba |
| GNU coreutils 9.5 | cd328edeac92f6a665de9f323c93b712af1858bc2e0d88f3f7100469470a1b8a |
| zsh 5.9 | 9b8d1ecedd5b5e81fbf1918e876752a7dd948e05c1a0dba10ab863842d45acd5 |
| uutils coreutils 0.0.30 | 732c0ac646be7cc59a51cdfdb2d0ff1a4d2501c28f900a2d447c77729fdfca22 |

## musl signature: VERIFIED for 1.2.6
Done with an isolated `GNUPGHOME` in the scratch dir. Tarball and `.asc` re-downloaded from musl.libc.org and the key from `https://musl.libc.org/musl.pub`:
- `GOODSIG 56BCDB593020450F musl libc <musl@libc.org>`; `VALIDSIG 836489290BB6B70F99FFDA0556BCDB593020450F` (signature dated 2026-03-20).
- sha256 of the tarball equals W02's pin in `userspace/musl/musl-1.2.6.sums`.
- The key in W02's `musl-signing-key.asc` has the same fingerprint as the one fetched from musl.libc.org, and W02's `.asc` is byte-identical to the one I downloaded.
- Limits: I did not check the key against a web of trust; the fingerprint's authority is "served by musl.libc.org and also pinned by W02 from Alpine's matching sha512" (per W02's note, not rechecked by me). Both fetches come from the same site, so this proves integrity and the project's signature, not independent identity.
- Side effect to disclose: my first `gpg --show-keys` run, without an isolated home, created `~/.gnupg` (`common.conf`, `trustdb.gpg`, nothing else). My attempt to delete it was blocked by the permission classifier, so it is still there. It is harmless; JJ can remove it.

musl 1.2.6 vs 1.2.5 `COPYRIGHT`: the only differences are the smoothsort author's name (Valentin Ochs became Lynn Ochs). License terms unchanged. Everything in the musl section above applies to 1.2.6.

## bash 5.3: GPL-3.0-or-later
`COPYING` is GPL "Version 3, 29 June 2007". Headers I checked (`shell.c`, `lib/readline/readline.c`) say "either version 3 of the License, or (at your option) any later version". Bundled readline is also GPLv3+ in this version (header read).
**Assessment:** third-party GPL-3.0-or-later software ships under its upstream license (Q94); it does not conflict with a GPL-3.0-only kernel since they are separate programs. Does not allow calling the whole rootfs MIT-only if it is included: bash and anything combined with it is GPLv3+. Shipping the bash *binary* alongside MIT tools is aggregation and fine, but we must ship the license text and a source offer (GPLv3 section 6). It cannot be linked into LGPL/MIT libraries without the result becoming GPLv3. Static linking against musl is fine (musl is MIT). Keep it a replaceable, separate package.

## GNU coreutils 9.5: GPL-3.0-or-later
`COPYING` is GPLv3; `src/ls.c` says "version 3 ... or (at your option) any later version". 589 files in `lib/` mention LGPL (gnulib); not analysed individually.
**Assessment:** same as bash. Fine as an optional GPLv3 package; makes the default userland GPLv3 if it is the default. If the default userland is to stay MIT/0BSD (original tools are MIT under Q94), prefer toybox/sbase or uutils; shipping GNU coreutils is allowed as a third-party package.

## uutils coreutils 0.0.30: MIT
`LICENSE`: "Copyright (c) uutils developers", MIT text. `Cargo.toml`: `license = "MIT"`. `deny.toml` allows only MIT, Apache-2.0, ISC, BSD-2/3, BSL-1.0, CC0-1.0, Unicode-3.0, Zlib for dependencies, so by policy no GPL crates. README line 328 says "GNU Coreutils is licensed under the GPL 3.0 or later" (about the GNU project, the comparison target).
**Caveats:** I did not run `cargo deny` or audit `Cargo.lock`, so the dependency licenses are policy, not verified by me. Building it needs a Rust toolchain targeting our userspace plus a libc binding; porting effort and size are not assessed here. Apache-2.0 dependencies (permitted by `deny.toml`) are compatible with GPLv3 but not with GPLv2-only. It would also add notice requirements for every crate.

## zsh 5.9: permissive "MIT-like" with GPL parts
`LICENCE`: permission to use/copy/modify/distribute without fee if the copyright notice and the two disclaimer paragraphs appear in all copies (an MIT-style custom license). The file itself warns: "certain shell functions are licensed under versions of the GNU General Public Licence ... None of the core functions are affected by this, so those files may simply be omitted."
Evidence: `rg` finds GPL mentions in 7 files under `Functions/` and `Completion/` (for example `_zypper`, `_osc`, `_darcs`, `_luarocks`, `_composer`, `_qdbus`, `VCS_INFO_get_data_hg`) and none under `Src/`.
**Assessment:** the zsh binary is fine under Q94 (third-party under upstream license, notice kept). Ship it **without** those 7 functions, or accept that the distribution containing them must honor GPL for those files. Per-file check needed for the rest of `Functions/`.

## Limine protocol header (`third_party/limine-protocol`, kernel/include/ax/limine.h)
Read on branch agent/L06-W02 (commit 1a6a6d4, vendored by L06-W02):
- `third_party/limine-protocol/LICENSE`: "Copyright (C) 2022-2026 Mintsuki and contributors", "Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted." That is the 0BSD text.
- `kernel/include/ax/limine.h` line 1: `SPDX-License-Identifier: 0BSD`, same notice in the header.
- `README.md` records upstream `github.com/limine-bootloader/limine-protocol`, commit 877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157, vendored unmodified, fetched into a scratch dir on 2026-11-28.
**Assessment:** 0BSD is compatible with GPLv3 and needs no notice. I verified the in-repo license text and header; I did **not** diff the vendored header against upstream (clone not done), so "unmodified" is W02's claim.
**Not covered:** the Limine bootloader itself (the binary that loads the kernel). Its license is BSD-2-Clause by my memory, which I did not verify; if we ship Limine binaries in the ISO, audit its tarball separately.

## Review of W03's musl build (`userspace/musl/build.sh`, commit d98b3ec)
What is built: static `libc.a`, `crt1.o crti.o crtn.o Scrt1.o rcrt1.o` and headers (`--disable-shared --enable-static`), into `build/userspace/musl/sysroot`. No third-party code is fetched or added by the script itself; sources come from W02's pinned fetch. `userspace/musl/patches/` contains only `.gitkeep`, so there are no patches to audit yet.
Findings, from reading `src/` of musl 1.2.6 (files whose notices are not by Rich Felker):
1. **Third-party code that will be linked into `libc.a` on x86-64 and needs notices when a program uses it:**
   - `src/regex/{regcomp,regexec,tre-mem}.c`, `tre.h`: Ville Laurikari, TRE (BSD-style).
   - `src/math/*` and `src/complex/*`: Sun Microsystems, David Schultz, Bruce Evans/Kargl, Moshier, Arm (`pow.c`, `pow_data.*`). About 109 files carry their own notices (counts by directory: math 94, complex 15).
   - `src/crypt/crypt_des.c` (David Burren, BSD) and `crypt_blowfish.c` (public domain with fallback license) and `crypt_md5.c`.
   - `src/stdlib/qsort.c`-style smoothsort is "MIT-style" per `COPYRIGHT` (not rechecked in-file).
   - `src/setjmp/x86_64/*.s`, `src/thread/x86_64/*.s`: Nicholas J. Kain, MIT.
2. **Gap in musl's own `COPYRIGHT`:** `src/crypt/crypt_md5.c` carries a BSD notice "Copyright (c) 2003 Poul-Henning Kamp" (line 156, redistribution conditions) that `COPYRIGHT` does not list in its third-party section. It is only linked into programs that call `crypt()`. Our rootfs NOTICES should name it anyway.
3. **Files that are not shipped for x86-64** (aarch64/arm memcpy, x32 setjmp/thread) do not enter `libc.a`; they stay in the source tree only.
4. **`COPYRIGHT` is not installed by W03's build.** The sysroot lacks it, so the rootfs notice must be added by W06's builder, not assumed from `make install`. I did not run the build to confirm what `make install` copies; that is a reading of the script.
5. Public headers and crt files have an explicit attribution waiver in `COPYRIGHT` (so headers placed in the sysroot need no notice).
6. musl's configure and `tools/` have no GPL text (`rg` over `tools` found none). A grep for "gpl" in musl 1.2.6 hits only `include/elf.h`, the Alpha constant `STO_ALPHA_STD_GPLOAD`.

## Rootfs NOTICES list (proposal for W06)
For each shipped binary, a NOTICES entry with component, version, license, and the license text file:
- musl 1.2.6: `COPYRIGHT` verbatim, plus the in-file BSD notices of TRE, Sun math, Burren DES and Kamp MD5 if those objects are linked.
- dash (BSD-3 text from `COPYING`) or oksh or toybox (0BSD needs no notice but list it).
- sbase if used (MIT text). bash/coreutils if shipped: full GPLv3 text and source offer.
- Limine protocol header: 0BSD (kernel build input, not a runtime file).

---

# Update 3 (2026-11-28): dash 0.5.12 as fetched by W05

Evidence: `agent/L05-W05` `userspace/shell/SHA256SUMS` pins `6a474ac4...a28a  dash-0.5.12.tar.gz`, identical to the archive I audited (same sha256 as in the table above), so the audit below applies to W05's input.

Per-file scan of `src/` (66 files, my own count with `rg`/`fd` over the extracted tarball):
- 58 files carry the 3-clause BSD text ("Neither the name of the University ...").
- Remaining files: `src/system.c`, `src/system.h` ((c) 2004 Herbert Xu; header shows the same redistribution conditions, only the top of `system.c` read), `src/bltin/times.c` (only "Copyright (c) 1999 Herbert Xu", no license text in the file; falls under the `COPYING` BSD text by the project, but file-level terms are not stated), `src/miscbltin.h` (Zoulas/Xu copyright lines), `src/bltin/test.c` ("This program is in the Public Domain"), `src/Makefile.in` (FSF autotools boilerplate, build file), `src/Makefile.am` (no notice).
- Only one GPL file: `src/mksignames.c` (GPL version 2 or any later, from Bash). Confirmed by `rg 'GNU General Public' src`.

signames.c replacement (W05, `userspace/shell/signames.c`, `build.sh` lines 41-43):
- `build.sh` copies the hand-written `signames.c` into the source tree and deletes the `signames.c: mksignames` rule and its recipe line from `src/Makefile.in`. I applied that same `sed` to the tarball's `Makefile.in`: the only change is the two deleted lines (`diff` shows just those). After it, `mksignames` is named only in `HELPERS` and the generic `$(HELPERS): %: %.c` rule, so nothing that `dash` needs triggers building it. **I did not run the build**; there is no built dash in W05's tree yet, so I cannot confirm no GPL object ended up in the binary. Check later with `nm`/`strings` on the built binary and the build log (no `mksignames` compile line).
- The replacement file is original (header says so) and uses `<signal.h>` macros. It is 109 lines; I did not review functional equivalence with the generated table.
- Risk 2 above (GPL helper output linked into dash) is therefore **resolved on paper** by W05's change, pending the binary check.

Still BSD obligations: ship the `COPYING` BSD text (University of California, Zoulas, Herbert Xu) in the rootfs NOTICES.

---

# Update 4 (2026-11-28): hand review of W06's `musl-third-party.txt`

Reviewed: `agent/L05-W06:userspace/rootfs/notices/musl-third-party.txt` (43 blocks, 116 files) and `gen-notices.py` (`MUSL_DIRS` = src/math, src/complex, src/regex, src/crypt) against musl 1.2.6 (sha256 d585fd3b...; same tarball). Not legal advice; this checks completeness and accuracy of the copy, not legal sufficiency.

Method (scripts kept in my scratch dir, not committed):
1. For every block, check the text occurs verbatim in every file listed under it.
2. Scan all of `src/ crt/ include/ arch/ ldso/ tools/ compat/` for notice words (copyright, permission to use, redistribution, public domain, licensed under, all rights reserved) in files without "Rich Felker", and compare with the files W06 lists.
3. Build musl 1.2.6 with gcc (`--target=x86_64 --disable-shared --enable-static`, out of tree) and compare the 1346 `.lo` members of `libc.a` with the listed files. Note: W03's build uses clang; the member list should not differ by compiler, but I did not run W03's script.

Results:
- **Accuracy: all 43 blocks are verbatim in all 116 listed files** (0 mismatches).
- **Coverage: 128 non-Felker candidate files found; 114 are listed; 14 are not.** Of those 14:
  - 7 are linked into `libc.a` on x86-64 and not listed: `src/setjmp/x86_64/{setjmp,longjmp}.s`, `src/thread/x86_64/{__set_thread_area,__unmapself}.s` (each: "Copyright 2011-2012 Nicholas J. Kain, licensed under standard MIT license"; one-line asm comment, so the generator's `/* */` block scan and directory list skip it), plus `src/crypt/crypt_sha256.c`, `crypt_sha512.c`, `src/misc/fmtmsg.c` (say "public domain"; no license text; no notice needed).
  - 7 are not built for x86-64 (x32 setjmp/thread, aarch64/arm memcpy/memset): correctly absent.
  - **Action: add a short block for the Kain MIT line** (the four x86_64 asm files). Legal need is mostly met by the MIT text in `musl-COPYRIGHT` (which states "The x86_64 port was written by Nicholas J. Kain and is licensed under the standard MIT terms"), so this is completeness, not a gap in terms. Public-domain files: optional mention.
- **Over-inclusion (conservative, harmless):** 12 listed generic math files are replaced on x86-64 by arch files, so they are not compiled: `src/math/{acosl,asinl,atan2l,atanl,exp2l,expl,expm1l,log10l,log1pl,log2l,logl}.c` (-> `x86_64/*.s`) and `fmaf.c` (-> `x86_64/fmaf.c`). Only one block is *solely* for such a file: the Schultz 2005-2008 block under `exp2l.c`; it can be dropped for x86-64 but is correct to keep if more arches are added. The x86_64 replacement files carry no notice of their own (no copyright/licence word found).
- `src/regex/tre.h` is a header (not an object) that regcomp/regexec include; keeping it is correct. Likewise the `*_data.h` / `*_data.c` entries.
- Granularity: static linking pulls in only the objects a program uses, so listing every file of libc.a is the conservative choice. `crypt_md5.c` (Kamp), TRE, Burren DES and Sun/FreeBSD/Moshier/Arm math are all present. Nothing missing from my earlier list (TRE, Sun/FreeBSD/Moshier/Arm math, Burren DES, Kamp MD5); Kain setjmp is the only item not yet in the file.
- Not reviewed: functional claim that `crypt_blowfish.c`'s "public domain / fallback license" block is the entire notice (it is listed and verbatim); contents of `musl-COPYRIGHT` copy vs upstream (not diffed here).

Generator changes recommended (for W06, L05 decides): (a) scan one-line `//`/`#`/`/* */` comment notices in all `src/**` including `src/setjmp/x86_64` and `src/thread/x86_64`, or add a manual block for the Kain line; (b) optionally restrict to files that exist as `.lo` members of the actual `libc.a`, or at least mark arch-overridden files; (c) keep the keyword heuristic but have `verify.sh` fail if a non-Felker notice-word file under the linked set is unlisted (the scan above is a model for that check).

## Update 5 (2026-11-28): re-check of W06's regenerated list (45 blocks)

Re-ran my verbatim and coverage scripts on `agent/L05-W06:userspace/rootfs/notices/musl-third-party.txt` (45 blocks).
- All 45 blocks are verbatim in every file listed (0 mismatches; my parser counts 121 listed files, W06 says 123; I did not chase the 2-file difference).
- The four Kain x86_64 asm files are now covered.
- `src/stdlib/qsort.c` (Lynn Ochs, MIT text) is new in the list. **Correction to Update 4:** my scan excluded any file containing the string "Rich Felker", and qsort.c mentions him ("Minor changes by Rich Felker for integration in musl"), so my scan missed it and my claim that the 14 unlisted files were the only gap was too strong. W06's whole-tree generator caught it. My exclusion was a blind spot; do not rely on it.
- Still unlisted among my candidates: `crypt_sha256.c`, `crypt_sha512.c`, `misc/fmtmsg.c` (public domain, no notice needed) and non-x86_64 files (x32, aarch64, arm), correct to omit.
- Not re-reviewed by hand: the other new files beyond qsort.c and Kain, and whether the generator's skipping of non-x86_64 arch dirs also skips x86_64-relevant shared headers (I saw none missing in the scan above).

---

# Update 6 (2026-11-28): reconciliation with Q94 and facts for docs/THIRD-PARTY.md

- Policy wording updated at the top and in the compatibility section; the earlier "provisional" wording is gone. License findings, evidence and recommendations are unchanged.
- Original code in userspace (init, tests, scripts, `signames.c`) is to be MIT with an SPDX line (Q94 and docs/LICENSING.md). That is the owners' job; this audit file does not claim any file's SPDX status.
- Third-party facts verified by me (for Archie's `docs/THIRD-PARTY.md`, which says musl sha256 is "to be recorded by L05" and dash is "pending"):

| Component | Version | License (as read) | sha256 of the archive I audited | Source |
|---|---|---|---|---|
| musl libc | 1.2.6 | MIT (`COPYRIGHT`) plus the per-file third-party notices in `userspace/rootfs/notices/musl-third-party.txt` | d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a (signature verified, Update 2) | https://musl.libc.org/releases/musl-1.2.6.tar.gz |
| dash | 0.5.12 | BSD-3-Clause (`COPYING`); `src/mksignames.c` is GPL-2.0-or-later and must stay out of the build | 6a474ac46e8b0b32916c4c60df694c82058d3297d8b385b74508030ca4a8f28a | http://gondor.apana.org.au/~herbert/dash/files/dash-0.5.12.tar.gz |
| toybox | 0.8.12 (0.8.11 identical `LICENSE`) | 0BSD (`LICENSE`); `kconfig/` GPLv2 build tool not shipped | ad88a921133ae2231d9f2df875ec0bd42af4429145caea7d7db9e02208a6fd2e | https://landley.net/toybox/downloads/toybox-0.8.12.tar.gz |
| Limine protocol header | upstream 877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157 | 0BSD | not hashed by me | github.com/limine-bootloader/limine-protocol (per L06-W02's README, not re-diffed) |

- **~/.gnupg state** (reported to L05 on request): `ls -la ~/.gnupg` shows only `common.conf` (12 bytes) and `trustdb.gpg` (1200 bytes), both created 10:12 by my unisolated `gpg --show-keys`. No private keys, keyring files or agent sockets are there. `trustdb.gpg` is an empty trust database and `common.conf` is gpg's auto-created config. I judge neither secret from their names, sizes and the fact that nothing was imported into that home; I did not read their contents.
