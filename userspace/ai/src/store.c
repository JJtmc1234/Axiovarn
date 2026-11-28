/* SPDX-License-Identifier: MIT */
/* store.c: AI model store layout (T040 phase 0). Owner: L13-W04. Layout from userspace/ai/SPEC.md. */
#define _POSIX_C_SOURCE 200809L
#include "aistore.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* mode 0 means "must exist as a directory, mode not checked or set" (an intermediate such as etc,
 * which may already exist on a real root with its own mode). Parents come before children. */
struct entry {
	const char *path;
	unsigned mode;
};

static const struct entry layout[] = {
	{"etc", 0},
	{"etc/ai", 0755},
	{"etc/ai/policy.d", 0755},
	{"etc/ai/grants", 0755},
	{"ai", 0755},
	{"ai/status", 0755},
	{"ai/control", 0755},
	{"ai/runtime", 0755},
	{"ai/tasks", 0755},
	{"ai/backends", 0755},
	{"ai/cache", 0755},
	{"ai/log", 0755},
	{"ai/models", 0755},
	{"ai/models/active", 0755},
	{"ai/models/local", 0755},
	{"ai/state", 0755},
	{"ai/state/memory", 0750},
	{"ai/state/audit", 0750},
};

#define NENTRIES (sizeof(layout) / sizeof(layout[0]))

static int fail(const char *root, const char *path, const char *what)
{
	fprintf(stderr, "aistore: %s/%s: %s\n", root, path, what);
	return 1;
}

/* Open the parent directory of e->path, walking components with O_NOFOLLOW so nothing outside the
 * root is ever reached through a symlink. Returns fd >= 0, or -1 with *why set. */
static int open_parent(int rootfd, const char *path, const char **why)
{
	char buf[128];
	char *slash;
	char *p;
	int fd = dup(rootfd);

	if (fd < 0) {
		*why = "dup failed";
		return -1;
	}
	if (strlen(path) >= sizeof(buf)) {
		close(fd);
		*why = "path too long";
		return -1;
	}
	strcpy(buf, path);
	slash = strrchr(buf, '/');
	if (!slash)
		return fd;
	*slash = '\0';
	for (p = buf; p;) {
		char *next = strchr(p, '/');
		int nfd;

		if (next)
			*next++ = '\0';
		nfd = openat(fd, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		close(fd);
		if (nfd < 0) {
			*why = (errno == ENOENT) ? "missing" : (errno == ELOOP) ? "is a symlink" :
			       (errno == ENOTDIR) ? "not a directory" : "cannot open";
			return -1;
		}
		fd = nfd;
		p = next;
	}
	return fd;
}

static const char *leaf(const char *path)
{
	const char *s = strrchr(path, '/');

	return s ? s + 1 : path;
}

/* Verify one entry; create it first if create is set. Returns 0 or prints a message and returns 1. */
static int do_entry(const char *root, int rootfd, const struct entry *e, int create)
{
	const char *why = "";
	struct stat st;
	int pfd = open_parent(rootfd, e->path, &why);
	const char *name = leaf(e->path);

	if (pfd < 0) {
		/* a missing parent means the parent entry was already reported; keep a message anyway */
		return fail(root, e->path, why);
	}
	if (create && mkdirat(pfd, name, e->mode ? e->mode : 0755) == 0) {
		if (fchmodat(pfd, name, e->mode ? e->mode : 0755, 0) != 0) {
			close(pfd);
			return fail(root, e->path, "cannot set mode");
		}
	} else if (create && errno != EEXIST) {
		close(pfd);
		return fail(root, e->path, "cannot create");
	}
	if (fstatat(pfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		close(pfd);
		return fail(root, e->path, errno == ENOENT ? "missing" : "cannot stat");
	}
	close(pfd);
	if (S_ISLNK(st.st_mode))
		return fail(root, e->path, "is a symlink");
	if (!S_ISDIR(st.st_mode))
		return fail(root, e->path, "not a directory");
	if (e->mode && (st.st_mode & 07777) != e->mode) {
		char msg[64];

		snprintf(msg, sizeof(msg), "wrong mode %04o, expected %04o", st.st_mode & 07777, e->mode);
		return fail(root, e->path, msg);
	}
	return 0;
}

static int open_root(const char *root)
{
	struct stat st;
	int fd;

	if (!root || root[0] == '\0') {
		fprintf(stderr, "aistore: empty root path refused\n");
		return -1;
	}
	fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
		fprintf(stderr, "aistore: root %s is not an existing directory\n", root);
		if (fd >= 0)
			close(fd);
		return -1;
	}
	return fd;
}

static int run(const char *root, int create)
{
	int rootfd = open_root(root);
	size_t i;
	int rc = 0;

	if (rootfd < 0)
		return 1;
	for (i = 0; i < NENTRIES; i++) {
		rc = do_entry(root, rootfd, &layout[i], create);
		if (rc)
			break;
	}
	close(rootfd);
	return rc;
}

int ai_store_init(const char *root)
{
	return run(root, 1);
}

int ai_store_check(const char *root)
{
	return run(root, 0);
}
