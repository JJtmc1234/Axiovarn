/* SPDX-License-Identifier: MIT */
/* aicfg.h: AI mode configuration API (T040 phase 0). Owner: L13. Implemented by L13-W01. */
#ifndef AICFG_H
#define AICFG_H

typedef enum {
	AI_DISABLED = 0,
	AI_ASSISTANT = 1,
	AI_INTEGRATED = 2,
	AI_AUTONOMOUS = 3,
	AI_UNSET = 4 /* layer not present: imposes no limit */
} ai_mode;

typedef struct {
	ai_mode cmdline; /* from ai=<mode>, AI_UNSET if absent */
	ai_mode ceiling; /* /etc/ai/mode; missing or invalid is AI_DISABLED, never AI_UNSET */
	ai_mode user;    /* per-user file, AI_UNSET if absent */
} aicfg_layers;

/* Name of a mode ("disabled", "assistant", "integrated", "autonomous"); "unset" for AI_UNSET. */
const char *aicfg_mode_name(ai_mode m);

/* Parse one mode word (surrounding whitespace allowed, lowercase only). Returns 0 and sets *out,
 * or -1 if invalid. If allow_off is nonzero, "off" parses as AI_DISABLED (cmdline alias only). */
int aicfg_parse_mode(const char *s, int allow_off, ai_mode *out);

/* Smaller of two modes, treating AI_UNSET as no limit. */
ai_mode aicfg_min(ai_mode a, ai_mode b);

/* Read a mode file. Returns 0 and sets *out on success; -1 if missing, unreadable, empty or invalid
 * (callers decide: ceiling treats -1 as AI_DISABLED, others as AI_UNSET). */
int aicfg_read_mode_file(const char *path, ai_mode *out);

/* Find the ai=<mode> token in a kernel command line string. Returns the mode, AI_UNSET if there is
 * no ai= token, and AI_DISABLED if the value is invalid (fail closed). The last ai= token wins. */
ai_mode aicfg_cmdline_mode(const char *cmdline);

/* Effective mode: min of the set layers, then capped at AI_INTEGRATED (phase 0 has no autonomous).
 * The ceiling is always treated as set. */
ai_mode aicfg_effective(const aicfg_layers *l);

#endif
