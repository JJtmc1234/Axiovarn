/* SPDX-License-Identifier: MIT */
/* aictl: control tool for the Axiovarn AI subsystem (T040 phase 0, owner L13-W03).
 * Userspace only. No network, no inference. See userspace/ai/SPEC.md. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "aicfg.h"
#include "aistore.h"

enum { EX_OK = 0, EX_USAGE = 1, EX_REFUSED = 2, EX_STORE = 3 };

struct opts {
	char root[PATH_MAX];   /* normalized, "/" or no trailing slash */
	const char *user_cfg;  /* --user-config file or NULL */
	const char *cmdline;   /* --cmdline-file file or NULL */
	int yes;
};

static void usage(FILE *f)
{
	fputs("usage: aictl [--root DIR] [--user-config F] [--cmdline-file F] [--yes] COMMAND\n"
	      "commands:\n"
	      "  status                 print ceiling, effective mode and service state\n"
	      "  mode                   print the effective mode\n"
	      "  set-ceiling MODE       set the ceiling (disabled|assistant|integrated)\n"
	      "  stop                   set the ceiling to disabled and send SIGTERM to axai\n"
	      "  init-store             create the AI directory layout\n"
	      "  check-store            verify the AI directory layout\n"
	      "exit codes: 0 ok, 1 usage, 2 bad config or refused action, 3 store check failed\n", f);
}

static int path_join(char *out, size_t n, const char *root, const char *rel)
{
	int r = snprintf(out, n, "%s%s%s", root, strcmp(root, "/") == 0 ? "" : "/", rel);
	return (r < 0 || (size_t)r >= n) ? -1 : 0;
}

static int normalize_root(char *out, size_t n, const char *in)
{
	size_t len = strlen(in);
	if (len == 0 || len >= n)
		return -1;
	memcpy(out, in, len + 1);
	while (len > 1 && out[len - 1] == '/')
		out[--len] = '\0';
	/* "//" or "///" collapse to "/" */
	if (out[0] == '/' && len > 1) {
		size_t i = 0;
		while (out[i] == '/')
			i++;
		if (out[i] == '\0') {
			out[0] = '/';
			out[1] = '\0';
		}
	}
	return 0;
}

static ai_mode read_ceiling(const struct opts *o)
{
	char p[PATH_MAX];
	ai_mode m;
	if (path_join(p, sizeof p, o->root, "etc/ai/mode") < 0)
		return AI_DISABLED;
	if (aicfg_read_mode_file(p, &m) != 0)
		return AI_DISABLED; /* fail closed */
	return m;
}

static void load_layers(const struct opts *o, aicfg_layers *l)
{
	ai_mode m;
	l->ceiling = read_ceiling(o);
	l->user = AI_UNSET;
	l->cmdline = AI_UNSET;
	if (o->user_cfg && aicfg_read_mode_file(o->user_cfg, &m) == 0)
		l->user = m;
	if (o->cmdline) {
		char buf[4096];
		FILE *f = fopen(o->cmdline, "r");
		if (f) {
			size_t n = fread(buf, 1, sizeof buf - 1, f);
			buf[n] = '\0';
			fclose(f);
			l->cmdline = aicfg_cmdline_mode(buf);
		}
	}
}

/* mkdir -p for a directory path, mode 0755. */
static int mkdir_p(const char *path)
{
	char tmp[PATH_MAX];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof tmp)
		return -1;
	memcpy(tmp, path, len + 1);
	for (size_t i = 1; i < len; i++) {
		if (tmp[i] == '/') {
			tmp[i] = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
				return -1;
			tmp[i] = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
		return -1;
	return 0;
}

/* Write the ceiling atomically: temp file in the same directory, then rename. */
static int write_ceiling(const struct opts *o, ai_mode m)
{
	char dir[PATH_MAX], tmp[PATH_MAX], dst[PATH_MAX];
	const char *name = aicfg_mode_name(m);
	if (path_join(dir, sizeof dir, o->root, "etc/ai") < 0 ||
	    path_join(dst, sizeof dst, o->root, "etc/ai/mode") < 0)
		return -1;
	if (mkdir_p(dir) < 0)
		return -1;
	if (snprintf(tmp, sizeof tmp, "%s/.mode.%ld.tmp", dir, (long)getpid()) >= (int)sizeof tmp)
		return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
	if (fd < 0)
		return -1;
	char line[32];
	int n = snprintf(line, sizeof line, "%s\n", name);
	if (write(fd, line, (size_t)n) != n || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	if (close(fd) != 0 || rename(tmp, dst) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int cmd_status(const struct opts *o)
{
	aicfg_layers l;
	char p[PATH_MAX], state[32] = "unknown";
	load_layers(o, &l);
	if (path_join(p, sizeof p, o->root, "ai/status/state") == 0) {
		FILE *f = fopen(p, "r");
		if (f) {
			if (fgets(state, sizeof state, f))
				state[strcspn(state, "\r\n")] = '\0';
			fclose(f);
			if (strcmp(state, "running") != 0 && strcmp(state, "stopped") != 0)
				strcpy(state, "unknown");
		}
	}
	printf("ceiling: %s\neffective: %s\nstate: %s\n", aicfg_mode_name(l.ceiling),
	       aicfg_mode_name(aicfg_effective(&l)), state);
	return EX_OK;
}

static int cmd_mode(const struct opts *o)
{
	aicfg_layers l;
	load_layers(o, &l);
	printf("%s\n", aicfg_mode_name(aicfg_effective(&l)));
	return EX_OK;
}

static int cmd_set_ceiling(const struct opts *o, const char *word)
{
	ai_mode want, cur;
	if (aicfg_parse_mode(word, 0, &want) != 0) {
		fprintf(stderr, "aictl: invalid mode '%s' (disabled|assistant|integrated)\n", word);
		return EX_REFUSED;
	}
	if (want == AI_AUTONOMOUS) {
		fputs("aictl: autonomous is not available in phase 0 (needs the capability task); refused\n",
		      stderr);
		return EX_REFUSED;
	}
	cur = read_ceiling(o);
	if (want > cur && strcmp(o->root, "/") == 0) {
		if (geteuid() != 0) {
			fputs("aictl: raising the ceiling on / needs root\n", stderr);
			return EX_REFUSED;
		}
		if (!o->yes) {
			fputs("aictl: raising the ceiling on / needs --yes\n", stderr);
			return EX_REFUSED;
		}
	}
	if (write_ceiling(o, want) != 0) {
		fprintf(stderr, "aictl: cannot write ceiling: %s\n", strerror(errno));
		return EX_REFUSED;
	}
	printf("ceiling: %s\n", aicfg_mode_name(want));
	return EX_OK;
}

/* True if pid looks like the axai service. If /proc is unavailable the check is skipped. */
static int pid_is_axai(long pid)
{
	char p[64], comm[64];
	snprintf(p, sizeof p, "/proc/%ld/comm", pid);
	FILE *f = fopen(p, "r");
	if (!f)
		return access("/proc/self/comm", F_OK) != 0; /* no /proc: cannot check */
	if (!fgets(comm, sizeof comm, f))
		comm[0] = '\0';
	fclose(f);
	comm[strcspn(comm, "\r\n")] = '\0';
	return strncmp(comm, "axai", 4) == 0;
}

static int cmd_stop(const struct opts *o)
{
	char p[PATH_MAX];
	int rc = EX_OK;
	/* Lowering needs no privilege. Do it first so the stop holds even if signalling fails. */
	if (write_ceiling(o, AI_DISABLED) != 0) {
		fprintf(stderr, "aictl: cannot write ceiling: %s\n", strerror(errno));
		return EX_REFUSED;
	}
	puts("ceiling: disabled");
	if (path_join(p, sizeof p, o->root, "ai/runtime/axai.pid") < 0)
		return EX_OK;
	FILE *f = fopen(p, "r");
	if (!f) {
		puts("axai: not running (no pid file)");
		return EX_OK;
	}
	char buf[64];
	long pid = 0;
	char *end = NULL;
	if (fgets(buf, sizeof buf, f)) {
		errno = 0;
		pid = strtol(buf, &end, 10);
		if (errno != 0 || end == buf || (*end != '\n' && *end != '\0'))
			pid = 0;
	}
	fclose(f);
	if (pid <= 1 || pid > INT_MAX || pid == (long)getpid()) {
		puts("axai: pid file invalid, nothing signalled");
		return EX_OK;
	}
	if (kill((pid_t)pid, 0) != 0 && errno == ESRCH) {
		puts("axai: not running (stale pid)");
		return EX_OK;
	}
	if (!pid_is_axai(pid)) {
		puts("axai: pid belongs to another program, nothing signalled");
		return EX_OK;
	}
	if (kill((pid_t)pid, SIGTERM) != 0) {
		fprintf(stderr, "aictl: cannot signal pid %ld: %s\n", pid, strerror(errno));
		rc = EX_REFUSED;
	} else {
		printf("axai: sent SIGTERM to %ld\n", pid);
	}
	return rc;
}

int main(int argc, char **argv)
{
	struct opts o;
	int i = 1;
	memset(&o, 0, sizeof o);
	strcpy(o.root, "/");
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
			if (normalize_root(o.root, sizeof o.root, argv[++i]) != 0) {
				fputs("aictl: bad --root\n", stderr);
				return EX_USAGE;
			}
		} else if (strcmp(argv[i], "--user-config") == 0 && i + 1 < argc) {
			o.user_cfg = argv[++i];
		} else if (strcmp(argv[i], "--cmdline-file") == 0 && i + 1 < argc) {
			o.cmdline = argv[++i];
		} else if (strcmp(argv[i], "--yes") == 0) {
			o.yes = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			usage(stdout);
			return EX_OK;
		} else {
			usage(stderr);
			return EX_USAGE;
		}
	}
	if (i >= argc) {
		usage(stderr);
		return EX_USAGE;
	}
	const char *cmd = argv[i++];
	int nargs = argc - i;
	if (strcmp(cmd, "status") == 0 && nargs == 0)
		return cmd_status(&o);
	if (strcmp(cmd, "mode") == 0 && nargs == 0)
		return cmd_mode(&o);
	if (strcmp(cmd, "set-ceiling") == 0 && nargs == 1)
		return cmd_set_ceiling(&o, argv[i]);
	if (strcmp(cmd, "stop") == 0 && nargs == 0)
		return cmd_stop(&o);
	if (strcmp(cmd, "init-store") == 0 && nargs == 0) {
		if (ai_store_init(o.root) != 0) {
			fputs("aictl: init-store failed\n", stderr); /* store.c already printed the cause */
			return EX_REFUSED;
		}
		puts("store: initialized");
		return EX_OK;
	}
	if (strcmp(cmd, "check-store") == 0 && nargs == 0) {
		if (ai_store_check(o.root) != 0) {
			fputs("aictl: store check failed\n", stderr);
			return EX_STORE;
		}
		puts("store: ok");
		return EX_OK;
	}
	usage(stderr);
	return EX_USAGE;
}
