# Questions for the CEO

## Outstanding
- Q65 (not blocking) System level AI integration architecture. Atlas to propose, JJ to approve.
- Q79 (not blocking) Independent package repository authority.
- Q91 (not blocking) Live updates, service restarts and reboot strategy.

- Q93 (not blocking yet, grows as musl and the shell land) Builds of downloaded source. The permission classifier denied configure and make on pinned tarballs for L05 workers: dash (W05), musl and toybox (W06), toybox (W07). W03 managed to build musl 1.2.5 on the host. The workers correctly did not work around it. Options: A. Allow builds of pinned tarballs in unprivileged scratch directories, no sudo, with the sha256 checked first. B. Wait and have JJ run `sh userspace/shell/build.sh` himself. C. Use other sources. Recommendation: A for musl and dash now, since musl already builds and the sha256 is pinned, and B for toybox until musl is the libc.
- Q94 (not blocking) Licensing questions from L05-W04's audit. (1) The kernel is GPLv3 with no syscall exception, which matters for closed source applications. A Linux style syscall exception would allow them. (2) LGPLv3 libraries with static linking need a relink provision. (3) dash's GPL mksignames output is avoided with an original signames.c. (4) L01's audit: the public repo has no root LICENSE file and no SPDX headers, so by default all rights are reserved even though the repo is public. DECISIONS.md only says provisional. (5) All commits use the Gmail address as author. It is already public on JJ's GitHub profile, and only a history rewrite would change it. Recommendation: add a root LICENSE now, GPL-3.0-only for the kernel as provisionally decided, add SPDX headers, and use a noreply address for future commits. Also add a syscall exception to the kernel license so closed source applications can run, but this is a decision for JJ with Atlas, and Atlas should advise.

## Answered
- Q92 Foot or Alacritty for agent terminals? JJ answered Foot (2026-11-28). A formal benchmark has not been run. Measured so far: with progress-bar off, 128 Claude sessions on one Foot server used 376 percent CPU in total and 43.5 GB RAM, the Foot server itself 0.4 percent CPU and 269 MB.
