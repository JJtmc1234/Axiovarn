/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn kernel debug shell. Pure C, freestanding, no libc needed. */
#ifndef AX_SHELL_H
#define AX_SHELL_H

#include <stddef.h>

#define AX_SHELL_MAX_ARGS 16
/* Line buffer used by ax_shell_run(): holds the longest ldisc line (256) + NUL. */
#define AX_SHELL_LINE_MAX 257
#define AX_SHELL_PROMPT "axv> "

#ifndef AX_VERSION_STRING
#define AX_VERSION_STRING "Axiovarn 0.0.2-dev"
#endif

struct ax_shell;

/* Environment supplied by the console glue. All hooks except write are optional.
 * A NULL env or NULL write is tolerated: the shell then produces no output. */
struct ax_shell_env {
	void (*write)(void *ctx, const char *s, size_t n); /* required */
	void (*clear)(void *ctx);                          /* clear screen */
	int (*uptime_ms)(void *ctx, unsigned long long *ms); /* 0 ok, <0 unavailable */
	void *ctx;
};

struct ax_shell_cmd {
	const char *name;
	const char *help;
	int (*fn)(struct ax_shell *sh, int argc, char **argv);
};

struct ax_shell {
	const struct ax_shell_env *env;
	int last_status;
};

void ax_shell_init(struct ax_shell *sh, const struct ax_shell_env *env);
void ax_shell_prompt(struct ax_shell *sh);
/* Run one completed line (without newline). Modifies line in place. Returns the
 * command status, 0 for an empty line, 127 for an unknown command. */
int ax_shell_exec(struct ax_shell *sh, char *line);
/* Split line in place into argv (whitespace, "..." and '...' quoting, backslash
 * escapes outside single quotes). Returns argc, or -1 on unterminated quote or
 * too many arguments. */
int ax_shell_parse(char *line, char **argv, int max);

void ax_shell_puts(struct ax_shell *sh, const char *s);
void ax_shell_putu(struct ax_shell *sh, unsigned long long v);

/* ---- Console glue (kernel/console/shell_console.c) ---- */

/* Line source: fills buf (NUL terminated, no newline, at most cap-1 chars).
 * Returns 1 line ready, 0 interrupted (Ctrl-C; source already echoed "^C", shell redraws prompt), -1 EOF/stop. */
struct ax_shell_lineio {
	int (*getline)(void *ctx, char *buf, size_t cap);
	void *ctx;
};

/* Main loop: prompt, getline, exec, until getline returns -1. A 0 (Ctrl-C) just prints a
 * fresh prompt: the line source (the ldisc) owns the "^C\r\n" echo. -1 (EOF, Ctrl-D on an empty line) ends the loop and
 * returns the last status; the caller decides whether to halt or restart the shell. */
int ax_shell_run(struct ax_shell *sh, const struct ax_shell_lineio *in);

/* Fill env so shell output goes to ax_console_write(). Kernel build only. */
void ax_shell_console_env(struct ax_shell_env *env);

/* ---- Line discipline adapter (kernel/console/shell_ldisc.c) ---- */
struct ax_ldisc;

/* Byte source: returns a byte 0..255, or -1 to stop the shell (EOF/shutdown).
 * It may block or poll internally. */
struct ax_shell_ldisc {
	struct ax_shell_lineio io;   /* hand &io to ax_shell_run() */
	struct ax_ldisc *ld;         /* caller-allocated, already ax_ldisc_init()ed */
	int (*getbyte)(void *ctx);
	void *bctx;
};

void ax_shell_ldisc_init(struct ax_shell_ldisc *a, struct ax_ldisc *ld,
			 int (*getbyte)(void *ctx), void *bctx);

/* Optional idle hook called between polls in ax_shell_console_getbyte() (set it to a
 * cpu_relax/hlt wrapper). NULL means busy poll. */
extern void (*ax_shell_idle)(void);

/* Console byte source and ldisc echo using ax_console_*. Kernel build only. */
int ax_shell_console_getbyte(void *ctx);
void ax_shell_console_echo(void *ctx, const char *s, size_t n);

#endif
