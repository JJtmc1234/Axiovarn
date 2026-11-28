/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapter: W07 line discipline as the shell's line source. Host testable. */
#include <ax/shell.h>
#include <ax/ldisc.h>

static int ldisc_getline(void *ctx, char *buf, size_t cap)
{
	struct ax_shell_ldisc *a = ctx;
	int c;

	for (;;) {
		c = a->getbyte(a->bctx);
		if (c < 0)
			return -1;
		switch (ax_ldisc_input(a->ld, (uint8_t)c)) {
		case AX_LDISC_LINE: {
			size_t len, i;
			const char *l = ax_ldisc_line(a->ld, &len);
			if (len >= cap)
				len = cap - 1;
			for (i = 0; i < len; i++)
				buf[i] = l[i];
			buf[len] = 0;
			return 1;
		}
		case AX_LDISC_INTR:
			return 0;
		case AX_LDISC_EOF:
			return -1;
		default:
			break;
		}
	}
}

void ax_shell_ldisc_init(struct ax_shell_ldisc *a, struct ax_ldisc *ld,
			 int (*getbyte)(void *ctx), void *bctx)
{
	a->ld = ld;
	a->getbyte = getbyte;
	a->bctx = bctx;
	a->io.getline = ldisc_getline;
	a->io.ctx = a;
}
