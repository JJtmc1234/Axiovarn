/* SPDX-License-Identifier: MIT */
/* aistore.h: AI model store layout (T040 phase 0). Owner: L13-W04. Called by aictl (L13-W03).
 * Creates and verifies only the empty directory layout of userspace/ai/SPEC.md under a root. It
 * creates no files and no model data, and never touches anything outside the given root. */
#ifndef AISTORE_H
#define AISTORE_H

/* Create the layout under root (an existing directory; "/" is allowed). Idempotent: existing
 * directories are left unchanged, missing ones are created with the SPEC modes. An empty root,
 * a root that is not a directory, or any symlink inside the layout is refused. After creating,
 * the layout is checked, so an existing entry with a wrong mode or type is reported.
 * Returns 0 on success. Returns nonzero on failure and prints a message naming the first problem
 * on stderr, prefixed "aistore: ". */
int ai_store_init(const char *root);

/* Verify the layout under root without changing anything. Returns 0 if every directory exists
 * with the SPEC mode and type. Returns nonzero otherwise and prints one message on stderr naming
 * the first problem (missing, not a directory, symlink, or wrong mode). */
int ai_store_check(const char *root);

#endif
