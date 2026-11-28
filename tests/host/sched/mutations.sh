#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check for the T008 wait queue / binder host tests (L05-W09). Each mutant breaks ONE rule in
# kernel/sched/waitq.c or wait_bind.c; tests/host/preempt/run.sh must then FAIL BY A CHECK:
#   rc 1, an "AXV-TEST FAIL" line naming the check, no "(timeout)", no sanitizer / UBSan runtime error, in < MAX_SECS.
# A mutant that survives, hangs or dies by sanitizer is reported as BAD and the script exits 1.
# Safety: refuses to run on a dirty tree (the mutated files are restored with `git checkout --` by a trap, which
# would destroy uncommitted edits); every pattern must match EXACTLY once or the mutant is reported as BROKEN.
# Everything generated goes to a private mktemp dir under $AX_TMP or ~/.cache/axiovarn, never /tmp. Core dumps are disabled (ulimit -c 0).
#   tests/host/sched/mutations.sh            all mutants          tests/host/sched/mutations.sh 6   only mutant 6
set -u
cd "$(dirname "$0")/../../.." || exit 2
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then echo "mutations.sh: dirty tree, commit or stash first" >&2; exit 2; fi
ulimit -c 0
# Scratch: a PRIVATE mktemp -d (inside the caller's $AX_TMP when set, else under ~/.cache/axiovarn); only it is removed.
parent=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$parent" || exit 2
PRIV=$(mktemp -d "$parent/mut.XXXXXX") || exit 2
AX_TMP=$PRIV; export AX_TMP TMPDIR="$AX_TMP"
MAX_SECS=${MAX_SECS:-10}
trap 'git checkout -- kernel/sched/waitq.c kernel/sched/wait_bind.c; rm -rf "$PRIV"' EXIT INT TERM
only=${1:-}

# n~name~file~old~new   (\n and \t in old/new are escapes, \& is a literal &; the separator is a tilde, no pattern may contain one)
MUT='1~q_remove skipped on unlink~kernel/sched/waitq.c~\tq_remove(w);\n\ttimed_remove(w);\n\tw->thread->waiter~\tif (0) q_remove(w);\n\ttimed_remove(w);\n\tw->thread->waiter
2~timed_remove skipped on unlink~kernel/sched/waitq.c~\tq_remove(w);\n\ttimed_remove(w);\n\tw->thread->waiter~\tq_remove(w);\n\tif (0) timed_remove(w);\n\tw->thread->waiter
3~FATAL-only wait uses block_intr~kernel/sched/waitq.c~if (flags \& AX_WAITF_INTR) {~if (flags \& (AX_WAITF_INTR | AX_WAITF_FATAL)) {
4~thread->waiter not cleared~kernel/sched/waitq.c~\tw->thread->waiter = NULL;\n~
5~interrupt ignores the wait flags~kernel/sched/waitq.c~if (w \&\& (w->flags \& (fatal ? (AX_WAITF_INTR | AX_WAITF_FATAL) : AX_WAITF_INTR))) {~if (w \&\& (fatal || 1)) {
6~cond tested only on entry~kernel/sched/waitq.c~\t\tif (cond \&\& cond(arg)) { rc = 1; break; }~\t\tif (first \&\& cond \&\& cond(arg)) { rc = 1; break; }
7~ms rounds down~kernel/sched/waitq.c~(ms * hz + 999) / 1000~(ms * hz) / 1000
8~deadline +1 removed~kernel/sched/waitq.c~ax_ticks() + timeout + 1;~ax_ticks() + timeout;
9~ax_wake is a no-op~kernel/sched/wait_bind.c~\tax_waitq_wake_all(slot_of(chan));~\t(void)chan;
10~ax_wait_until_ms doubles ms~kernel/sched/wait_bind.c~ax_ms_to_ticks(ms), AX_WAITF_INTR~ax_ms_to_ticks(ms * 2), AX_WAITF_INTR
11~binder waits not interruptible~kernel/sched/wait_bind.c~AX_WAIT_FOREVER, AX_WAITF_INTR, 0);~AX_WAIT_FOREVER, 0, 0);
12~no -AX_ERESTARTSYS -> -AX_EINTR mapping~kernel/sched/wait_bind.c~return r < 0 ? -AX_EINTR : 0;~return r < 0 ? r : 0;
13~wake_one wakes everybody~kernel/sched/waitq.c~\tif (w) waiter_finish(w, 0);\n\tax_sched_irq_restore(f);\n\treturn w ? 1 : 0;~\twhile (q->head) waiter_finish(q->head, 0);\n\tax_sched_irq_restore(f);\n\treturn w ? 1 : 0;
14~wake_all wakes only one~kernel/sched/waitq.c~\twhile (q->head) { waiter_finish(q->head, 0); n++; }~\tif (q->head) { waiter_finish(q->head, 0); n++; }
15~INTR waits fall back to a plain block (M6)~kernel/sched/waitq.c~\t\t\tif (flags \& AX_WAITF_INTR) {~\t\t\tif (0) {
16~ax_wake wakes only one waiter~kernel/sched/wait_bind.c~\tax_waitq_wake_all(slot_of(chan));~\tax_waitq_wake_one(slot_of(chan));'

bad=0; n_run=0
OLDIFS=$IFS
echo "$MUT" | while IFS='~' read -r num name file old new; do
	[ -n "$only" ] && [ "$only" != "$num" ] && continue
	# apply: exact-once literal replace (python -I: no cwd imports)
	if ! python3 -I - "$file" "$old" "$new" <<'PY'
import sys
f, old, new = sys.argv[1:4]
un = lambda s: s.replace('\\n', '\n').replace('\\t', '\t').replace('\\&', '&').replace('\\|', '|')
old, new = un(old), un(new)
s = open(f).read()
if s.count(old) != 1:
    print("pattern matches %d times" % s.count(old)); sys.exit(1)
open(f, 'w').write(s.replace(old, new))
PY
	then echo "BROKEN  #$num $name (pattern did not match exactly once)"; git checkout -- "$file"; echo x >>"$AX_TMP/bad"; continue; fi
	t0=$(date +%s)
	HOST_TEST_TIMEOUT=${HOST_TEST_TIMEOUT:-30} sh tests/host/preempt/run.sh >"$AX_TMP/out" 2>&1; rc=$?
	t1=$(date +%s); secs=$((t1 - t0))
	git checkout -- "$file"
	why=""
	[ "$rc" = 1 ] || why="$why rc=$rc(want 1);"
	grep -aq 'AXV-TEST FAIL' "$AX_TMP/out" || why="$why no named FAIL line;"
	if grep -aq '(timeout)' "$AX_TMP/out"; then why="$why timeout;"; fi
	if grep -aqE 'runtime error|AddressSanitizer|UndefinedBehaviorSanitizer' "$AX_TMP/out"; then why="$why sanitizer/UBSan error;"; fi
	[ "$secs" -le "$MAX_SECS" ] || why="$why ${secs}s > ${MAX_SECS}s;"
	if [ -z "$why" ]; then echo "CAUGHT  #$num $name: $(grep -a 'AXV-TEST FAIL' "$AX_TMP/out" | head -1 | cut -c1-90) (${secs}s)"
	else echo "BAD     #$num $name:$why"; echo x >>"$AX_TMP/bad"; fi
done
if [ -s "$AX_TMP/bad" ]; then echo "mutations: SOME MUTANTS WERE NOT CAUGHT BY A CHECK"; exit 1; fi
echo "mutations: all caught by a CHECK"
