# SPDX-License-Identifier: MIT
# make/release.mk: `make release` and `make release-check` (T036). Owner: L02-W06. Included from make/targets.mk.
# Delegates to scripts/release.sh and scripts/release-check.sh (written by others). Uses the helper macros
# ax_sq, ax_abs, ax_delegate, ax_check_script defined in make/targets.mk.
#
# make release
#   1. refuses a dirty tree unless ALLOW_DIRTY=1 (agents/, build/, BUILD, .config are ignored, like version.sh)
#   2. needs tests/boot/axv-test: a smoke-only run is NOT a release test
#   3. refuses early when $(RELEASE_DIR)/<version> already exists (an existing release is never overwritten);
#      RELEASE_DIR (default releases/) lies outside BUILD, so make clean keeps it (see ax_check_release_dir)
#   3b. the build config is NOT the user's .config: it is written from configs/$(RELEASE_DEFCONFIG)_defconfig (default
#      configs/release_defconfig: DEBUG off, so CONFIG_PANIC_HARDENED defaults to y) into $(REL_WORK)/config. The
#      release is refused unless the generated config.mk has CONFIG_DEBUG not y and CONFIG_PANIC_HARDENED=y.
#      Both sub-makes (release ISO, boot-test ISO) and release-check (DEFCONFIG=) use this same profile.
#   4. builds the NORMAL ISO (no TEST_CFLAGS) in a FRESH $(BUILD)/release-work.<random> by sub-make (nothing reused,
#      nothing deleted; `make clean` removes old ones with BUILD)
#   5. builds the boot-test ISO (as make test does) and runs axv-test --json into $(REL_WORK)/axv-test.json
#   6. ALWAYS calls scripts/release.sh with AXV_TEST_JSON and TEST_STATUS (the axv-test exit code), even when the
#      tests failed, so the refusal is visible; exit 0 = released (last stdout line = version), 1 = refused.
#      Failing tests mean NO release is published and latest-good stays.
#   7. only when release.sh exited 0 AND the tests passed AND the four files exist, moves the relative symlink
#      $(REL_OUT)/latest-good to the version release.sh printed (atomic rename)
#   The HEAD-is-pushed rule (HEAD must be an ancestor of refs/remotes/origin/main) is enforced by release.sh.
#   make only passes ALLOW_UNPUSHED through when the user set it; it never sets it, never runs git fetch/push.
# make release-check
#   scripts/release-check.sh WORKDIR builds twice in WORKDIR/A and WORKDIR/B with the same SOURCE_DATE_EPOCH and
#   compares sha256 of kernel and ISO (exit 0 identical, 1 different with a report). WORKDIR is a fresh private
#   mktemp dir under $(BUILD)/release-check, kept (make clean removes it). KERNEL, ISO and AXV_* are removed from its env.
# Environment for release.sh (all paths absolute): AXV_BUILD is $(REL_WORK) (holds axiovarn.iso, kernel.elf,
# config.mk), AXV_CONFIG, AXV_OUT, AXV_KERNEL, AXV_TEST_JSON, TEST_STATUS, SOURCE_DATE_EPOCH, and
# ALLOW_DIRTY / ALLOW_UNPUSHED only when the user set them.

RELEASE_SH     ?= scripts/release.sh
RELCHECK_SH    ?= scripts/release-check.sh
VERSION_SH     ?= scripts/version.sh
RELEASE_OWNER  ?= L02
# Releases live OUTSIDE BUILD so `make clean` never deletes the last known good ISO. Default releases/ in the
# source tree (git-ignored). make clean/distclean never touch it; remove it by hand.
RELEASE_DIR    ?= releases
REL_OUT        ?= $(RELEASE_DIR)
# Every `make release` builds in a FRESH work dir $(BUILD)/release-work.<random> (a clean build, nothing reused), chosen
# once at parse time. Nothing is ever deleted by make release (the hygiene rule allows rm -rf only of a path the same
# script just created with mktemp); old work dirs stay inside BUILD until `make clean` removes them.
ifneq ($(filter release,$(MAKECMDGOALS)),)
ifeq ($(origin REL_WORK),undefined)
REL_WORK := $(BUILD)/release-work.$(shell mktemp -u XXXXXX)
endif
endif
REL_WORK       ?= $(BUILD)/release-work
# Release build profile: configs/<name>_defconfig. Name only: letters, digits, _ + - (a trailing _defconfig is accepted).
# configs/release_defconfig, not mother_defconfig: mother (and vulcanus) are per-machine profiles and may gain
# host-specific settings; the release profile is independent of any machine and pins DEBUG off explicitly.
RELEASE_DEFCONFIG ?= release
REL_PROFILE    := $(patsubst %_defconfig,%,$(RELEASE_DEFCONFIG))
# Under make -n nothing is written, so the sub-makes (which run even under -n) must find an existing config: use the user's.
AX_DRYRUN      := $(findstring n,$(filter-out -%,$(firstword $(MAKEFLAGS))))
REL_CONFIG     ?= $(if $(AX_DRYRUN),$(CONFIG),$(REL_WORK)/config)
REL_CHECK_OUT  ?= $(BUILD)/release-check

# Build time for reproducible builds: the user's SOURCE_DATE_EPOCH, else `scripts/version.sh --epoch` (the HEAD
# commit time), else git log directly while version.sh lacks --epoch. Never wall clock. Exported to the ISO build and release.sh.
AX_SDE = $(or $(SOURCE_DATE_EPOCH),$(shell cd $(call ax_sq,$(CURDIR)) && $(call ax_sq,$(VERSION_SH)) --epoch 2>/dev/null),$(shell git -C $(call ax_sq,$(CURDIR)) log -1 --format=%ct 2>/dev/null))

ax_rel_ver = "$$(BUILD=$(call ax_abs,$(BUILD)) CONFIG=$(call ax_abs,$(CONFIG)) SOURCE_DATE_EPOCH=$(AX_SDE) $(call ax_sq,$(VERSION_SH)) --string 2>/dev/null)"

AX_ENV_release = ISO=$(call ax_abs,$(REL_WORK)/axiovarn.iso) KERNEL=$(call ax_abs,$(REL_WORK)/kernel.elf) \
                 BUILD=$(call ax_abs,$(REL_WORK)) AXV_ISO=$(call ax_abs,$(REL_WORK)/axiovarn.iso) \
                 AXV_BUILD=$(call ax_abs,$(REL_WORK)) AXV_CONFIG=$(call ax_abs,$(REL_CONFIG)) AXV_OUT=$(call ax_abs,$(REL_OUT)) \
                 AXV_KERNEL=$(call ax_abs,$(REL_WORK)/kernel.elf) SOURCE_DATE_EPOCH=$(call ax_sq,$(AX_SDE)) \
                 $(if $(ALLOW_DIRTY),ALLOW_DIRTY=$(call ax_sq,$(ALLOW_DIRTY))) \
                 $(if $(ALLOW_UNPUSHED),ALLOW_UNPUSHED=$(call ax_sq,$(ALLOW_UNPUSHED)))

# Fails (status 1) unless SOURCE_DATE_EPOCH resolved to digits (no git, no value given).
define ax_check_sde
	@case $(call ax_sq,$(AX_SDE)) in ""|*[!0-9]*) \
		printf 'make %s: cannot determine SOURCE_DATE_EPOCH (set it, or run inside a git checkout with a commit)\n' $(call ax_sq,$(1)) >&2; exit 1;; esac
endef

# RELEASE_DIR guard (same spirit as the clean guard): refuse '', ., .., /, $HOME, a path with quotes/spaces/odd
# characters, anything inside .git or .worktrees, and any dir that equals, contains or lies inside BUILD.
# An existing non-empty dir is used only if it carries the marker .axiovarn-releases (made by make release).
define ax_check_release_dir
	@d=$(call ax_sq,$(RELEASE_DIR)); b=$(call ax_abs,$(BUILD)); src=$$(realpath -- $(call ax_sq,$(CURDIR))); \
	refuse() { printf 'make release: refusing RELEASE_DIR=%s: %s\n' "'$$d'" "$$1" >&2; exit 1; }; \
	case "$$d" in ""|.|..|./|../|/) refuse "empty, ., .. or /";; esac; \
	case "$$d" in *[!A-Za-z0-9._/+-]*) refuse "only letters, digits and . _ / + - are allowed (no spaces or quotes)";; esac; \
	r=$$(realpath -m -- "$$d"); \
	if [ "$$r" = / ] || [ "$$r" = "$$HOME" ]; then refuse "it is / or the home directory"; fi; \
	case "$$r" in "$$src"/*) rel=$${r#"$$src"/};; *) rel=$$r;; esac; \
	case "/$$rel/" in */.git/*|*/.worktrees/*) refuse "it is or lies inside .git or .worktrees";; esac; \
	case "$$r/" in "$$b"/*) refuse "it equals or lies inside BUILD ($$b), and make clean would delete it";; esac; \
	case "$$b/" in "$$r"/*) refuse "it contains BUILD ($$b)";; esac; \
	if [ -L "$$d" ] || { [ -e "$$r" ] && [ ! -d "$$r" ]; }; then refuse "it is a symlink or not a directory"; fi; \
	if [ -d "$$r" ] && [ ! -f "$$r/.axiovarn-releases" ] && [ -n "$$(ls -A -- "$$r")" ]; then \
		refuse "it is not empty and has no .axiovarn-releases marker (not made by make release)"; fi
endef

# RELEASE_DEFCONFIG must name an existing configs/<name>_defconfig (checked before anything is built).
define ax_check_release_profile
	@p=$(call ax_sq,$(REL_PROFILE)); \
	case "$$p" in ""|-*|*[!A-Za-z0-9_+-]*) printf 'make %s: bad RELEASE_DEFCONFIG %s (letters, digits, _ + - only)\n' $(call ax_sq,$(1)) "'$$p'" >&2; exit 1;; esac; \
	if [ ! -f "configs/$$p""_defconfig" ]; then printf 'make %s: configs/%s_defconfig does not exist (RELEASE_DEFCONFIG=%s)\n' $(call ax_sq,$(1)) "$$p" "$$p" >&2; exit 1; fi
endef

.PHONY: release release-check

release:
	$(if $(strip $(CASE)),@printf 'make release: CASE is not supported for a release (a release runs every case); unset CASE\n' >&2; exit 1)
	$(call ax_check_release_dir)
	$(call ax_check_script,release,$(RELEASE_SH),$(RELEASE_OWNER))
	$(call ax_check_script,release,$(VERSION_SH),L02-W10)
	$(call ax_check_script,release,$(AXV_TEST),$(AXV_OWNER))
	$(call ax_check_sde,release)
	$(call ax_check_release_profile,release)
	@if [ $(call ax_sq,$(ALLOW_DIRTY)) != 1 ]; then \
		if ! st=$$(git -C $(call ax_sq,$(CURDIR)) status --porcelain --untracked-files=normal -- . ':!agents' ':!build' $(if $(filter-out /%,$(BUILD)),$(call ax_sq,:!$(BUILD))) $(if $(filter-out /%,$(RELEASE_DIR)),$(call ax_sq,:!$(RELEASE_DIR))) ':!.config' ':!.config.old' 2>&1); then \
			printf 'make release: cannot check the git tree (%s); refusing\n' "$$st" >&2; exit 1; fi; \
		if [ -n "$$st" ]; then \
			printf 'make release: refusing: the working tree is dirty (set ALLOW_DIRTY=1 to override):\n%s\n' "$$st" >&2; exit 1; fi; \
	fi
	@ver=$(ax_rel_ver); \
	if [ -z "$$ver" ]; then printf 'make release: %s --string printed no version\n' $(call ax_sq,$(VERSION_SH)) >&2; exit 1; fi; \
	case "$$ver" in *[!A-Za-z0-9._+-]*) printf 'make release: unusable version string %s\n' "'$$ver'" >&2; exit 1;; esac; \
	for v in "$$ver" $(if $(ALLOW_UNPUSHED),"$$ver-unpushed"); do \
		if [ -e $(call ax_abs,$(REL_OUT))/"$$v" ] || [ -L $(call ax_abs,$(REL_OUT))/"$$v" ]; then \
			printf 'make release: release %s already exists in %s and is never overwritten (bump the version or delete it yourself)\n' "$$v" $(call ax_abs,$(REL_OUT)) >&2; exit 1; fi; \
	done
	@mkdir -p $(call ax_abs,$(REL_OUT)) $(call ax_abs,$(REL_WORK)) && touch $(call ax_abs,$(BUILD))/.axiovarn-build $(call ax_abs,$(REL_OUT))/.axiovarn-releases
	$(call ax_say,REL,write the release config $(REL_CONFIG) from configs/$(REL_PROFILE)_defconfig)
	@$(MAKE) --no-print-directory CONFIG=$(call ax_abs,$(REL_CONFIG)) BUILD=$(call ax_abs,$(REL_WORK)) $(call ax_sq,$(REL_PROFILE)_defconfig) \
		&& $(MAKE) --no-print-directory CONFIG=$(call ax_abs,$(REL_CONFIG)) BUILD=$(call ax_abs,$(REL_WORK)) $(call ax_abs,$(REL_WORK))/config.mk $(call ax_abs,$(REL_WORK))/generated/ax/autoconf.h; rc=$$?; \
	if [ "$$rc" -ne 0 ]; then printf 'make release: cannot generate the release config from configs/%s_defconfig (exit %s); NO release was published\n' $(call ax_sq,$(REL_PROFILE)) "$$rc" >&2; exit 1; fi
	@mk=$(call ax_abs,$(REL_WORK))/config.mk; ac=$(call ax_abs,$(REL_WORK))/generated/ax/autoconf.h; \
	dbg=$$(sed -n 's/^CONFIG_DEBUG=//p' "$$mk"); ph=$$(sed -n 's/^CONFIG_PANIC_HARDENED=//p' "$$mk"); \
	if [ "$$dbg" = y ] || grep -q '^#define CONFIG_DEBUG ' "$$ac" || [ "$$ph" != y ] || ! grep -q '^#define CONFIG_PANIC_HARDENED 1' "$$ac"; then \
		printf 'make release: refusing: a release needs CONFIG_DEBUG off and CONFIG_PANIC_HARDENED=y; configs/%s_defconfig gives DEBUG=%s PANIC_HARDENED=%s (use a non-debug RELEASE_DEFCONFIG)\n' $(call ax_sq,$(REL_PROFILE)) "$${dbg:-unset}" "$${ph:-unset}" >&2; exit 1; fi; \
	printf 'make release: release profile %s: CONFIG_DEBUG=%s CONFIG_PANIC_HARDENED=%s\n' $(call ax_sq,$(REL_PROFILE)) "$${dbg:-n}" "$$ph"
	$(call ax_say,REL,build the normal ISO in $(REL_WORK))
	@BOOT_TIMEOUT="$${BOOT_TIMEOUT-}"; if [ -z "$$BOOT_TIMEOUT" ]; then unset BOOT_TIMEOUT; fi; \
	SOURCE_DATE_EPOCH=$(call ax_sq,$(AX_SDE)) $(MAKE) CONFIG=$(call ax_abs,$(REL_CONFIG)) BUILD=$(call ax_sq,$(REL_WORK)) KERNEL=$(call ax_sq,$(REL_WORK)/kernel.elf) \
		ISO=$(call ax_sq,$(REL_WORK)/axiovarn.iso) iso; rc=$$?; \
	if [ "$$rc" -ne 0 ]; then \
		printf 'make release: building the release ISO in %s failed (sub-make exited with status %s); NO release was published\n' $(call ax_sq,$(REL_WORK)) "$$rc" >&2; exit 1; fi
	$(call ax_say,REL,build the boot-test ISO)
	@BOOT_TIMEOUT="$${BOOT_TIMEOUT-0}" SOURCE_DATE_EPOCH=$(call ax_sq,$(AX_SDE)) $(MAKE) CONFIG=$(call ax_abs,$(REL_CONFIG)) BUILD=$(call ax_sq,$(TEST_BUILD)) KERNEL=$(call ax_sq,$(TEST_BUILD)/kernel.elf) \
		ISO=$(call ax_sq,$(TEST_BUILD)/axiovarn.iso) CFLAGS=$(call ax_sq,$(CFLAGS) $(TEST_CFLAGS)) iso; rc=$$?; \
	if [ "$$rc" -ne 0 ]; then \
		printf 'make release: building the boot-test ISO in %s failed (sub-make exited with status %s); NO release was published\n' $(call ax_sq,$(TEST_BUILD)) "$$rc" >&2; exit 1; fi
	$(call ax_say,REL,run the tests and write the release)
	@if [ -z "$${BOOT_TIMEOUT-x}" ]; then unset BOOT_TIMEOUT; fi; \
	json=$(call ax_abs,$(REL_WORK))/axv-test.json; out=$(call ax_abs,$(REL_WORK))/release.out; : > "$$out"; \
	$(AX_ENV_test) AXV_CONFIG=$(call ax_abs,$(REL_CONFIG)) $(call ax_sq,$(AXV_TEST)) --json > "$$json"; trc=$$?; \
	if [ "$$trc" -ne 0 ]; then printf 'make release: %s exited with status %s (tests failed)\n' $(call ax_sq,$(AXV_TEST)) "$$trc" >&2; fi; \
	$(AX_ENV_release) AXV_TEST_JSON="$$json" TEST_STATUS="$$trc" $(call ax_sq,$(RELEASE_SH)) > "$$out"; rrc=$$?; \
	cat "$$out"; \
	if [ "$$rrc" -ne 0 ]; then \
		printf 'make release: %s exited with status %s (1 = refused); NO release was published, latest-good unchanged\n' $(call ax_sq,$(RELEASE_SH)) "$$rrc" >&2; exit 1; fi; \
	if [ "$$trc" -ne 0 ]; then \
		printf 'make release: tests failed but %s exited 0; refusing to move latest-good\n' $(call ax_sq,$(RELEASE_SH)) >&2; exit 1; fi; \
	ver=$$(tail -n 1 "$$out"); \
	case "$$ver" in ""|*[!A-Za-z0-9._+-]*) printf 'make release: %s printed no usable version on its last line\n' $(call ax_sq,$(RELEASE_SH)) >&2; exit 1;; esac; \
	d=$(call ax_abs,$(REL_OUT))/"$$ver"; \
	for f in axiovarn-"$$ver".iso SHA256SUMS manifest.json RELEASE-NOTES.md; do \
		if [ ! -f "$$d/$$f" ]; then printf 'make release: %s succeeded but %s is missing; latest-good NOT moved\n' $(call ax_sq,$(RELEASE_SH)) "$$d/$$f" >&2; exit 1; fi; \
	done; \
	ln -s "$$ver" $(call ax_abs,$(REL_OUT))/.latest-good.new.$$$$ && mv -fT $(call ax_abs,$(REL_OUT))/.latest-good.new.$$$$ $(call ax_abs,$(REL_OUT))/latest-good && \
	printf 'make release: released %s in %s; latest-good -> %s\n' "$$ver" "$$d" "$$ver"

# scripts/release-check.sh takes ONE argument: an absolute, new or empty WORKDIR (it builds in WORKDIR/A and WORKDIR/B
# with its own config). make creates a private mktemp -d under $(REL_CHECK_OUT) and never deletes it (hygiene
# rule); `make clean` removes it with BUILD. KERNEL, ISO and the AXV_* variables are removed from
# its environment: exported, they would override the BUILD= of the two builds and both would write the same files.
# MAKEFLAGS is removed too, so command-line variables of this make do not leak into the two builds.
release-check:
	$(call ax_check_script,release-check,$(RELCHECK_SH),$(RELEASE_OWNER))
	$(call ax_check_sde,release-check)
	$(call ax_check_release_profile,release-check)
	@mkdir -p $(call ax_abs,$(REL_CHECK_OUT)) && touch $(call ax_abs,$(BUILD))/.axiovarn-build
	@wd=$$(mktemp -d -p $(call ax_abs,$(REL_CHECK_OUT)) run.XXXXXX) || { printf 'make release-check: cannot create a work dir in %s\n' $(call ax_sq,$(REL_CHECK_OUT)) >&2; exit 1; }; \
	if [ -z "$${BOOT_TIMEOUT-x}" ]; then unset BOOT_TIMEOUT; fi; \
	env -u KERNEL -u ISO -u BUILD -u AXV_ISO -u AXV_BUILD -u AXV_CONFIG -u MAKEFLAGS -u MFLAGS \
		DEFCONFIG=$(call ax_sq,$(REL_PROFILE)_defconfig) SOURCE_DATE_EPOCH=$(call ax_sq,$(AX_SDE)) $(call ax_sq,$(RELCHECK_SH)) "$$wd"; rc=$$?; \
	if [ "$$rc" -ne 0 ]; then printf 'make release-check: %s exited with status %s (1 = the builds differ); work dir kept: %s\n' $(call ax_sq,$(RELCHECK_SH)) "$$rc" "$$wd" >&2; fi; \
	exit "$$rc"
