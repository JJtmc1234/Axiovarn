/* SPDX-License-Identifier: MIT */
/* axai: AI subsystem service skeleton (T040 phase 0). Owner: L13-W02.
 *
 * Computes the effective AI mode from the layers (cmdline, ceiling, user) and publishes it as files
 * under ROOT/ai. No sockets, threads, exec or network. No inference.
 *
 * disabled: write ROOT/ai/mode (0444), ROOT/ai/status/mode, ROOT/ai/status/state=stopped, exit 0.
 *           Nothing else is created or touched (no pid file).
 * otherwise: write the same files with state=running, write ROOT/ai/runtime/axai.pid, then re-read
 *           the layers about every second and rewrite on change. SIGTERM or SIGINT writes
 *           state=stopped, removes the pid file and exits 0. If the effective mode becomes
 *           disabled while running, the same clean stop happens.
 *
 * --once: publish the effective mode once with state=stopped and exit 0. No loop, no pid file.
 *
 * Usage: axai [--once] [--root DIR] [--user-config F] [--cmdline-file F] [--interval-ms N]
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "aicfg.h"

#define PATHLEN 4096

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

struct opts {
	const char *root;
	const char *user_config;
	const char *cmdline_file;
	long interval_ms;
	int once;
};

static int join(char *out, const char *root, const char *rel)
{
	int n = snprintf(out, PATHLEN, "%s/%s", root, rel);
	return (n < 0 || n >= PATHLEN) ? -1 : 0;
}

/* mkdir -p for a single path under root, created 0755. */
static int mkdirs(const char *path)
{
	char buf[PATHLEN];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof buf)
		return -1;
	memcpy(buf, path, len + 1);
	for (char *p = buf + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(buf, 0755) != 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	if (mkdir(buf, 0755) != 0 && errno != EEXIST)
		return -1;
	return 0;
}

/* Write text+newline to path atomically (temp file in the same directory, then rename). */
static int write_file(const char *path, const char *text, mode_t perm)
{
	char tmp[PATHLEN];
	int n = snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof tmp)
		return -1;
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	if (fprintf(f, "%s\n", text) < 0 || fclose(f) != 0) {
		unlink(tmp);
		return -1;
	}
	if (chmod(tmp, perm) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* Read a whole small file into buf (NUL terminated). Returns 0, or -1 if missing/unreadable. */
static int slurp(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	size_t n = fread(buf, 1, cap - 1, f);
	buf[n] = '\0';
	fclose(f);
	return 0;
}

static ai_mode compute_effective(const struct opts *o)
{
	aicfg_layers l;
	char path[PATHLEN], cmd[4096];

	l.cmdline = AI_UNSET;
	l.user = AI_UNSET;
	l.ceiling = AI_DISABLED;

	if (join(path, o->root, "etc/ai/mode") == 0) {
		ai_mode m;
		if (aicfg_read_mode_file(path, &m) == 0)
			l.ceiling = m;
	}
	if (o->cmdline_file && slurp(o->cmdline_file, cmd, sizeof cmd) == 0)
		l.cmdline = aicfg_cmdline_mode(cmd);
	if (o->user_config) {
		ai_mode m;
		if (aicfg_read_mode_file(o->user_config, &m) == 0)
			l.user = m;
	}
	return aicfg_effective(&l);
}

static int publish(const struct opts *o, ai_mode m, const char *state)
{
	char p[PATHLEN];
	const char *name = aicfg_mode_name(m);

	if (join(p, o->root, "ai/status") != 0 || mkdirs(p) != 0)
		return -1;
	if (join(p, o->root, "ai/mode") != 0 || write_file(p, name, 0444) != 0)
		return -1;
	if (join(p, o->root, "ai/status/mode") != 0 || write_file(p, name, 0644) != 0)
		return -1;
	if (join(p, o->root, "ai/status/state") != 0 || write_file(p, state, 0644) != 0)
		return -1;
	return 0;
}

static int sleep_interruptible(long ms)
{
	struct timespec ts;
	while (ms > 0 && !g_stop) {
		long slice = ms > 100 ? 100 : ms;
		ts.tv_sec = 0;
		ts.tv_nsec = slice * 1000000L;
		nanosleep(&ts, NULL); /* an interrupting signal just sets g_stop */
		ms -= slice;
	}
	return 0;
}

static int usage(void)
{
	fputs("usage: axai [--once] [--root DIR] [--user-config F] [--cmdline-file F] [--interval-ms N]\n", stderr);
	return 1;
}

int main(int argc, char **argv)
{
	struct opts o = { "", NULL, NULL, 1000, 0 };
	char pidpath[PATHLEN];

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "--once")) {
			o.once = 1;
			continue;
		}
		if (i + 1 >= argc)
			return usage();
		if (!strcmp(a, "--root")) {
			o.root = argv[++i];
		} else if (!strcmp(a, "--user-config")) {
			o.user_config = argv[++i];
		} else if (!strcmp(a, "--cmdline-file")) {
			o.cmdline_file = argv[++i];
		} else if (!strcmp(a, "--interval-ms")) {
			char *end;
			o.interval_ms = strtol(argv[++i], &end, 10);
			if (*end || o.interval_ms < 10 || o.interval_ms > 60000)
				return usage();
		} else {
			return usage();
		}
	}
	/* Default root "/" is written as "" so that join() yields "/etc/ai/mode". */
	if (strcmp(o.root, "/") == 0)
		o.root = "";

	ai_mode cur = compute_effective(&o);

	if (cur == AI_DISABLED || o.once) {
		if (publish(&o, cur, "stopped") != 0) {
			fprintf(stderr, "axai: cannot write status: %s\n", strerror(errno));
			return 2;
		}
		return 0;
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal; /* no SA_RESTART: sleeps are interrupted */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	if (publish(&o, cur, "running") != 0) {
		fprintf(stderr, "axai: cannot write status: %s\n", strerror(errno));
		return 2;
	}
	char dir[PATHLEN];
	pidpath[0] = '\0';
	if (join(dir, o.root, "ai/runtime") == 0 && mkdirs(dir) == 0 &&
	    join(pidpath, o.root, "ai/runtime/axai.pid") == 0) {
		char num[32];
		snprintf(num, sizeof num, "%ld", (long)getpid());
		if (write_file(pidpath, num, 0644) != 0)
			pidpath[0] = '\0';
	}

	while (!g_stop) {
		sleep_interruptible(o.interval_ms);
		if (g_stop)
			break;
		ai_mode next = compute_effective(&o);
		if (next == cur)
			continue;
		cur = next;
		if (cur == AI_DISABLED)
			break;
		publish(&o, cur, "running");
	}

	/* Clean stop: disabled while running, SIGTERM or SIGINT. */
	if (pidpath[0])
		unlink(pidpath);
	if (g_stop)
		cur = compute_effective(&o);
	return publish(&o, cur, "stopped") == 0 ? 0 : 2;
}
