# DRAFT, NOT SENT: musl COPYRIGHT does not list crypt_md5.c's third-party notice

Status: draft text only (written by L05-W04, 2026-11-28). Nothing has been sent anywhere. L05 relays
to Archie, who decides with JJ whether and how to report. Suggested channel: musl mailing list
(musl@lists.openwall.com), plain text. Check the list's current posting rules first; I did not.

---

Subject: COPYRIGHT: third-party list omits the BSD notice in src/crypt/crypt_md5.c

Hello,

While auditing musl 1.2.6 for redistribution notices I noticed an inconsistency in the COPYRIGHT file.
This is documentation only. I do not think the license terms themselves are in doubt.

What I observed (musl-1.2.5 and musl-1.2.6 tarballs, identical in both):

- `src/crypt/crypt_md5.c` contains a BSD-style notice at line 156,
  "Copyright (c) 2003 Poul-Henning Kamp", with the two redistribution conditions (source keeps the
  notice, binaries reproduce it in the documentation or other materials) and the usual disclaimer.
  The file header (lines 2-7) says the design is from Poul-Henning Kamp and the implementation is
  "based on the code in freebsd"; line 12 says the md5 itself is public domain, based on RFC 1321 and libtomcrypt.
- COPYRIGHT lists third-party parts under "Portions of this software are derived from third-party works
  licensed under terms compatible with the above MIT license". It names TRE, the Sun/FreeBSD/etc. math code,
  the ARM memcpy, crypt_des.c (David Burren, "a BSD license"), crypt_blowfish.c, and the smoothsort in qsort.c.
  It does not mention src/crypt/crypt_md5.c or Kamp.
- A search of COPYRIGHT and WHATSNEW for "Poul", "Kamp" and "crypt_md5" finds nothing in COPYRIGHT
  (WHATSNEW only says "md5 crypt hash function").

Why it matters: people who build a binary distribution from musl typically assemble their notices
from COPYRIGHT. The condition in crypt_md5.c's notice (reproduce the notice in binary distributions) applies
to programs that link crypt_md5.o, i.e. anything calling crypt() with an `$1$` hash. As written, COPYRIGHT
does not tell them.

Suggestion: add one line to the third-party list in COPYRIGHT next to the crypt_des.c entry, for example:
"The md5 crypt implementation (src/crypt/crypt_md5.c) is based on code from FreeBSD,
Copyright (c) 2003 Poul-Henning Kamp, and is licensed under a 2-clause BSD license (text in the source file)."

Not checked: I compared only the 1.2.5 and 1.2.6 release tarballs, not git master, so it may already be
fixed there. I am not a lawyer and did not check whether Kamp's notice covers only the md5-crypt design code
or the whole file. I did not check the other crypt_*.c files beyond grepping for their notices.

Evidence commands (from an extracted tarball):
    sed -n 150,178p src/crypt/crypt_md5.c
    rg -n -i 'poul|kamp|crypt_md5' COPYRIGHT       # no output
    sha256sum musl-1.2.6.tar.gz                   # d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a

Thanks for musl.
