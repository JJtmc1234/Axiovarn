# SPDX-License-Identifier: MIT
# Host test: ABI header vs Linux headers, plus a compile check of the header.
.PHONY: abi-check
abi-check:
	python3 userspace/tests/abi-check/abi-check.py
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel/include -fsyntax-only userspace/tests/abi-check/compile-check.c

.PHONY: abi-layout-check
abi-layout-check:
	sh userspace/tests/abi-check/layout-check.sh
	sh userspace/tests/abi-check/layout-check.sh --negative

.PHONY: abi-include-compat
abi-include-compat:
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel/include -fsyntax-only userspace/tests/abi-check/include-compat-check.c
	$(CC) -std=c11 -Wall -Wextra -Werror -DORDER_OTHER_FIRST -Ikernel/include -fsyntax-only userspace/tests/abi-check/include-compat-check.c

.PHONY: abi-all
abi-all: abi-check abi-layout-check abi-include-compat
	sh userspace/tests/abi-check/libc-check.sh
	sh userspace/tests/abi-check/freestanding-check.sh

.PHONY: abi-errno-internal
abi-errno-internal:
	$(CC) -std=c11 -ffreestanding -Wall -Wextra -Werror -pedantic -Ikernel/include -fsyntax-only userspace/tests/abi-check/errno-internal-check.c
