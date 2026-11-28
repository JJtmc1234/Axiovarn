# SPDX-License-Identifier: MIT
# Include from the top Makefile (L02-W01): `include tests/make/check-make.mk`
# Runs the build-system shell tests in tests/make against stub delegates. Exit code = test result.
.PHONY: check-make
check-make:
	@bash tests/make/run.sh
