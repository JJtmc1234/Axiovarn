/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <limits.h>
int main(void) {
	axv_begin("errno");
	errno = 0;
	int fd = open("/axv-nonexistent-path/x", O_RDONLY);
	AXV_CHECK("open_enoent", fd == -1 && errno == ENOENT);
	errno = 0;
	char c;
	AXV_CHECK("read_ebadf", read(-1, &c, 1) == -1 && errno == EBADF);
	errno = 0;
	AXV_CHECK("close_ebadf", close(-1) == -1 && errno == EBADF);
	/* ENOMEM after a failed huge malloc. Pointer kept volatile (else GCC folds it).
	 * Found by W11: glibc static returns NULL but leaves errno 0, so SKIP there
	 * (not a pass). musl is the target: must be rechecked for real. */
	{ volatile size_t v = (size_t)1 << 46; void *volatile hp; errno = 0; hp = malloc(v); int he = errno;
	  AXV_CHECK("malloc_huge_null", hp == NULL);
#ifdef __GLIBC__
	  (void)he; AXV_SKIP("malloc_huge_ENOMEM");
#else
	  AXV_CHECK("malloc_huge_ENOMEM", he == ENOMEM);
#endif
	}
	errno = 0;
	AXV_CHECK("strtol_erange", (strtol("99999999999999999999999", NULL, 10) == LONG_MAX) && errno == ERANGE);
	errno = 0;
	AXV_CHECK("write_ebadf", write(-1, "x", 1) == -1 && errno == EBADF);
	AXV_CHECK("strerror_enoent", strerror(ENOENT) && strlen(strerror(ENOENT)) > 0);
	errno = 0; (void)write(1, "", 0);
	AXV_CHECK("errno_unchanged_on_success", errno == 0);
	return axv_end();
}
