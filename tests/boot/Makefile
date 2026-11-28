# SPDX-License-Identifier: MIT
# tests/boot/Makefile - owned by L08-W15 (reviewer/integrator).
# Targets: check (lint + unit tests), selftest (harness on fixtures), test (both).
# Missing tools or missing sibling files are errors, never silent passes.
# Override tool paths, e.g. make SHELLCHECK=/path/to/shellcheck PYFLAKES="/path/to/pyflakes".

SHELLCHECK ?= shellcheck
PYFLAKES   ?= pyflakes
PYTHON     ?= python3
SELFTEST   ?= ./selftest.sh

SH_FILES := $(wildcard *.sh) $(wildcard fixtures/*.sh) $(wildcard cases/*.sh) axv-test
PY_FILES := $(wildcard *.py) $(wildcard fixtures/*.py) $(wildcard tests/*.py)

.PHONY: test check lint lint-sh lint-py lint-runners lint-repo unit selftest flake-matrix
test: check selftest

check: lint unit

lint: lint-sh lint-py lint-runners

lint-sh:
	@command -v $(firstword $(SHELLCHECK)) >/dev/null || { echo "lint-sh: shellcheck not found (set SHELLCHECK=)" >&2; exit 2; }
	@set -e; files=""; for f in $(SH_FILES); do [ -f "$$f" ] && head -c 64 "$$f" | grep -q -e '^#!.*\(ba\|da\|\)sh' && files="$$files $$f"; done; \
	if [ -z "$$files" ]; then echo "lint-sh: no shell scripts found"; else echo "shellcheck:$$files"; $(SHELLCHECK) $$files; fi

lint-py:
	@$(PYFLAKES) --version >/dev/null 2>&1 || { echo "lint-py: pyflakes not available (set PYFLAKES=)" >&2; exit 2; }
	@if [ -z "$(strip $(PY_FILES))" ]; then echo "lint-py: no python files found"; else echo "pyflakes: $(PY_FILES)"; $(PYFLAKES) $(PY_FILES); fi

# QEMU runners must fail closed and tests must not leave core dumps (lint_runners.py, lint_dumpable.py).
# `check` lints only this tree (tests/boot). `make lint-repo` runs both over the whole repo, report-only (always exit 0).
LINT_RUNNERS_PATHS ?= .
LINT_DUMPABLE_PATHS ?= .
lint-runners:
	@$(PYTHON) lint_runners.py $(LINT_RUNNERS_PATHS)
	@$(PYTHON) lint_dumpable.py $(LINT_DUMPABLE_PATHS)

lint-repo:
	@-$(PYTHON) lint_runners.py ../../tests ../../scripts ../../tools ../../make ../../Makefile
	@-$(PYTHON) lint_dumpable.py ../../tests ../../scripts ../../tools
	@echo "lint-repo: report only, exit 0"

unit:
	@if [ -z "$(strip $(wildcard test_*.py tests/test_*.py))" ]; then echo "unit: no test_*.py found"; \
	else $(PYTHON) -m unittest discover -v -s . -p 'test_*.py' && { [ ! -d tests ] || $(PYTHON) -m unittest discover -v -s tests -t . -p 'test_*.py'; }; fi

selftest:
	@[ -x "$(SELFTEST)" ] || { echo "selftest: $(SELFTEST) missing or not executable (W07 owns it)" >&2; exit 2; }
	$(SELFTEST)

# Boot flake matrix (T037, L08-W07). NOT part of `make test`: slow, needs AXV_ISO (the boot-test ISO).
# Usage: AXV_ISO=... make -C tests/boot flake-matrix FLAKE_ARGS="--firmware uefi --accel kvm --repeats 3"
#        make -C tests/boot flake-matrix FLAKE_ARGS=--dry-run
FLAKE_ARGS ?=
flake-matrix:
	$(PYTHON) ./flake_matrix.py $(FLAKE_ARGS)
