# Questions for the CEO

## Outstanding
None at the moment.

## Answered
- Q65 AI integration. Answered 2026-11-28: option C with complete toggleability. AI is a fundamental subsystem but fully disableable. Modes: disabled, assistant, integrated, autonomous. Disabling AI must not impair ordinary OS functionality. Inference need not run in kernel space.
- Q79 Independent software repositories. Answered: option B. Official Multiverse Enterprises repositories (core, extra, testing, Arch inspired) plus independent third-party repositories, with configurable trust and signature verification. The package manager is named `ax` (replaces `ppm`).
- Q91 System updates. Answered: C initially, D eventually. Update components and restart affected services. Move toward live kernel patching. Never force updates or reboots. Preserve configuration, version pins and recovery snapshots.
- Q93 Builds of downloaded source. Answered: option A. Verified, pinned tarballs in isolated unprivileged scratch directories, sha256 against trusted references, no sudo, keep build logs, never circumvent the permission classifier, report denials.
- Q94 Licensing. Answered: option B, mixed policy. Kernel GPL-3.0-only with an explicit syscall exception (draft for review, not yet adopted), system libraries LGPL-3.0-only, development tools MIT, third-party under upstream licenses. Root LICENSE, LICENSES/, SPDX identifiers, noreply author address for future commits, no history rewrite without CEO authorization.
- Q92 Foot or Alacritty for agent terminals? JJ answered Foot (2026-11-28). A formal benchmark has not been run. Measured so far: with progress-bar off, 128 Claude sessions on one Foot server used 376 percent CPU in total and 43.5 GB RAM, the Foot server itself 0.4 percent CPU and 269 MB.
