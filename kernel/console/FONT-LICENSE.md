# Font source and license

- Upstream source font (unmodified, as packaged; the name is used here only to identify the source):  Terminus Font 4.49.1, 8x16 normal weight (`ter-116n`), by Dimitar Toshkov Zhekov.
- Source: Arch Linux package `terminus-font` 4.49.1-8 on Mother, file `/usr/share/kbd/consolefonts/ter-116n.psf.gz`, sha256 `83e817338985f60be615761140d53f67b33d8b3334e60daa579502642b2b6f2f`. Upstream: https://terminus-font.sourceforge.net/
- License: SIL Open Font License 1.1 (full text in `kernel/console/OFL.txt`, copied from the package; it must stay next to `font8x16.c` in every copy).
- Copyright (C) 2020 Dimitar Toshkov Zhekov (upstream notice, verbatim in `OFL.txt`).

## What we did
`tools/genfont.py` converts the PSF1 file to `font8x16.c`, indexed by Latin-1 code point via the font's Unicode table. C0/C1 control positions are blank. Glyph shapes are unchanged.

## Compliance notes
- The OFL allows embedding in software and redistribution. The font may not be sold by itself.
- **Reserved Font Name: YES.** Line 1-2 of the upstream notice (`OFL.txt`, also in the package at `/usr/share/licenses/terminus-font/LICENSE`) read: `Copyright (C) 2020 Dimitar Toshkov Zhekov, with Reserved Font Name "Terminus Font".` OFL clause 3: "No Modified Version of the Font Software may use the Reserved Font Name(s) unless explicit written permission is granted by the corresponding Copyright Holder. This restriction only applies to the primary font name as presented to the users." The C table may count as a Modified Version, so outside this paragraph, `OFL.txt` and the upstream source line above, we do not use that name for our data (headers, docs/THIRD-PARTY.md and symbols say "ter-116n data" / `ax_font8x16_data`) and do not claim the data is that font. Attribution "derived from the ter-116n PSF font by Dimitar Toshkov Zhekov" is kept; OFL clause 4 only bars using author names to promote or endorse, and we do neither. Source files say "derived from the ter-116n PSF font by Dimitar Toshkov Zhekov" and keep his copyright line. Symbol: `ax_font8x16_data`.
- Per JJ's licensing decision (docs/LICENSING.md, 2026-11-28), third-party files keep their upstream license: `font8x16.c` carries `SPDX-License-Identifier: OFL-1.1` on its first line and stays OFL-1.1 inside the GPL-3.0-only tree. The kernel license note should say "except font8x16.c (OFL-1.1)".
- Original files in this unit: `font.c`, `include/ax/font.h` are GPL-3.0-only; `tools/genfont.py` and `tests/test_font.c` are MIT.
- Basis: JJ decision in docs/LICENSING.md (third-party code keeps its upstream license, notices preserved). This is a project policy decision, not a legal review.
