# Questions for the CEO

## Outstanding
- Q65 (not blocking) System level AI integration architecture. Atlas to propose, JJ to approve.
- Q79 (not blocking) Independent package repository authority.
- Q91 (not blocking) Live updates, service restarts and reboot strategy.

- Q93 (not blocking yet) toybox build. L05-W07 recommends toybox (0BSD) as the first userland tools because busybox is GPL-2.0-only. Building a downloaded toybox tarball was blocked by the permission classifier, and W07 correctly did not work around it. Options: A. Allow a build of the pinned toybox tarball inside an unprivileged scratch directory, no sudo, after the sha256 is checked against the upstream release. B. Wait until musl exists so the first build is meaningful (L05 already told W07 to wait). C. Use another source for the tools. Recommendation: B, then A when musl is ready. This was surfaced by L05.

## Answered
- Q92 Foot or Alacritty for agent terminals? JJ answered Foot (2026-11-28). A formal benchmark has not been run. Measured so far: with progress-bar off, 128 Claude sessions on one Foot server used 376 percent CPU in total and 43.5 GB RAM, the Foot server itself 0.4 percent CPU and 269 MB.
