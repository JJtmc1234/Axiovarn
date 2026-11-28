/* SPDX-License-Identifier: MIT */
/* axv-run-tests: run the Axiovarn userspace test binaries and validate them.
 * Original code, MIT (provisional tools license). Static, musl-linked.
 *
 * Usage: axv-run-tests [dir]        (default dir: /tests)
 * For each known test: pipe, fork, dup2 the pipe onto the child's stdout,
 * execve <dir>/<name> with the args/env it expects, echo the child's output
 * to our stdout while parsing its AXV-TEST markers, waitpid. A test counts as
 * PASS only if ALL hold (same rules as run-host.sh):
 *   - the first marker line is `AXV-TEST BEGIN <suite>`
 *   - every PASS/FAIL/SKIP case belongs to <suite>.
 *   - exactly one `AXV-TEST END <suite> pass=P fail=F skip=S` whose counts
 *     equal the case lines seen, and nothing but END-free output after it
 *   - F == 0, and the child exited 0 (not killed, not nonzero)
 *   - exit status nonzero <=> F > 0 (consistency)
 * Otherwise FAIL with a reason line. Summary:
 *   AXV-TEST BEGIN runner / PASS|FAIL runner.<name> / END runner pass= fail= skip=0
 * Exit 0 only if every test passed. Fixed test list: no getdents.
 * Syscalls: pipe, fork(clone), dup2, close, execve, read, write, wait4.
 * NOT QEMU-TESTED. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>

static char *const env_none[] = { "PATH=/bin", NULL };
static char *const env_argv[] = { "PATH=/bin", "AXV_VAR=hello", NULL };
static const struct { const char *name, *suite, *a1, *a2; char *const *env; } T[] = {
	{ "hello",       "hello",       NULL, NULL, env_none },
	{ "argv_env",    "argv_env",    "a",  "b",  env_argv },   /* argc==3 */
	{ "malloc_free", "malloc_free", NULL, NULL, env_none },
	{ "string",      "string",      NULL, NULL, env_none },
	{ "errno_test",  "errno",       NULL, NULL, env_none },
	{ "stdio",       "stdio",       NULL, NULL, env_none },
};

struct chk {
	const char *suite;
	int nmark, p, f, s, ended, ends;      /* marker lines seen */
	int ep, ef, es;                       /* counts claimed by END */
	char why[96];                         /* first violation, empty if none */
};
static void bad(struct chk *c, const char *m) { if (!c->why[0]) snprintf(c->why, sizeof c->why, "%s", m); }

static void line(struct chk *c, const char *l)
{
	if (strncmp(l, "AXV-TEST ", 9) != 0) { if (c->ended) bad(c, "output after END"); return; }
	char kind[8], name[96];
	int n = sscanf(l + 9, "%7s %95s", kind, name);
	if (n < 1) { bad(c, "malformed marker"); return; }
	if (c->ended) { bad(c, "marker after END"); return; }
	if (c->nmark++ == 0) {
		if (strcmp(kind, "BEGIN") != 0 || n < 2 || strcmp(name, c->suite) != 0) bad(c, "first marker is not BEGIN <suite>");
		return;
	}
	if (!strcmp(kind, "PASS") || !strcmp(kind, "FAIL") || !strcmp(kind, "SKIP")) {
		size_t sl = strlen(c->suite);
		if (n < 2 || strncmp(name, c->suite, sl) != 0 || name[sl] != '.') bad(c, "case outside suite");
		if (kind[0] == 'P') c->p++; else if (kind[0] == 'F') c->f++; else c->s++;
	} else if (!strcmp(kind, "END")) {
		c->ends++; c->ended = 1;
		char sn[96];
		if (sscanf(l + 9, "END %95s pass=%d fail=%d skip=%d", sn, &c->ep, &c->ef, &c->es) != 4 || strcmp(sn, c->suite) != 0) bad(c, "malformed END");
	} else if (strcmp(kind, "BEGIN") == 0) bad(c, "second BEGIN");
	else bad(c, "unknown marker");
}

static int run_one(const char *dir, int i)
{
	struct chk c; memset(&c, 0, sizeof c); c.suite = T[i].suite;
	char path[256];
	if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, T[i].name) >= sizeof path) { printf("runner: %s path too long\n", T[i].name); return 0; }
	char *av[4] = { path, (char *)T[i].a1, (char *)T[i].a2, NULL };
	int fd[2];
	if (pipe(fd) < 0) { printf("runner: %s pipe failed\n", T[i].name); return 0; }
	fflush(stdout);
	pid_t p = fork();
	if (p < 0) { close(fd[0]); close(fd[1]); printf("runner: %s fork failed\n", T[i].name); return 0; }
	if (p == 0) {
		close(fd[0]);
		if (dup2(fd[1], 1) < 0) _exit(126);
		close(fd[1]);
		execve(path, av, T[i].env);
		_exit(127);
	}
	close(fd[1]);
	char buf[512]; size_t used = 0; int skipping = 0; ssize_t r;
	char rd[256];
	for (;;) {
		r = read(fd[0], rd, sizeof rd);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		(void)!write(1, rd, (size_t)r);               /* echo child output to the console */
		for (ssize_t k = 0; k < r; k++) {
			char ch = rd[k];
			if (ch == '\n') { if (!skipping) { buf[used] = 0; line(&c, buf); } else if (c.ended) bad(&c, "output after END"); used = 0; skipping = 0; }
			else if (!skipping) { if (used < sizeof buf - 1) buf[used++] = ch; else skipping = 1; }
		}
	}
	if (used && !skipping) { buf[used] = 0; line(&c, buf); }
	close(fd[0]);
	int st = 0; pid_t w;
	do { w = waitpid(p, &st, 0); } while (w < 0 && errno == EINTR);
	int exited = w == p && WIFEXITED(st);
	int code = exited ? WEXITSTATUS(st) : -1;
	if (w == p && WIFSIGNALED(st)) printf("runner: %s killed by signal %d\n", T[i].name, WTERMSIG(st));
	else if (!exited) printf("runner: %s wait failed\n", T[i].name);
	else if (code == 127 && c.nmark == 0) { printf("runner: %s exec failed (missing or not executable)\n", T[i].name); return 0; }
	if (c.nmark == 0) bad(&c, "no AXV-TEST markers");
	if (!c.ended && c.nmark) bad(&c, "no END marker");
	if (c.ends > 1) bad(&c, "multiple END");
	if (c.ended && (c.ep != c.p || c.ef != c.f || c.es != c.s)) bad(&c, "END counts disagree with case lines");
	if (exited && ((c.f > 0) != (code != 0))) bad(&c, "exit status disagrees with fail count");
	int ok = exited && code == 0 && c.f == 0 && !c.why[0];
	if (!ok && c.why[0]) printf("runner: %s invalid: %s\n", T[i].name, c.why);
	else if (!ok && exited) printf("runner: %s exit status %d, fail=%d\n", T[i].name, code, c.f);
	return ok;
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "/tests";
	int pass = 0, fail = 0;
	printf("AXV-TEST BEGIN runner\n");
	for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
		int ok = run_one(dir, (int)i);
		printf("AXV-TEST %s runner.%s\n", ok ? "PASS" : "FAIL", T[i].name);
		if (ok) pass++; else fail++;
		fflush(stdout);
	}
	printf("AXV-TEST END runner pass=%d fail=%d skip=0\n", pass, fail);
	fflush(stdout);
	return fail ? 1 : 0;
}
